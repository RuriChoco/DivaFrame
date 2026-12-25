// Linux telemetry for Proton. All sysfs/procfs reads run off the render thread.
// Missing sensors use -1. GPU readings are averaged between FPS reports.
typedef struct {
    double gpu, mhz, temp, systemCpu, peakCpu, gameCpu, pressure;
    int vram, gtt, available, ac, battery;
    ULONGLONG stamp;
} Hardware;

static const Hardware unknownHardware = {
    .gpu=-1, .mhz=-1, .temp=-1, .systemCpu=-1, .peakCpu=-1, .gameCpu=-1,
    .pressure=-1, .vram=-1, .gtt=-1, .available=-1, .ac=-1, .battery=-1
};
static SRWLOCK sensorLock = SRWLOCK_INIT;
static Hardware latest;
static double gpuSum, clockSum;
static unsigned gpuCount, clockCount;

static BOOL readLinux(const char *dir, const char *name, char *out, DWORD size)
{
    if (!dir[0] || size < 2)
        return FALSE;
    char path[512];
    int len = snprintf(path, sizeof(path), "%s\\%s", dir, name);
    if (len < 0 || (size_t)len >= sizeof(path))
        return FALSE;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    DWORD bytes = 0;
    BOOL ok = ReadFile(file, out, size-1, &bytes, NULL);
    CloseHandle(file);
    if (!ok || !bytes)
        return FALSE;
    out[bytes] = 0;
    return TRUE;
}

static BOOL linuxValueIs(const char *dir, const char *file, const char *value)
{
    char text[64];
    if (!readLinux(dir, file, text, sizeof(text)))
        return FALSE;
    text[strcspn(text, "\r\n")] = 0;
    return !strcmp(text,value);
}

static double sensor(const char *dir, const char *name, double divisor)
{
    char text[64], *end;
    if (!readLinux(dir, name, text, sizeof(text)))
        return -1;
    long long value = strtoll(text, &end, 0);
    return end == text || value < 0 ? -1 : value / divisor;
}

// Card and hwmon numbers can change after a reboot. Skip controller batteries.
static void discoverSensors(char *gpu, char *hwmon, char *ac, char *battery)
{
    char path[256];
    for (int i=0; i<16; ++i) {
        snprintf(path, sizeof(path), "Z:\\sys\\class\\drm\\card%d\\device", i);
        if (sensor(path, "vendor", 1) == 0x1002 && sensor(path, "device", 1) == 0x1506) {
            strcpy(gpu, path);
            break;
        }
    }
    if (*gpu) {
        for (int i=0; i<64; ++i) {
            snprintf(path, sizeof(path), "%.160s\\hwmon\\hwmon%d", gpu, i);
            if (linuxValueIs(path, "name", "amdgpu")) {
                strcpy(hwmon, path);
                break;
            }
        }
    }
    WIN32_FIND_DATAA entry;
    HANDLE search = FindFirstFileA("Z:\\sys\\class\\power_supply\\*", &entry);
    if (search == INVALID_HANDLE_VALUE)
        return;
    do {
        if (entry.cFileName[0] == '.')
            continue;
        snprintf(path, sizeof(path), "Z:\\sys\\class\\power_supply\\%.200s", entry.cFileName);
        if (linuxValueIs(path, "type", "Mains"))
            strcpy(ac, path);
        else if (!strncmp(entry.cFileName, "BAT", 3) && linuxValueIs(path, "type", "Battery"))
            strcpy(battery, path);
    } while (FindNextFileA(search, &entry));
    FindClose(search);
}

typedef struct { ULONGLONG busy, total; } CpuTicks;

static void sampleCpu(Hardware *h, BOOL linuxHost)
{
    static CpuTicks previous[65];
    static ULONGLONG lastCpu, lastTick;
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        ULONGLONG cpu = (((ULONGLONG)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime)
                      + (((ULONGLONG)user.dwHighDateTime << 32) | user.dwLowDateTime);
        if (lastTick && h->stamp > lastTick && cpu >= lastCpu)
            h->gameCpu = (cpu-lastCpu) / (100.0 * (h->stamp-lastTick));
        lastTick = h->stamp;
        lastCpu = cpu;
    }

    // Read just the CPU rows, retaining newlines for per-core statistics.
    char data[8192];
    if (!linuxHost || !readLinux("Z:\\proc", "stat", data, sizeof(data)))
        return;
    const char *line = data;
    while (line && !strncmp(line, "cpu", 3)) {
        unsigned index = line[3] == ' ' ? 0 : 1 + strtoul(line+3, NULL, 10);
        unsigned long long u,n,s,idle,wait,irq,soft,steal;
        if (index >= ARRAYSIZE(previous) ||
            sscanf(line, "%*s %llu %llu %llu %llu %llu %llu %llu %llu",
                   &u,&n,&s,&idle,&wait,&irq,&soft,&steal) != 8)
            break;
        CpuTicks old = previous[index];
        ULONGLONG busy = u+n+s+irq+soft+steal, total = busy+idle+wait;
        if (old.total && total > old.total && busy >= old.busy) {
            double load = 100.0 * (busy-old.busy)/(total-old.total);
            if (index == 0)
                h->systemCpu = load;
            else if (load > h->peakCpu)
                h->peakCpu = load;
        }
        previous[index] = (CpuTicks){busy,total};
        line = strchr(line, '\n');
        if (line)
            ++line;
    }
}

static DWORD WINAPI collectHardware(void *unused)
{
    (void)unused;
    char gpu[256]="", hwmon[256]="", ac[256]="", battery[256]="";
    BOOL linuxHost = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != NULL;
    if (linuxHost)
        discoverSensors(gpu, hwmon, ac, battery);
    Hardware h = unknownHardware;
    unsigned samplesPerSecond = *gpu ? 4 : 1;
    for (unsigned tick=0;; ++tick) {
        double busy = sensor(gpu, "gpu_busy_percent", 1);
        double mhz = sensor(hwmon, "freq1_input", 1e6);
        if (tick % samplesPerSecond == 0) {
            h = unknownHardware;
            h.stamp = GetTickCount64();
            sampleCpu(&h, linuxHost);
            h.temp = sensor(hwmon, "temp1_input", 1000);
            h.vram = (int)sensor(gpu, "mem_info_vram_used", 1048576);
            h.gtt = (int)sensor(gpu, "mem_info_gtt_used", 1048576);
            h.ac = (int)sensor(ac, "online", 1);
            h.battery = (int)sensor(battery, "capacity", 1);
            char text[160];
            if (h.ac < 0) {
                if (linuxValueIs(battery, "status", "Discharging")) h.ac = 0;
                else if (linuxValueIs(battery, "status", "Charging")) h.ac = 1;
            }
            MEMORYSTATUSEX mem = {.dwLength=sizeof(mem)};
            if (GlobalMemoryStatusEx(&mem))
                h.available = (int)(mem.ullAvailPhys / 1048576);
            if (linuxHost && readLinux("Z:\\proc\\pressure", "memory", text, sizeof(text)))
                sscanf(text, "some avg10=%lf", &h.pressure);
        }
        AcquireSRWLockExclusive(&sensorLock);
        latest = h;
        if (busy >= 0 && busy <= 100) { gpuSum += busy; ++gpuCount; }
        if (mhz >= 0) { clockSum += mhz; ++clockCount; }
        ReleaseSRWLockExclusive(&sensorLock);
        Sleep(1000 / samplesPerSecond);
    }
    return 0;
}

static Hardware takeHardware(void)
{
    AcquireSRWLockExclusive(&sensorLock);
    Hardware h = latest.stamp ? latest : unknownHardware;
    if (gpuCount) h.gpu = gpuSum/gpuCount;
    if (clockCount) h.mhz = clockSum/clockCount;
    gpuSum = clockSum = 0;
    gpuCount = clockCount = 0;
    ReleaseSRWLockExclusive(&sensorLock);
    return h;
}
