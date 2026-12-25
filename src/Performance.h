// Frame intervals are measured at DivaModLoader's pre-Present callback.
// These are application timings, not GPU execution or display refresh times.
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "Hardware.h"

static BOOL showStats, logPerformance;
static FILE *report, *csv;
static LARGE_INTEGER frequency, firstFrame, lastFrame;
static double intervals[2048], windowMs;
static unsigned frameCount;
static BOOL hudFailed, hudReady;

static void debugLine(const char *format, ...)
{
    if (!report)
        return;
    va_list args;
    va_start(args, format);
    vfprintf(report, format, args);
    va_end(args);
    fflush(report);
}

static void startPerformanceLog(const WCHAR *path)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    if (showStats || logPerformance)
        QueryPerformanceFrequency(&frequency);
    report = _wfopen(path, L"w");
    debugLine("DivaFrame " DIVAFRAME_VERSION " | %04u-%02u-%02u %02u:%02u:%02u local | HUD %s | timing log %s\n",
              t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
              showStats ? "on" : "off", logPerformance ? "on" : "off");
    char mode[64];
    DWORD length = GetEnvironmentVariableA("DIVA_GAMEMODE_REQUEST", mode, sizeof(mode));
    debugLine("GameMode launch method: %s\n", length && length < sizeof(mode) ? mode : "external/unknown");
    if (!logPerformance)
        return;
    debugLine("GPU load and clocks sampled at 4 Hz. CPU peak = busiest logical core; game CPU 100%% = one core. RAM PSI = 10s stall %% (some). -1 = unavailable.\n");
    debugLine("Pre-Present intervals, including loading and pauses. Slow frame counts are cumulative within each sample.\n");
    WCHAR folder[32768];
    const WCHAR *slash = wcsrchr(path, L'\\');
    if (!slash || slash - path > 32700)
        return;
    size_t prefix = slash - path + 1;
    wmemcpy(folder, path, prefix);
    wcscpy(folder + prefix, L"logs");
    CreateDirectoryW(folder, NULL);
    char name[60];
    snprintf(name, sizeof(name), "%04u%02u%02u-%02u%02u%02u-%lu.csv",
             t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
    swprintf(folder + prefix, ARRAYSIZE(folder) - prefix, L"logs\\%hs", name);
    csv = _wfopen(folder, L"w");
    if (csv) {
        fprintf(csv, "elapsed_s,window_s,frames,fps,avg_ms,p95_ms,p99_ms,max_ms,over_20ms,over_33_33ms,over_50ms,over_100ms,"
                     "gpu_busy_pct,gpu_mhz,gpu_temp_c,vram_used_mib,gtt_used_mib,system_cpu_pct,busiest_core_pct,game_cpu_pct,ram_available_mib,memory_psi_some_avg10_pct,power,battery_pct\n");
        fflush(csv);
        debugLine("CSV: logs/%s\n", name);
    } else {
        debugLine("Could not open CSV. Timing summaries will still appear here.\n");
    }
    if (!csv && !report) {
        logPerformance = FALSE;
        return;
    }
    // The telemetry worker runs for the life of the process. Keep its code
    // mapped even if the loader releases its module handle early.
    HMODULE module;
    HANDLE worker = NULL;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           (LPCWSTR)&sensorLock, &module))
        worker = CreateThread(NULL, 0, collectHardware, NULL, 0, NULL);
    if (worker)
        CloseHandle(worker);
    else
        debugLine("Sensor thread unavailable, Windows error %lu.\n", GetLastError());
}

static void describeSwapChain(IDXGISwapChain *swap)
{
    hudFailed = hudReady = FALSE;
    if (!swap || !report)
        return;
    DXGI_SWAP_CHAIN_DESC desc;
    if (SUCCEEDED(IDXGISwapChain_GetDesc(swap, &desc)))
        debugLine("Swap chain: %ux%u, DXGI format %u, samples %u, buffers %u, %s\n",
                  desc.BufferDesc.Width, desc.BufferDesc.Height, desc.BufferDesc.Format,
                  desc.SampleDesc.Count, desc.BufferCount, desc.Windowed ? "windowed" : "fullscreen");
    IDXGIDevice *device = NULL;
    if (SUCCEEDED(IDXGISwapChain_GetDevice(swap, &IID_IDXGIDevice, (void **)&device))) {
        IDXGIAdapter *adapter = NULL;
        if (SUCCEEDED(IDXGIDevice_GetAdapter(device, &adapter))) {
            DXGI_ADAPTER_DESC info;
            if (SUCCEEDED(IDXGIAdapter_GetDesc(adapter, &info)))
                debugLine("Adapter: %ls (%04x:%04x)\n", info.Description, info.VendorId, info.DeviceId);
            IDXGIAdapter_Release(adapter);
        }
        IDXGIDevice_Release(device);
    }
}

// A tiny opaque bitmap is copied straight into the back buffer. No shader
// compilation, GPU readback, render state changes or retained swap-chain refs.
enum { HUD_W = 340, HUD_H = 35 };
static DWORD pixels[HUD_H][HUD_W];
static void makeHud(double fps, double ms)
{
    static const char alphabet[] = "0123456789.FPSM-";
    static const BYTE glyphs[][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
        {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30},
        {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14},
        {0,0,0,0,0,6,6}, {31,16,16,30,16,16,16},
        {30,17,17,30,16,16,16}, {15,16,16,14,1,1,30},
        {17,27,21,21,17,17,17}, {0,0,0,31,0,0,0}
    };
    char text[48] = "--.- FPS   --.- MS";
    if (ms > 0)
        snprintf(text, sizeof(text), "%.1f FPS  %.1f MS", fps, ms);
    for (int y = 0; y < HUD_H; ++y)
        for (int x = 0; x < HUD_W; ++x)
            pixels[y][x] = 0xff101010;
    for (int i = 0; text[i] && 9 + 18*i + 15 <= HUD_W; ++i) {
        const char *glyph = strchr(alphabet, text[i]);
        if (!glyph)
            continue;
        for (int y = 0; y < 21; ++y)
            for (int x = 0; x < 15; ++x)
                if (glyphs[glyph - alphabet][y/3] & (16 >> (x/3)))
                    pixels[7+y][9+18*i+x] = 0xffffffff;
    }
}

static void drawHud(IDXGISwapChain *swap)
{
    if (!swap || hudFailed)
        return;
    ID3D11Texture2D *buffer = NULL;
    HRESULT hr = IDXGISwapChain_GetBuffer(swap, 0, &IID_ID3D11Texture2D, (void **)&buffer);
    if (FAILED(hr)) {
        debugLine("HUD unavailable: GetBuffer failed (0x%08lx).\n", (unsigned long)hr);
        hudFailed = TRUE;
        return;
    }
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(buffer, &desc);
    BOOL rgba = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    if (rgba && desc.Width >= HUD_W+12 && desc.Height >= HUD_H+12 &&
        desc.SampleDesc.Count == 1 && desc.Usage == D3D11_USAGE_DEFAULT) {
        ID3D11Device *device;
        ID3D11DeviceContext *context;
        ID3D11Texture2D_GetDevice(buffer, &device);
        ID3D11Device_GetImmediateContext(device, &context);
        D3D11_BOX box = {12, 12, 0, 12+HUD_W, 12+HUD_H, 1};
        ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)buffer,
                                             0, &box, pixels, sizeof(pixels[0]), 0);
        ID3D11DeviceContext_Release(context);
        ID3D11Device_Release(device);
        if (!hudReady)
            debugLine("HUD: top left, %ux%u back buffer, format %u.\n", desc.Width, desc.Height, desc.Format);
        hudReady = TRUE;
    } else {
        debugLine("HUD skipped: %ux%u, format %u, samples %u, usage %u. Timing continues.\n",
                  desc.Width, desc.Height, desc.Format, desc.SampleDesc.Count, desc.Usage);
        hudFailed = TRUE;
    }
    ID3D11Texture2D_Release(buffer);
}

static int compareMs(const void *left, const void *right)
{
    double a = *(const double *)left, b = *(const double *)right;
    return (a > b) - (a < b);
}

static void writeSample(double elapsed, double fps, double avg)
{
    unsigned n = frameCount;
    qsort(intervals, n, sizeof(intervals[0]), compareMs);
    // Walk only the slow tail of the sorted sample. Each threshold is strict.
    unsigned i = n;
    while (i && intervals[i-1] > 100) --i;
    unsigned over100 = n-i;
    while (i && intervals[i-1] > 50) --i;
    unsigned over50 = n-i;
    while (i && intervals[i-1] > 1000.0/30) --i;
    unsigned over33 = n-i;
    while (i && intervals[i-1] > 20) --i;
    unsigned slow = n-i;
    double p95 = intervals[(95*n-1)/100], p99 = intervals[(99*n-1)/100], worst = intervals[n-1];
    Hardware h = takeHardware();
    const char *power = h.ac == 1 ? "AC" : h.ac == 0 ? "battery" : "unknown";
    debugLine("[%7.1fs] %5.1f FPS | %u frames in %.2fs | ms avg %.2f p95 %.2f p99 %.2f max %.2f | >20/33.33/50/100ms: %u/%u/%u/%u"
              " | GPU %.0f%% %.0fMHz %.1fC VRAM/GTT %d/%dMiB | CPU %.0f%% peak %.0f%% game %.0f%% | RAM avail %dMiB PSI %.2f%% | %s %d%%\n",
              elapsed, fps, n, windowMs/1000, avg, p95, p99, worst, slow, over33, over50, over100,
              h.gpu, h.mhz, h.temp, h.vram, h.gtt, h.systemCpu, h.peakCpu, h.gameCpu, h.available, h.pressure, power, h.battery);
    if (csv) {
        fprintf(csv, "%.3f,%.3f,%u,%.2f,%.3f,%.3f,%.3f,%.3f,%u,%u,%u,%u,"
                     "%.1f,%.0f,%.1f,%d,%d,%.1f,%.1f,%.1f,%d,%.2f,%s,%d\n",
                elapsed, windowMs/1000, n, fps, avg, p95, p99, worst, slow, over33, over50, over100,
                h.gpu, h.mhz, h.temp, h.vram, h.gtt, h.systemCpu, h.peakCpu, h.gameCpu, h.available, h.pressure, power, h.battery);
        fflush(csv);
    }
}

static void performanceFrame(IDXGISwapChain *swap)
{
    if (!frequency.QuadPart)
        return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!lastFrame.QuadPart) {
        firstFrame = now;
        if (showStats)
            makeHud(0, 0);
    } else if (now.QuadPart > lastFrame.QuadPart) {
        double ms = (now.QuadPart - lastFrame.QuadPart) * 1000.0 / frequency.QuadPart;
        if (logPerformance)
            intervals[frameCount] = ms;
        ++frameCount;
        windowMs += ms;
        if (windowMs >= 1000 || frameCount == ARRAYSIZE(intervals)) {
            double avg = windowMs/frameCount, fps = 1000/avg;
            if (showStats)
                makeHud(fps, avg);
            if (logPerformance)
                writeSample((now.QuadPart - firstFrame.QuadPart)/(double)frequency.QuadPart, fps, avg);
            frameCount = 0;
            windowMs = 0;
        }
    }
    lastFrame = now;
    if (showStats)
        drawHud(swap);
}
