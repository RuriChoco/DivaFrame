// Headless checks using the release preset, a mock renderer and a fake clock.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <assert.h>

static LONGLONG ticks = 1;
static BOOL testClock(LARGE_INTEGER *value)
{
    value->QuadPart = ticks;
    return TRUE;
}

#define QueryPerformanceCounter testClock
#include "../src/DivaFrame.c"

static void checkExports(void)
{
    HMODULE dll = LoadLibraryW(L".\\build\\DivaFrame.dll");
    assert(dll);
    const char *callbacks[] = {"PreInit", "Init", "D3DInit", "OnFrame", "OnResize"};
    for (size_t i = 0; i < ARRAYSIZE(callbacks); ++i)
        assert(GetProcAddress(dll, callbacks[i]));
    FreeLibrary(dll);
}

static void checkRenderer(void)
{
    Renderer r = {.reduced = 1, .screenWidth = 1920, .screenHeight = 1080,
                  .width = {1920}, .height = {1080}, .filter = FILTER_SHARPEN4};
    smoothScene(&r);
    assert(r.filter == FILTER_SHARPEN4);
    r.width[0] = 1024;
    r.height[0] = 576;
    smoothScene(&r);
    assert(r.filter == FILTER_CONE2);
    r.filter = FILTER_LINEAR;
    smoothScene(&r);
    assert(r.filter == FILTER_LINEAR);
}

static unsigned switches;
static void fakeViewport(Renderer *r, BYTE allocate, int preset)
{
    assert(!allocate && preset == 1);
    r->width[0] = r->reduced ? 1024 : (r->targetWidth + 15) & ~15;
    r->height[0] = r->reduced ? 576 : (r->targetHeight + 15) & ~15;
    assert(r->width[0] <= r->allocatedWidth[0] && r->height[0] <= r->allocatedHeight[0]);
    ++switches;
}

static void checkSettings(void)
{
    Resolution size;
    assert(parseSize(L"Native", &size) && sameSize(size, native));
    assert(parseSize(L"1280X720", &size) && size.width == 1280 && size.height == 720);
    assert(!parseSize(L"1280", &size));
    assert(!parseSize(L"0x0", &size));
    assert(!parseSize(L"1280x720p", &size));
    assert(!parseSize(L"1920x720", &size));
    assert(!parseSize(L"99999999999999999x900", &size));

    const WCHAR *path = L".\\build\\tests\\resolution-test.ini";
    DeleteFileW(path);
    assert(WritePrivateProfileStringW(L"Graphics", L"NativeMenus", L"0", path));
    readResolutions(path);
    assert(sameSize(menuSize, low) && sameSize(gameplaySize, low));
    assert(allSizesEqual(low));
    assert(WritePrivateProfileStringW(L"Graphics", L"NativeMenus", L"1", path));
    readResolutions(path);
    assert(sameSize(menuSize, native) && sameSize(gameplaySize, low));
    assert(sameSize(customizationSize, native));
    assert(WritePrivateProfileStringW(L"Resolution", L"MenuResolution", L"1600x900", path));
    assert(WritePrivateProfileStringW(L"Resolution", L"GameplayResolution", L"bad", path));
    readResolutions(path);
    assert(!invalidMenu && invalidGameplay && menuSize.width == 1600 && sameSize(gameplaySize, low));
    assert(sameSize(customizationSize, menuSize) && !invalidCustomization);
    assert(WritePrivateProfileStringW(L"Resolution", L"CustomizationResolution", L"broken", path));
    readResolutions(path);
    assert(invalidCustomization && sameSize(customizationSize, menuSize));
    assert(WritePrivateProfileStringW(L"Resolution", L"CustomizationResolution", L"1920x1080", path));
    assert(WritePrivateProfileStringW(L"Resolution", L"GameplayResolution", L"1280x720", path));
    readResolutions(path);
    assert(!invalidGameplay && gameplaySize.height == 720);
    assert(!invalidCustomization && customizationSize.width == 1920 && customizationSize.height == 1080);
    assert(menuSize.width == 1600);
    assert(DeleteFileW(path));
}

static BOOL previewVisible;
static BOOL fakeSelector(void)
{
    assert(gameState->state == 2 && (gameState->substate == 5 || gameState->substate == 6));
    return previewVisible;
}

static void checkCustomization(Renderer *r, GameState *state)
{
    menuSize = (Resolution){1280, 720};
    customizationSize = (Resolution){1920, 1080};
    gameplaySize = low;
    *state = (GameState){.state = 2, .substate = 5};
    songCustomizationActive = fakeSelector;
    OnFrame(NULL);
    assert(lastScreen == MENU && r->height[0] == 720);
    unsigned before = switches;
    previewVisible = TRUE;
    OnFrame(NULL);
    OnFrame(NULL);
    assert(lastScreen == CUSTOMIZATION && r->height[0] == 1088 && switches == before + 1);
    previewVisible = FALSE;
    OnFrame(NULL);
    assert(lastScreen == MENU && r->height[0] == 720);
    previewVisible = TRUE;
    state->substate = 7;
    OnFrame(NULL);
    assert(lastScreen == GAMEPLAY && r->height[0] == 576);
    *state = (GameState){.state = 7, .substate = 36};
    OnFrame(NULL);
    assert(lastScreen == CUSTOMIZATION && r->height[0] == 1088);
    songCustomizationActive = NULL;
    *state = (GameState){.state = 2, .substate = 5};
    OnFrame(NULL);
    assert(lastScreen == MENU && r->height[0] == 720);
    menuSize = gameplaySize = low;
    assert(!allSizesEqual(low));
    menuSize = gameplaySize = native;
    customizationSize = low;
    assert(!allSizesEqual(native));
    customizationSize = native;
    assert(allSizesEqual(native));
}

static void checkMenus(void)
{
    Renderer r = {
        .preset = 1, .filter = FILTER_LINEAR,
        .screenWidth = 1920, .screenHeight = 1080,
        .baseWidth = 1920, .baseHeight = 1080,
        .targetWidth = 1920, .targetHeight = 1080,
        .width = {1920}, .height = {1088},
        .allocatedWidth = {1920}, .allocatedHeight = {1088}
    };
    GameState state = {.state = 2, .substate = 7};
    game = calloc(1, 0x14aba00);
    assert(game);
    *(Renderer **)(game + 0x1148660) = &r;
    gameState = &state;
    setViewport = fakeViewport;
    requestSceneLimit(game);
    assert(!game[0x14ab97c]); // Full-size allocation requested at startup.
    OnFrame(NULL);
    assert(!switches);
    *(void **)(game + 0x1148698) = &r;
    OnFrame(NULL);
    OnFrame(NULL);
    assert(switches == 1 && r.width[0] == 1024 && r.filter == FILTER_CONE2);
    state.substate = 5; // Song selection and its Customization screen.
    OnFrame(NULL);
    assert(switches == 2 && r.width[0] == 1920 && r.filter == FILTER_LINEAR);
    state.substate = 7;
    OnFrame(NULL);
    assert(switches == 3 && r.height[0] == 576 && r.filter == FILTER_CONE2);
    state = (GameState){.state = 7, .substate = 36};
    OnResize(NULL);
    OnFrame(NULL);
    assert(switches == 4 && r.width[0] == 1920 && r.filter == FILTER_LINEAR);
    state = (GameState){.state = 2, .substate = 7};
    OnFrame(NULL);
    assert(switches == 5 && r.height[0] == 576);
    r.allocatedWidth[0] = 1024;
    state.substate = 5;
    OnFrame(NULL);
    assert(switches == 5 && switchingBlocked);
    r.allocatedWidth[0] = 1920;
    OnResize(NULL);
    OnFrame(NULL);
    assert(switches == 6 && r.width[0] == 1920 && !switchingBlocked);
    state.substate = 7;
    OnFrame(NULL);
    r.filter = FILTER_SHARPEN4;
    OnResize(NULL);
    OnFrame(NULL);
    assert(switches == 7 && switchingBlocked && r.filter == FILTER_SHARPEN4);
    Renderer *readOnly = VirtualAlloc(NULL, sizeof(r), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(readOnly);
    *readOnly = r;
    readOnly->filter = FILTER_CONE2;
    DWORD previous;
    assert(VirtualProtect(readOnly, sizeof(r), PAGE_READONLY, &previous));
    *(Renderer **)(game + 0x1148660) = readOnly;
    state.substate = 5;
    OnFrame(NULL);
    assert(switches == 7 && lastRenderer != readOnly);
    VirtualFree(readOnly, 0, MEM_RELEASE);

    checkSettings();
    *(Renderer **)(game + 0x1148660) = &r;
    r.filter = FILTER_CONE2;
    OnResize(NULL);
    OnFrame(NULL);
    assert(switches == 8 && r.width[0] == 1600 && r.height[0] == 912);
    assert(r.targetWidth == 1920 && r.targetHeight == 1080 && r.filter == FILTER_CONE2);
    state.substate = 7;
    OnFrame(NULL);
    OnFrame(NULL);
    assert(switches == 9 && r.width[0] == 1280 && r.height[0] == 720);
    r.width[0] = 1024;
    r.height[0] = 576;
    OnFrame(NULL);
    assert(switches == 10 && r.width[0] == 1280 && r.height[0] == 720);
    menuSize = (Resolution){3840, 2160};
    state.substate = 5;
    OnFrame(NULL);
    assert(switches == 11 && !r.reduced && r.width[0] == 1920 && r.filter == FILTER_LINEAR);
    menuSize = low;
    gameplaySize = native;
    OnResize(NULL);
    OnFrame(NULL);
    assert(switches == 12 && r.reduced && r.width[0] == 1024);
    state.substate = 7;
    OnFrame(NULL);
    assert(switches == 13 && !r.reduced && r.width[0] == 1920 && r.filter == FILTER_LINEAR);
    checkCustomization(&r, &state);
    free(game);
    game = NULL;
    gameState = NULL;
    lastRenderer = NULL;
    setViewport = NULL;
}

static void checkTiming(void)
{
    csv = tmpfile();
    assert(csv);
    logPerformance = TRUE;
    frequency.QuadPart = 1000;
    OnFrame(NULL);
    for (int i = 0; i < 60; ++i) {
        ticks += i % 3 ? 17 : 16;
        OnFrame(NULL);
    }
    const int frames[] = {20, 21, 33, 34, 50, 51, 100, 101, 590};
    for (unsigned i = 0; i < ARRAYSIZE(frames); ++i) {
        ticks += frames[i];
        OnFrame(NULL);
    }
    ticks += 1500;
    OnFrame(NULL);
    assert(frameCount == 0);
    rewind(csv);
    char line[512];
    const char *expected[] = {
        "1.000,1.000,60,60.00,16.667,17.000,17.000,17.000,0,0,0,0,",
        "2.000,1.000,9,9.00,111.111,590.000,590.000,590.000,8,6,4,2,",
        "3.500,1.500,1,0.67,1500.000,1500.000,1500.000,1500.000,1,1,1,1,"
    };
    for (unsigned i = 0; i < ARRAYSIZE(expected); ++i) {
        assert(fgets(line, sizeof(line), csv));
        assert(!strncmp(line, expected[i], strlen(expected[i])));
        unsigned commas = 0;
        for (char *p = line; *p; ++p)
            commas += *p == ',';
        assert(commas == 23);
    }
    assert(!fgets(line, sizeof(line), csv));
    fclose(csv);
    csv = NULL;
    logPerformance = FALSE;
    showStats = TRUE;
    ticks += 16;
    OnFrame(NULL);
    assert(frameCount == 1 && intervals[0] == 1500);
}

int main(void)
{
    checkExports();
    SetEnvironmentVariableW(L"DXVK_CONFIG", L"dxvk.hud = 0");
    PreInit();
    Init();
    assert(!game && limitScene && sameSize(menuSize, native) && sameSize(gameplaySize, low));
    assert(sameSize(customizationSize, native) && !invalidCustomization);
    assert(sceneFilter == FILTER_CONE2);
    assert(!logPerformance && !showStats && !csv);
    OnFrame(NULL);
    assert(!lastFrame.QuadPart);
    WCHAR config[256];
    assert(GetEnvironmentVariableW(L"DXVK_CONFIG", config, ARRAYSIZE(config)));
    assert(!wcscmp(config, L"dxvk.hud = 0;d3d11.samplerAnisotropy = 0;d3d11.samplerLodBias = 0.25"));
    assert(!supportedBuild(NULL));
    IMAGE_DOS_HEADER bad = {.e_magic = IMAGE_DOS_SIGNATURE, .e_lfanew = -1};
    assert(!supportedBuild((BYTE *)&bad));
    assert(sensor("", "unavailable", 1) == -1);
    checkRenderer();
    checkMenus();
    checkTiming();
    puts("PASS: DLL, INI, renderer guards, independent resolutions, timing, CSV and HUD-only mode.");
    return 0;
}
