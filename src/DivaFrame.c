// DivaModLoader calls PreInit before the game creates its DXVK device.
// Single translation unit. See the Makefile for build flags.
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include <wchar.h>
#include "Performance.h"

extern IMAGE_DOS_HEADER __ImageBase;
static WCHAR logPath[32768];
static BYTE *game;
static BYTE *lastRenderer;
static LONG sceneFilter;
static BOOL limitScene, nativeMenus;

enum { FILTER_LINEAR = 1, FILTER_SHARPEN4 = 3, FILTER_CONE4 = 4, FILTER_CONE2 = 5 };

// FNV-1a fingerprints identify the expected renderer instructions without
// bundling fragments of the executable. Used only for version detection.
static DWORD fingerprint(const BYTE *p, size_t length)
{
    DWORD value = 2166136261u;
    while (length--)
        value = (value ^ *p++) * 16777619u;
    return value;
}

// Verify this build's 3D renderer settings, getter, and target dimensions.
static BOOL supportedBuild(const BYTE *image)
{
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)image;
    if (!image || dos->e_magic != IMAGE_DOS_SIGNATURE ||
        dos->e_lfanew < (LONG)sizeof(*dos) || dos->e_lfanew > 4096 - (LONG)sizeof(IMAGE_NT_HEADERS64))
        return FALSE;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(image + dos->e_lfanew);
    static const int widths[] = {1280, 1024, 1024, 960};
    static const int heights[] = {720, 576, 576, 544};
    return nt->Signature == IMAGE_NT_SIGNATURE &&
        nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
        nt->FileHeader.TimeDateStamp == 0x635b31ab &&
        nt->OptionalHeader.SizeOfImage == 0x23e73000 &&
        fingerprint(image + 0x2b64ed, 17) == 0x6f0dc08f &&
        fingerprint(image + 0x49f8d0, 8) == 0x65515b48 &&
        fingerprint(image + 0x4a2076, 6) == 0xf43f527a &&
        !memcmp(image + 0xcce8c0, widths, sizeof(widths)) &&
        !memcmp(image + 0xcce870, heights, sizeof(heights));
}

// The game has separate storage for the allocated targets and the active
// viewport. Use its non-allocating update path only on the recognized build.
typedef void (*SetViewport)(BYTE *renderer, BYTE allocate, int preset);
static SetViewport setViewport;
static const volatile int *gameState;
static BOOL menuActive;

static BOOL supportsMenus(const BYTE *image)
{
    return fingerprint(image + 0x2c4810, 8) == 0xd285803a &&
           fingerprint(image + 0x4a2010, 0x2e6) == 0x734fba48 &&
           fingerprint(image + 0x25b9d4, 24) == 0x726ba09b &&
           !memcmp(image + 0xc8df08, "CUSTOMIZE", sizeof("CUSTOMIZE"));
}

static BOOL isMenu(int state)
{
    // CS menu, customization, main menu, song selection and T-shirt editor.
    // Rhythm gameplay (2), loading and unknown states use the smaller viewport.
    return state == 6 || state == 7 || state == 9 || state == 10 || state == 11;
}

// The game uses this flag when it allocates its 3D targets. Respect the
// engine's exclusions for supersampling and leave the swap chain and MSAA alone.
static void requestSceneLimit(BYTE *image)
{
    if (!image || setViewport || *(int *)(image + 0x14ab978) || image[0x14ab980])
        return;
    LONG *hdRes = (LONG *)(image + 0x14ab97c);
    MEMORY_BASIC_INFORMATION mem;
    if (VirtualQuery(hdRes, &mem, sizeof(mem)) && mem.State == MEM_COMMIT &&
        (mem.Protect == PAGE_READWRITE || mem.Protect == PAGE_WRITECOPY))
        InterlockedCompareExchange(hdRes, 1, 0);
}

__declspec(dllexport) void Init(void)
{
    if (!logPath[0])
        return;
    BYTE *image = (BYTE *)GetModuleHandleW(NULL);
    if (limitScene && supportedBuild(image)) {
        game = image;
        // Check the reduced mode's filter initializer and the final scene
        // upscale dispatch separately. A mismatch leaves filtering alone.
        if (fingerprint(game + 0x4a117c, 17) != 0x191aedb8 ||
            fingerprint(game + 0x4a6cf9, 10) != 0x09d4ccdb)
            sceneFilter = 0;
        else if (nativeMenus && supportsMenus(game)) {
            gameState = (const volatile int *)(game + 0xcc61078);
            setViewport = (SetViewport)(game + 0x4a2010);
        }
        requestSceneLimit(game);
    }
    startPerformanceLog(logPath);
    debugLine(!limitScene ? "Scene limit off.\n" :
              setViewport ? "Native menus requested. Reserving full-size targets.\n" :
              game ? "Scene limit requested. Waiting for renderer.\n" :
                     "Game build not recognized; scene resolution unchanged.\n");
}

// Reapply after display settings are read, before scene targets are allocated.
__declspec(dllexport) void D3DInit(void *swap, void *device, void *context)
{
    (void)device; (void)context;
    describeSwapChain(swap);
    requestSceneLimit(game);
}

__declspec(dllexport) void OnResize(IDXGISwapChain *swap)
{
    lastRenderer = NULL;
    describeSwapChain(swap);
}

// The low-resolution preset sharpens the scene by default. Replace only that
// preset's magnification filter; leave native-size output and other mods alone.
static void smoothScene(BYTE *render, int w, int h, DWORD protection)
{
    if (!sceneFilter || *(int *)(render + 0x1c) != 1 || *(int *)(render + 8) ||
        w >= *(int *)(render + 0x1180) || h >= *(int *)(render + 0x1184) ||
        (protection != PAGE_READWRITE && protection != PAGE_WRITECOPY))
        return;
    InterlockedCompareExchange((LONG *)(render + 0x18e0), sceneFilter, FILTER_SHARPEN4);
}

// Avoid reallocating GPU resources during transitions. The original scene
// dimensions may be padded to a multiple of 16. Never exceed the allocation.
static BOOL canSwitch(BYTE *r, DWORD protection)
{
    int width = *(int *)(r + 0x1180), height = *(int *)(r + 0x1184);
    return (protection == PAGE_READWRITE || protection == PAGE_WRITECOPY) &&
           width > 1024 && height > 576 && width <= 16384 && height <= 16384 &&
           !*(int *)(r + 8) && !*(int *)(r + 0x24) &&
           *(int *)(r + 0x20) == 1 &&
           *(int *)(r + 0xfc0) == width && *(int *)(r + 0xfc4) == height &&
           *(int *)(r + 0xfc8) == width && *(int *)(r + 0xfcc) == height &&
           *(int *)(r + 0xff8) >= ((width+15) & ~15) &&
           *(int *)(r + 0x100c) >= ((height+15) & ~15);
}

static void switchScene(BYTE *r, BOOL menu)
{
    LONG *mode = (LONG *)(r + 0x1c);
    LONG *filter = (LONG *)(r + 0x18e0);
    LONG reducedFilter = sceneFilter ? sceneFilter : FILTER_SHARPEN4;
    LONG desired = menu ? 0 : 1;
    LONG expected = *mode ? reducedFilter : FILTER_LINEAR;
    if ((*mode != 0 && *mode != 1) || *filter != expected) {
        debugLine("Viewport switching stopped: renderer settings changed externally.\n");
        gameState = NULL;
        return;
    }
    menuActive = menu;
    if (*mode != desired) {
        *mode = desired;
        setViewport(r, FALSE, 1);
        *filter = menu ? FILTER_LINEAR : reducedFilter;
    }
    debugLine("Viewport: %s, %dx%d, filter %ld.\n", menu ? "menu" : "reduced",
              *(int *)(r + 0xfd0), *(int *)(r + 0xfe4), *filter);
}

// Recheck the memory range on renderer changes, resizes and menu transitions.
__declspec(dllexport) void OnFrame(IDXGISwapChain *swap)
{
    if (showStats || logPerformance)
        performanceFrame(swap);
    if (!game)
        return;
    BYTE *render = *(BYTE **)(game + 0x1148660);
    BOOL menu = gameState && isMenu(*gameState);
    if (render == lastRenderer && (!gameState || menu == menuActive))
        return;
    if (!render) {
        lastRenderer = NULL;
        return;
    }
    MEMORY_BASIC_INFORMATION mem;
    if (!VirtualQuery(render, &mem, sizeof(mem)) || mem.State != MEM_COMMIT ||
        (mem.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        mem.RegionSize < 0x18e4 ||
        (ULONG_PTR)render - (ULONG_PTR)mem.BaseAddress > mem.RegionSize - 0x18e4)
        return;
    int w = *(const int *)(render + 0xfd0), h = *(const int *)(render + 0xfe4);
    if (w <= 0 || h <= 0)
        return;
    if (gameState && !*(void **)(game + 0x1148698))
        return; // Shader constants have not been initialized yet.
    BOOL newRenderer = render != lastRenderer;
    lastRenderer = render;
    if (gameState) {
        if (canSwitch(render, mem.Protect)) {
            switchScene(render, menu);
            if (!newRenderer)
                return;
            w = *(int *)(render + 0xfd0);
            h = *(int *)(render + 0xfe4);
        } else {
            debugLine("Native menus unavailable with these targets. Keeping the game viewport.\n");
            gameState = NULL;
        }
    }
    smoothScene(render, w, h, mem.Protect);
    debugLine("3D scene: %dx%d; screen: %dx%d; reduced mode: %d\n",
              w, h, *(const int *)(render + 0x1180), *(const int *)(render + 0x1184),
              *(const int *)(render + 0x1c));
    int filter = *(const int *)(render + 0x18e0);
    debugLine("Scene filter: %d (%s)\n", filter,
              filter == FILTER_CONE4 ? "4-tap smoothing" :
              filter == FILTER_CONE2 ? "2-tap smoothing" :
              filter == FILTER_LINEAR ? "bilinear" :
              filter == FILTER_SHARPEN4 ? "4-tap sharpening" : "other");
}

__declspec(dllexport) void PreInit(void)
{
    static WCHAR ini[32768], config[32768];
    const WCHAR filename[] = L"DivaFrame.ini";
    DWORD len = GetModuleFileNameW((HMODULE)&__ImageBase, ini, ARRAYSIZE(ini));
    if (!len || len >= ARRAYSIZE(ini))
        return;
    WCHAR *base = wcsrchr(ini, L'\\');
    if (!base || (base + 1 - ini) + ARRAYSIZE(filename) > ARRAYSIZE(ini))
        return;
    wcscpy(base + 1, filename);
    wcscpy(logPath, ini);
    wcscpy(logPath + wcslen(logPath) - 3, L"log");
    showStats = GetPrivateProfileIntW(L"Graphics", L"ShowStats", 0, ini);
    logPerformance = GetPrivateProfileIntW(L"Debug", L"LogPerformance", 0, ini);
    limitScene = GetPrivateProfileIntW(L"Graphics", L"LimitSceneResolution", 0, ini);
    if (limitScene) {
        nativeMenus = GetPrivateProfileIntW(L"Graphics", L"NativeMenus", 0, ini);
        UINT filter = GetPrivateProfileIntW(L"Graphics", L"SceneFilter", 0, ini);
        if (filter == FILTER_LINEAR || filter == FILTER_CONE4 || filter == FILTER_CONE2)
            sceneFilter = filter;
    }

    // Keep unrelated launcher options. DXVK reads semicolon-separated options
    // from the Windows environment, with later values taking precedence.
    len = GetEnvironmentVariableW(L"DXVK_CONFIG", config, ARRAYSIZE(config));
    if (len >= ARRAYSIZE(config))
        return;
    config[len] = 0;
    // Leave multisampled menu render targets and their resolves intact.
    const WCHAR *options[2];
    unsigned count = 0;
    if (GetPrivateProfileIntW(L"Graphics", L"DisableAnisotropy", 0, ini))
        options[count++] = L"d3d11.samplerAnisotropy = 0";
    static const WCHAR *const biases[] = {
        L"", L"d3d11.samplerLodBias = 0.25", L"d3d11.samplerLodBias = 0.5",
        L"d3d11.samplerLodBias = 0.75", L"d3d11.samplerLodBias = 1.0"
    };
    UINT bias = GetPrivateProfileIntW(L"Graphics", L"MipBiasQuarters", 0, ini);
    if (bias > 0 && bias < ARRAYSIZE(biases))
        options[count++] = biases[bias];

    for (unsigned i = 0; i < count; i++) {
        size_t n = wcslen(options[i]);
        if (len + (len != 0) + n >= ARRAYSIZE(config))
            return;
        if (len)
            config[len++] = L';';
        wcscpy(config + len, options[i]);
        len += n;
    }
    if (count)
        SetEnvironmentVariableW(L"DXVK_CONFIG", config);
}
