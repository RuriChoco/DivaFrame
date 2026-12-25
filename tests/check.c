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

static void checkRenderer(void)
{
    static LONG renderer[0x1900 / sizeof(LONG)];
    LONG *filter = &renderer[0x18e0/4];
    renderer[0x1c/4] = 1;
    renderer[0x1180/4] = 1920;
    renderer[0x1184/4] = 1080;
    *filter = FILTER_SHARPEN4;
    smoothScene((BYTE *)renderer, 1024, 576, PAGE_READONLY);
    smoothScene((BYTE *)renderer, 1920, 1080, PAGE_READWRITE);
    assert(*filter == FILTER_SHARPEN4);
    smoothScene((BYTE *)renderer, 1024, 576, PAGE_READWRITE);
    assert(*filter == FILTER_CONE2);
    *filter = FILTER_LINEAR;
    smoothScene((BYTE *)renderer, 1024, 576, PAGE_READWRITE);
    assert(*filter == FILTER_LINEAR);
}

static unsigned switches;
static void fakeViewport(BYTE *r, BYTE allocate, int preset)
{
    assert(!allocate && preset == 1);
    BOOL reduced = *(int *)(r + 0x1c);
    *(int *)(r + 0xfd0) = reduced ? 1024 : 1920;
    *(int *)(r + 0xfe4) = reduced ? 576 : 1088;
    ++switches;
}

static void checkMenus(void)
{
    static int r[0x1900/4];
    int state = 2;
    game = calloc(1, 0x14aba00);
    assert(game);
    *(void **)(game + 0x1148660) = r;
    gameState = &state;
    setViewport = fakeViewport;
    requestSceneLimit(game);
    assert(!game[0x14ab97c]); // Full-size allocation requested at startup.
    r[0x20/4] = 1;
    r[0x1180/4] = r[0xfc0/4] = r[0xfc8/4] = 1920;
    r[0x1184/4] = r[0xfc4/4] = r[0xfcc/4] = 1080;
    r[0xfd0/4] = r[0xff8/4] = 1920;
    r[0xfe4/4] = r[0x100c/4] = 1088;
    r[0x18e0/4] = FILTER_LINEAR;
    assert(!canSwitch((BYTE *)r, PAGE_READONLY));
    OnFrame(NULL);
    assert(!switches);
    *(void **)(game + 0x1148698) = r;
    OnFrame(NULL);
    OnFrame(NULL);
    assert(switches == 1 && r[0xfd0/4] == 1024 && r[0x18e0/4] == FILTER_CONE2);
    state = 7;
    OnFrame(NULL);
    OnResize(NULL);
    OnFrame(NULL);
    assert(switches == 2 && r[0xfd0/4] == 1920 && r[0x18e0/4] == FILTER_LINEAR);
    state = 2;
    OnFrame(NULL);
    assert(switches == 3 && r[0xfe4/4] == 576 && r[0x18e0/4] == FILTER_CONE2);
    r[0xff8/4] = 1024;
    state = 7;
    OnFrame(NULL);
    assert(switches == 3 && !gameState);
    gameState = &state;
    r[0x18e0/4] = FILTER_CONE4;
    switchScene((BYTE *)r, TRUE);
    assert(!gameState && switches == 3 && r[0x18e0/4] == FILTER_CONE4);
    free(game);
    game = lastRenderer = NULL;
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
    SetEnvironmentVariableW(L"DXVK_CONFIG", L"dxvk.hud = 0");
    PreInit();
    Init();
    assert(!game && limitScene && sceneFilter == FILTER_CONE2);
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
    puts("PASS: startup, settings, renderer guards, menu transitions, timing, slow frames, CSV and HUD-only mode.");
    return 0;
}
