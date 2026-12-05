// ADBuddy - a friendly Android file manager & APK installer
//
// Entry point: window creation, input collection and the main loop.
#include "raylib.h"
#include "rlgl.h"
#include "ui.h"
#include "renderer.h"
#include "core.h"
#include "dragout.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef ADBUDDY_VERSION
#define ADBUDDY_VERSION "1.0.0"
#endif

// Grabs the current frame. The software renderer (headless test builds) returns
// the framebuffer bottom-up in BGRA order, so fix that up.
static void save_screenshot(const char *path) {
    Image img = LoadImageFromScreen();
    if (rlGetVersion() == RL_OPENGL_SOFTWARE) {
        ImageFlipVertical(&img);
        unsigned char *px = (unsigned char *)img.data;
        for (int i = 0; i < img.width * img.height; i++) { unsigned char t = px[i * 4]; px[i * 4] = px[i * 4 + 2]; px[i * 4 + 2] = t; }
    }
    ExportImage(img, path);
    UnloadImage(img);
}

static bool key_hit(int key) { return IsKeyPressed(key) || IsKeyPressedRepeat(key); }

static void collect_input(UiInput *in, double startTime, char **droppedStorage, int droppedCount) {
    memset(in, 0, sizeof(*in));
    in->windowW = (float)GetScreenWidth();
    in->windowH = (float)GetScreenHeight();
    Vector2 m = GetMousePosition();
    in->mouseX = m.x;
    in->mouseY = m.y;
    in->mouseDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    in->mousePressed = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    in->mouseReleased = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    in->rightPressed = IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
    Vector2 w = GetMouseWheelMoveV();
    in->wheelX = w.x;
    in->wheelY = w.y;
    if (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) {
        // shift + wheel scrolls horizontally on most platforms
        if (in->wheelX == 0) { in->wheelX = in->wheelY; in->wheelY = 0; }
    }
    in->dt = GetFrameTime();
    if (in->dt > 0.1f) in->dt = 0.1f;
    in->time = GetTime() - startTime;
    in->ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL) || IsKeyDown(KEY_LEFT_SUPER) || IsKeyDown(KEY_RIGHT_SUPER);
    in->shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    in->alt = IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT);

    in->kEnter = key_hit(KEY_ENTER) || key_hit(KEY_KP_ENTER);
    in->kEscape = IsKeyPressed(KEY_ESCAPE);
    in->kBackspace = key_hit(KEY_BACKSPACE);
    in->kDelete = key_hit(KEY_DELETE);
    in->kTab = IsKeyPressed(KEY_TAB);
    in->kUp = key_hit(KEY_UP);
    in->kDown = key_hit(KEY_DOWN);
    in->kLeft = key_hit(KEY_LEFT);
    in->kRight = key_hit(KEY_RIGHT);
    in->kHome = IsKeyPressed(KEY_HOME);
    in->kEnd = IsKeyPressed(KEY_END);
    in->kPageUp = key_hit(KEY_PAGE_UP);
    in->kPageDown = key_hit(KEY_PAGE_DOWN);
    in->kF2 = IsKeyPressed(KEY_F2);
    in->kF5 = IsKeyPressed(KEY_F5);
    in->kA = IsKeyPressed(KEY_A);
    in->kC = IsKeyPressed(KEY_C);
    in->kV = IsKeyPressed(KEY_V);
    in->kX = IsKeyPressed(KEY_X);
    in->kH = IsKeyPressed(KEY_H);
    in->kL = IsKeyPressed(KEY_L);
    in->kR = IsKeyPressed(KEY_R);
    in->k1 = IsKeyPressed(KEY_ONE);
    in->k2 = IsKeyPressed(KEY_TWO);
    in->kPlus = IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_KP_ADD);
    in->kMinus = IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_KP_SUBTRACT);
    in->k0 = IsKeyPressed(KEY_ZERO) || IsKeyPressed(KEY_KP_0);

    int cp;
    while ((cp = GetCharPressed()) != 0) {
        if (in->charCount < (int)ARRAY_COUNT(in->chars) && !in->ctrl) in->chars[in->charCount++] = cp;
    }
    in->dropped = droppedStorage;
    in->droppedCount = droppedCount;
}


// ---------------------------------------------------------------------------
// UI test scripting (--sim FILE). Each line: "<frame> <command> [args]"
//   move X Y | moveto ELEMENT [INDEX] | down | up | click | rclick | dblclick
//   wheel DY | key NAME [ctrl|shift] | text STRING | drop PATH | shot FILE | quit
// Lets the UI be exercised and screenshotted on headless machines.
// ---------------------------------------------------------------------------
typedef struct SimCmd { int frame; char cmd[16]; char arg[1024]; } SimCmd;
static SimCmd *g_sim;
static int     g_simCount, g_simPos;
static struct { bool on; float x, y; bool down, prevDown, rpress; float wheel; char *drop; bool shift, ctrl; char pendingText[1024]; int pendingPos; } g_simState;

static void sim_load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "sim: cannot open %s\n", path); exit(2); }
    char line[1200];
    int cap = 0, base = 0;
    while (fgets(line, sizeof(line), f)) {
        str_trim(line);
        if (!line[0] || line[0] == '#') continue;
        if (g_simCount == cap) { cap = cap ? cap * 2 : 64; g_sim = (SimCmd *)realloc(g_sim, sizeof(SimCmd) * (size_t)cap); }
        SimCmd *c = &g_sim[g_simCount];
        memset(c, 0, sizeof(*c));
        char *p = line;
        // "+N" = relative to previous command's frame
        if (*p == '+') { c->frame = base + atoi(p + 1); } else { c->frame = atoi(p); }
        base = c->frame;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        int i = 0;
        while (*p && *p != ' ' && i < 15) c->cmd[i++] = *p++;
        // "text" keeps leading spaces (only the single separator is dropped)
        if (!strcmp(c->cmd, "text")) { if (*p == ' ') p++; }
        else while (*p == ' ') p++;
        str_copy(c->arg, sizeof(c->arg), p);
        g_simCount++;
    }
    fclose(f);
    g_simState.on = true;
}

static int sim_key_code(const char *name) {
    static const struct { const char *n; int k; } keys[] = {
        { "enter", KEY_ENTER }, { "escape", KEY_ESCAPE }, { "backspace", KEY_BACKSPACE }, { "delete", KEY_DELETE },
        { "tab", KEY_TAB }, { "up", KEY_UP }, { "down", KEY_DOWN }, { "left", KEY_LEFT }, { "right", KEY_RIGHT },
        { "home", KEY_HOME }, { "end", KEY_END }, { "f2", KEY_F2 }, { "f5", KEY_F5 }, { "a", KEY_A }, { "h", KEY_H },
        { "l", KEY_L }, { "1", KEY_ONE }, { "2", KEY_TWO }, { "plus", KEY_EQUAL }, { "minus", KEY_MINUS }, { "0", KEY_ZERO },
    };
    for (size_t i = 0; i < ARRAY_COUNT(keys); i++) if (!strcmp(keys[i].n, name)) return keys[i].k;
    return 0;
}

// Applies script commands for this frame on top of the real input.
static bool sim_apply(UiInput *in, int frame, char ***dropStore, int *dropCount) {
    if (!g_simState.on) return true;
    in->mouseX = g_simState.x;
    in->mouseY = g_simState.y;
    bool keepRunning = true;
    bool down = g_simState.down;
    while (g_simPos < g_simCount && g_sim[g_simPos].frame <= frame) {
        SimCmd *c = &g_sim[g_simPos++];
        if (!strcmp(c->cmd, "move")) { sscanf(c->arg, "%f %f", &g_simState.x, &g_simState.y); }
        else if (!strcmp(c->cmd, "moveto")) {
            char name[128] = { 0 }; unsigned idx = 0; float x, y;
            sscanf(c->arg, "%127s %u", name, &idx);
            if (ui_debug_find(name, idx, &x, &y)) { g_simState.x = x; g_simState.y = y; }
            else fprintf(stderr, "sim: element %s %u not found\n", name, idx);
        }
        else if (!strcmp(c->cmd, "down")) down = true;
        else if (!strcmp(c->cmd, "up")) down = false;
        else if (!strcmp(c->cmd, "click")) { in->mousePressed = true; in->mouseDown = true; down = false; in->mouseReleased = false; g_simState.prevDown = true; g_simState.down = false; }
        else if (!strcmp(c->cmd, "rclick")) in->rightPressed = true;
        else if (!strcmp(c->cmd, "wheel")) in->wheelY = (float)atof(c->arg);
        else if (!strcmp(c->cmd, "text")) {
            // queued: typed over the following frames (UiInput holds a limited number of chars per frame)
            size_t used = strlen(g_simState.pendingText);
            str_copy(g_simState.pendingText + used, sizeof(g_simState.pendingText) - used, c->arg);
        }
        else if (!strcmp(c->cmd, "key")) {
            char name[32] = { 0 }, mod[16] = { 0 };
            sscanf(c->arg, "%31s %15s", name, mod);
            if (!strcmp(mod, "ctrl")) in->ctrl = true;
            if (!strcmp(mod, "shift")) in->shift = true;
            switch (sim_key_code(name)) {
            case KEY_ENTER: in->kEnter = true; break;      case KEY_ESCAPE: in->kEscape = true; break;
            case KEY_BACKSPACE: in->kBackspace = true; break; case KEY_DELETE: in->kDelete = true; break;
            case KEY_TAB: in->kTab = true; break;          case KEY_UP: in->kUp = true; break;
            case KEY_DOWN: in->kDown = true; break;        case KEY_LEFT: in->kLeft = true; break;
            case KEY_RIGHT: in->kRight = true; break;      case KEY_HOME: in->kHome = true; break;
            case KEY_END: in->kEnd = true; break;          case KEY_F2: in->kF2 = true; break;
            case KEY_F5: in->kF5 = true; break;            case KEY_A: in->kA = true; break;
            case KEY_H: in->kH = true; break;              case KEY_L: in->kL = true; break;
            case KEY_ONE: in->k1 = true; break;            case KEY_TWO: in->k2 = true; break;
            case KEY_EQUAL: in->kPlus = true; break;       case KEY_MINUS: in->kMinus = true; break;
            case KEY_ZERO: in->k0 = true; break;
            default: fprintf(stderr, "sim: unknown key %s\n", name);
            }
        }
        else if (!strcmp(c->cmd, "drop")) {
            *dropStore = (char **)realloc(*dropStore, sizeof(char *) * (size_t)(*dropCount + 1));
            (*dropStore)[*dropCount] = (char *)malloc(strlen(c->arg) + 1);
            strcpy((*dropStore)[*dropCount], c->arg);
            (*dropCount)++;
        }
        else if (!strcmp(c->cmd, "shot")) {
            // taken after this frame is drawn
            g_simState.drop = (char *)malloc(strlen(c->arg) + 1);
            strcpy(g_simState.drop, c->arg);
        }
        else if (!strcmp(c->cmd, "mods")) { g_simState.shift = strstr(c->arg, "shift") != NULL; g_simState.ctrl = strstr(c->arg, "ctrl") != NULL; }
        else if (!strcmp(c->cmd, "quit")) keepRunning = false;
    }
    {
        const char *p = g_simState.pendingText + g_simState.pendingPos;
        while (*p && in->charCount < (int)ARRAY_COUNT(in->chars)) {
            int n = 0; int cp = GetCodepointNext(p, &n); p += n; in->chars[in->charCount++] = cp;
        }
        g_simState.pendingPos = (int)(p - g_simState.pendingText);
        if (!*p) { g_simState.pendingText[0] = 0; g_simState.pendingPos = 0; }
    }
    in->mouseX = g_simState.x;
    in->mouseY = g_simState.y;
    if (g_simState.shift) in->shift = true;
    if (g_simState.ctrl) in->ctrl = true;
    if (!in->mousePressed) {
        in->mouseDown = down;
        in->mousePressed = down && !g_simState.prevDown;
        in->mouseReleased = !down && g_simState.prevDown;
        g_simState.prevDown = down;
        g_simState.down = down;
    }
    in->dropped = *dropStore;
    in->droppedCount = *dropCount;
    return keepRunning;
}

// ADBUDDY_SCALE overrides the monitor scale (and disables following DPI changes).
static float env_scale(void) {
    const char *env = getenv("ADBUDDY_SCALE");
    if (env && env[0]) {
        float s = (float)atof(env);
        if (s >= 0.5f && s <= 4.0f) return s;
    }
    return 0.0f;
}

// Monitor content scale: 1.0 at 96 DPI / 100 %, 1.5 at 150 %, ...
static float monitor_scale(void) {
    Vector2 dpi = GetWindowScaleDPI();
    float s = dpi.x > 0 ? dpi.x : 1.0f;
    if (s < 1.0f) s = 1.0f;
    if (s > 3.0f) s = 3.0f;
    return roundf(s * 4.0f) / 4.0f;   // snap to 25 % steps
}

int main(int argc, char **argv) {
    const char *screenshotPath = NULL;   // --screenshot FILE: render a few frames, save, exit
    int screenshotFrames = 90;
    int winW = 1280, winH = 800;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) screenshotPath = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) screenshotFrames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sim") && i + 1 < argc) sim_load(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &winW, &winH);
        else if (!strcmp(argv[i], "--adb") && i + 1 < argc) core_set_adb_path(argv[++i]);
        else if (!strcmp(argv[i], "--version")) { printf("ADBuddy %s\n", ADBUDDY_VERSION); return 0; }
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("Usage: adbuddy [--adb PATH_TO_ADB]\n\n"
                   "Environment:\n  ADBUDDY_SCALE            UI scale factor (e.g. 1.25)\n  ADB                      path to the adb executable\n  ANDROID_ADB_SERVER_PORT  adb server port (default 5037)\n");
            return 0;
        }
    }
    const char *envAdb = getenv("ADB");
    if (envAdb && envAdb[0]) core_set_adb_path(envAdb);
    const char *envPort = getenv("ANDROID_ADB_SERVER_PORT");   // same variable the adb tool uses
    if (envPort && atoi(envPort) > 0 && atoi(envPort) < 65536) adb_set_server("127.0.0.1", atoi(envPort));

    SetTraceLogLevel(LOG_WARNING);
    // No FLAG_WINDOW_HIGHDPI: with it raylib renders at logical size and stretches the
    // result by the DPI factor on the GPU, which blurs text. Instead we draw 1:1 in
    // physical pixels and scale the UI (fonts are rasterized at the final pixel size).
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    InitWindow(winW, winH, "ADBuddy");
    if (!IsWindowReady()) {
        fprintf(stderr, "ADBuddy: could not create a window\n");
        return 1;
    }
    float forcedScale = env_scale();
    float scale = forcedScale > 0 ? forcedScale : monitor_scale();
    if (scale > 1.0f && !screenshotPath && !g_simState.on) {
        // the window was created in physical pixels: grow it to match the UI scale
        int mon = GetCurrentMonitor();
        int mw = GetMonitorWidth(mon), mh = GetMonitorHeight(mon);
        int w = (int)lroundf((float)winW * scale), h = (int)lroundf((float)winH * scale);
        if (mw > 0 && w > mw * 9 / 10) w = mw * 9 / 10;
        if (mh > 0 && h > mh * 9 / 10) h = mh * 9 / 10;
        SetWindowSize(w, h);
        if (mw > 0 && mh > 0) {
            Vector2 mp = GetMonitorPosition(mon);
            SetWindowPosition((int)mp.x + (mw - w) / 2, (int)mp.y + (mh - h) / 2);
        }
    }
    SetWindowMinSize((int)lroundf(820 * fminf(scale, 1.5f)), (int)lroundf(520 * fminf(scale, 1.5f)));
    renderer_set_window_icon();
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);

    dragout_init(GetWindowHandle());
    core_init();
    ui_init(scale);

    double startTime = GetTime();
    int frame = 0;
    int lastCursor = -1;
    bool wasBusy = true;

    while (!WindowShouldClose()) {
        // follow the monitor's scale (window dragged to another monitor, DPI setting changed)
        if (forcedScale <= 0 && !screenshotPath && !g_simState.on && frame % 30 == 0) {
            float s = monitor_scale();
            if (fabsf(s - ui_dpi_scale()) > 0.01f) ui_set_dpi_scale(s);
        }
        // dropped files (copy paths: raylib frees them on unload)
        char **dropped = NULL;
        int droppedCount = 0;
        if (IsFileDropped()) {
            FilePathList list = LoadDroppedFiles();
            droppedCount = (int)list.count;
            dropped = (char **)calloc((size_t)(droppedCount > 0 ? droppedCount : 1), sizeof(char *));
            for (int i = 0; i < droppedCount; i++) {
                size_t n = strlen(list.paths[i]);
                dropped[i] = (char *)malloc(n + 1);
                memcpy(dropped[i], list.paths[i], n + 1);
            }
            UnloadDroppedFiles(list);
        }

        UiInput in;
        collect_input(&in, startTime, dropped, droppedCount);
        if (!sim_apply(&in, frame, &dropped, &droppedCount)) break;
        if (g_simState.on) { in.dt = 1.0f / 60.0f; in.time = frame / 60.0; }
        Clay_RenderCommandArray cmds = ui_frame(&in);

        int cursor = ui_cursor();
        if (cursor != lastCursor) { SetMouseCursor(cursor); lastCursor = cursor; }

        BeginDrawing();
        ClearBackground((Color){ 16, 18, 23, 255 });
        renderer_draw(cmds);
        EndDrawing();

        for (int i = 0; i < droppedCount; i++) free(dropped[i]);
        free(dropped);

        // Lower the frame rate while idle and unfocused to save power.
        bool busy = ui_is_busy() || IsWindowFocused();
        if (busy != wasBusy) { SetTargetFPS(busy ? 60 : 15); wasBusy = busy; }

        ui_after_frame();

        if (g_simState.drop) {   // pending "shot" command
            save_screenshot(g_simState.drop);
            free(g_simState.drop);
            g_simState.drop = NULL;
        }
        if (g_simState.on) plat_sleep_ms(4);   // let worker threads make progress in deterministic runs

        frame++;
        if (screenshotPath && frame == screenshotFrames) {
            save_screenshot(screenshotPath);
            break;
        }
    }

    ui_shutdown();
    core_shutdown();
    CloseWindow();
    return 0;
}
