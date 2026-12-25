#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <stddef.h>
#include <stdio.h>
#include <wchar.h>
#include "Performance.h"

extern IMAGE_DOS_HEADER __ImageBase;
static WCHAR logPath[32768];
static BYTE *game;
static LONG sceneFilter;
static BOOL limitScene;

typedef struct { LONG width, height; } Resolution;
static const Resolution native = {0, 0}, low = {1024, 576};
static Resolution menuSize, customizationSize, gameplaySize;
static BOOL invalidMenu, invalidCustomization, invalidGameplay;

static BOOL sameSize(Resolution a, Resolution b)
{
    return a.width == b.width && a.height == b.height;
}

static BOOL parseSize(const WCHAR *text, Resolution *out)
{
    if (!_wcsicmp(text, L"native")) {
        *out = native;
        return TRUE;
    }
    WCHAR *end;
    if (*text < L'0' || *text > L'9')
        return FALSE;
    LONG w = wcstol(text, &end, 10);
    if ((*end != L'x' && *end != L'X') || end[1] < L'0' || end[1] > L'9')
        return FALSE;
    LONG h = wcstol(end + 1, &end, 10);
    if (*end || w < 960 || w > 16384 || h < 540 || h > 16384 || w * 9 != h * 16)
        return FALSE;
    *out = (Resolution){w, h};
    return TRUE;
}

static BOOL readSize(const WCHAR *ini, const WCHAR *key, Resolution *out)
{
    WCHAR text[32];
    DWORD length = GetPrivateProfileStringW(L"Resolution", key, L"", text, ARRAYSIZE(text), ini);
    return !length || (length < ARRAYSIZE(text) - 1 && parseSize(text, out));
}

static void readResolutions(const WCHAR *ini)
{
    // Old INIs used a single flag for native menus and a fixed gameplay size.
    menuSize = GetPrivateProfileIntW(L"Graphics", L"NativeMenus", 0, ini) ? native : low;
    gameplaySize = low;
    invalidMenu = !readSize(ini, L"MenuResolution", &menuSize);
    customizationSize = menuSize;
    invalidCustomization = !readSize(ini, L"CustomizationResolution", &customizationSize);
    invalidGameplay = !readSize(ini, L"GameplayResolution", &gameplaySize);
}

static BOOL allSizesEqual(Resolution size)
{
    return sameSize(menuSize, size) && sameSize(customizationSize, size) && sameSize(gameplaySize, size);
}

enum { FILTER_LINEAR = 1, FILTER_SHARPEN4 = 3, FILTER_CONE4 = 4, FILTER_CONE2 = 5 };

// Only the fields used by this plugin are named. The offsets are specific
// to the executable checked by supportedBuild().
typedef struct {
    BYTE reserved0[8];
    LONG supersampling;
    BYTE reserved1[0x1c - 0x0c];
    LONG reduced, preset, alternateMode;
    BYTE reserved2[0xfc0 - 0x28];
    LONG baseWidth, baseHeight, targetWidth, targetHeight;
    LONG width[5], height[5], allocatedWidth[5], allocatedHeight[5];
    BYTE reserved3[0x1180 - 0x1020];
    LONG screenWidth, screenHeight;
    BYTE reserved4[0x18e0 - 0x1188];
    LONG filter;
} Renderer;
_Static_assert(offsetof(Renderer, reduced) == 0x1c, "renderer mode");
_Static_assert(offsetof(Renderer, width) == 0xfd0, "viewport");
_Static_assert(offsetof(Renderer, allocatedHeight) == 0x100c, "allocation");
_Static_assert(offsetof(Renderer, screenWidth) == 0x1180, "display");
_Static_assert(offsetof(Renderer, filter) == 0x18e0, "upscale filter");

typedef struct {
    int state;
    BYTE reserved[0x1c - sizeof(int)];
    int substate;
} GameState;
static Renderer *lastRenderer;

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
typedef void (*SetViewport)(Renderer *renderer, BYTE allocate, int preset);
static SetViewport setViewport;
static const volatile GameState *gameState;
static int lastState, lastSubstate;
static BOOL switchingBlocked;
static Resolution customViewport;

static BOOL supportsSwitching(const BYTE *image)
{
    return fingerprint(image + 0x2c4810, 8) == 0xd285803a &&
           fingerprint(image + 0x2c4830, 8) == 0x3a17b542 &&
           fingerprint(image + 0x4a2010, 0x2e6) == 0x734fba48 &&
           fingerprint(image + 0x25b9d4, 24) == 0x726ba09b &&
           !memcmp(image + 0xc8df08, "CUSTOMIZE", sizeof("CUSTOMIZE"));
}

// PV selection and its Customization screen share the same state. Query the
// registered CustomizeSelectorTask without constructing it or following its
// preview pointer, which can outlive the visible screen.
static BOOL supportsSelector(const BYTE *image)
{
    return fingerprint(image + 0x687bc4, 57) == 0xe2138f01 &&
           fingerprint(image + 0x687cb0, 21) == 0x3b1b6744 &&
           fingerprint(image + 0x2c9960, 39) == 0x3e7ef658 &&
           fingerprint(image + 0x2c9a00, 39) == 0x0842e4cf &&
           !memcmp(image + 0xcc4548, "CustomizeSel", sizeof("CustomizeSel"));
}

static BOOL selectorActive(void)
{
    typedef BYTE (*TaskActive)(const void *);
    TaskActive active = (TaskActive)(game + 0x2c9960);
    return *(void *volatile *)(game + 0xcc105f8) && active(game + 0xcc6f100);
}

static BOOL (*songCustomizationActive)(void);
typedef enum { GAMEPLAY, MENU, CUSTOMIZATION } Screen;
static Screen lastScreen;

static Screen currentScreen(int state, int substate)
{
    if (state == 7)
        return CUSTOMIZATION;
    if (state == 2 && (substate == 5 || substate == 6)) {
        if (songCustomizationActive && songCustomizationActive())
            return CUSTOMIZATION;
        return substate == 5 ? MENU : GAMEPLAY;
    }
    if (state == 6 || state == 9 || state == 10 || state == 11)
        return MENU;
    return GAMEPLAY;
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
    BOOL allNative = allSizesEqual(native);
    BOOL allLow = allSizesEqual(low);
    if (limitScene && !allNative && supportedBuild(image)) {
        game = image;
        // Check the reduced mode's filter initializer and the final scene
        // upscale dispatch separately. A mismatch leaves filtering alone.
        if (fingerprint(game + 0x4a117c, 17) != 0x191aedb8 ||
            fingerprint(game + 0x4a6cf9, 10) != 0x09d4ccdb)
            sceneFilter = 0;
        else if (!allLow && supportsSwitching(game)) {
            gameState = (const volatile GameState *)(game + 0xcc61078);
            setViewport = (SetViewport)(game + 0x4a2010);
            if (supportsSelector(game))
                songCustomizationActive = selectorActive;
        }
        requestSceneLimit(game);
    }
    startPerformanceLog(logPath);
    if (invalidMenu)
        debugLine("Invalid MenuResolution. Using the legacy menu setting.\n");
    if (invalidCustomization)
        debugLine("Invalid CustomizationResolution. Using MenuResolution.\n");
    if (invalidGameplay)
        debugLine("Invalid GameplayResolution. Using 1024x576.\n");
    if (setViewport && !songCustomizationActive)
        debugLine("Song-specific Customization detection unavailable. Using MenuResolution there.\n");
    if (!limitScene || allNative)
        debugLine("Scene resolution unchanged.\n");
    else if (!game)
        debugLine("Game build not recognized; scene resolution unchanged.\n");
    else if (setViewport)
        debugLine("Independent resolutions enabled. Reserving full-size targets.\n");
    else
        debugLine(allLow ? "Requesting 1024x576 throughout.\n" :
                            "Viewport switching unsupported; requesting 1024x576 throughout.\n");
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
static void smoothScene(Renderer *r)
{
    if (!sceneFilter || r->reduced != 1 || r->supersampling ||
        r->width[0] >= r->screenWidth || r->height[0] >= r->screenHeight)
        return;
    InterlockedCompareExchange(&r->filter, sceneFilter, FILTER_SHARPEN4);
}

// Avoid reallocating GPU resources during transitions. The original scene
// dimensions may be padded to a multiple of 16. Never exceed the allocation.
static LONG padded(LONG size)
{
    return (size + 15) & ~15;
}

static BOOL canSwitch(const Renderer *r)
{
    int width = r->screenWidth, height = r->screenHeight;
    return width >= 960 && height >= 540 && width <= 16384 && height <= 16384 &&
           !r->supersampling && !r->alternateMode && r->preset == 1 &&
           r->baseWidth == width && r->baseHeight == height &&
           r->targetWidth == width && r->targetHeight == height &&
           r->allocatedWidth[0] >= padded(width) && r->allocatedHeight[0] >= padded(height);
}

static void switchScene(Renderer *r, Resolution size)
{
    LONG reducedFilter = sceneFilter ? sceneFilter : FILTER_SHARPEN4;
    LONG expected = r->reduced ? reducedFilter : FILTER_LINEAR;
    if ((r->reduced != 0 && r->reduced != 1) || r->filter != expected || !canSwitch(r)) {
        debugLine("Switching paused: incompatible targets or filter. Retrying on resize.\n");
        switchingBlocked = TRUE;
        return;
    }
    Resolution screen = {r->screenWidth, r->screenHeight};
    if (size.width > screen.width || size.height > screen.height) {
        debugLine("Requested %ldx%ld exceeds the display. Using native size.\n", size.width, size.height);
        size = native;
    }
    if (sameSize(size, native))
        size = screen;

    BOOL reduced = !sameSize(size, screen);
    BOOL custom = reduced && !sameSize(size, low);
    Resolution viewport = {padded(size.width), padded(size.height)};
    customViewport = custom ? viewport : native;
    if (r->reduced == reduced && r->width[0] == viewport.width && r->height[0] == viewport.height)
        return;

    // Keep the proven 576p preset. For other sizes the engine derives the
    // viewport from target / base, then updates all mip sizes and shader
    // constants. Restore the full target dimensions before post-processing.
    r->reduced = reduced && !custom;
    if (custom) {
        r->targetWidth = size.width;
        r->targetHeight = size.height;
    }
    setViewport(r, FALSE, 1);
    r->targetWidth = screen.width;
    r->targetHeight = screen.height;
    if (r->width[0] != viewport.width || r->height[0] != viewport.height) {
        debugLine("Unexpected viewport for %ldx%ld. Restoring native resolution.\n", size.width, size.height);
        r->reduced = 0;
        setViewport(r, FALSE, 1);
        r->filter = FILTER_LINEAR;
        switchingBlocked = TRUE;
        return;
    }
    r->reduced = reduced;
    r->filter = reduced ? reducedFilter : FILTER_LINEAR;
}

// Recheck the memory range on renderer changes, resizes and menu transitions.
__declspec(dllexport) void OnFrame(IDXGISwapChain *swap)
{
    if (showStats || logPerformance)
        performanceFrame(swap);
    if (!game)
        return;
    Renderer *r = *(Renderer **)(game + 0x1148660);
    int state = gameState ? gameState->state : -1;
    int substate = gameState ? gameState->substate : -1;
    if (!r) {
        lastRenderer = NULL;
        return;
    }
    Screen screen = currentScreen(state, substate);
    if (r == lastRenderer) {
        if (!gameState || switchingBlocked)
            return;
        // Song loading can reapply the engine's 576p preset within state 2:7.
        if (state == lastState && substate == lastSubstate && screen == lastScreen &&
            (!customViewport.width || (r->width[0] == customViewport.width &&
                                       r->height[0] == customViewport.height)))
            return;
    }
    MEMORY_BASIC_INFORMATION mem;
    if (!VirtualQuery(r, &mem, sizeof(mem)) || mem.State != MEM_COMMIT ||
        (mem.Protect != PAGE_READWRITE && mem.Protect != PAGE_WRITECOPY) ||
        mem.RegionSize < sizeof(*r) ||
        (ULONG_PTR)r - (ULONG_PTR)mem.BaseAddress > mem.RegionSize - sizeof(*r))
        return;
    if (r->width[0] <= 0 || r->height[0] <= 0)
        return;
    if (gameState && !*(void **)(game + 0x1148698))
        return; // Shader constants have not been initialized yet.
    if (r != lastRenderer)
        switchingBlocked = FALSE;
    lastRenderer = r;
    if (gameState) {
        lastState = state;
        lastSubstate = substate;
        lastScreen = screen;
        static const char *const labels[] = {"gameplay", "menu", "customization"};
        switchScene(r, screen == CUSTOMIZATION ? customizationSize :
                       screen == MENU ? menuSize : gameplaySize);
        debugLine("Viewport: %s, %ldx%ld, filter %ld, state %d:%d.\n",
                  switchingBlocked ? "unchanged" : labels[screen],
                  r->width[0], r->height[0], r->filter, state, substate);
    } else {
        smoothScene(r);
        debugLine("3D scene: %ldx%ld, screen %ldx%ld, filter %ld.\n",
                  r->width[0], r->height[0], r->screenWidth, r->screenHeight, r->filter);
    }
}

// DivaModLoader calls PreInit before the game creates its DXVK device.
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
        readResolutions(ini);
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
