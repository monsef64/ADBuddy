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
#include "theme.h"
#include "settings.h"
#include "h264dec.h"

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
    in->mouseX = i18n_rtl() ? in->windowW - m.x : m.x;   // the UI lays out left to right; see renderer_set_mirror
    in->mouseY = m.y;
    in->mouseDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    in->mousePressed = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    in->mouseReleased = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    in->rightPressed = IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
    // GLFW buttons 4 / 5 (raylib SIDE / EXTRA) are the usual thumb buttons: back and forward
    in->backPressed = IsMouseButtonPressed(MOUSE_BUTTON_SIDE) || IsMouseButtonPressed(MOUSE_BUTTON_BACK);
    in->forwardPressed = IsMouseButtonPressed(MOUSE_BUTTON_EXTRA) || IsMouseButtonPressed(MOUSE_BUTTON_FORWARD);
    Vector2 w = GetMouseWheelMoveV();
    in->wheelX = w.x;
    in->wheelY = w.y;
    if (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) {
        // shift + wheel scrolls horizontally on most platforms
        if (in->wheelX == 0) { in->wheelX = in->wheelY; in->wheelY = 0; }
    }
    if (i18n_rtl()) in->wheelX = -in->wheelX;   // horizontal scrolling follows the mirrored layout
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
    in->k3 = IsKeyPressed(KEY_THREE);
    in->k4 = IsKeyPressed(KEY_FOUR);
    in->kM = IsKeyPressed(KEY_M);
    in->kSpace = IsKeyPressed(KEY_SPACE);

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
        { "3", KEY_THREE }, { "4", KEY_FOUR }, { "r", KEY_R }, { "m", KEY_M }, { "space", KEY_SPACE }, { "pageup", KEY_PAGE_UP }, { "pagedown", KEY_PAGE_DOWN },
        { "c", KEY_C }, { "v", KEY_V }, { "x", KEY_X },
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
        else if (!strcmp(c->cmd, "xback")) in->backPressed = true;          // mouse thumb buttons
        else if (!strcmp(c->cmd, "xforward")) in->forwardPressed = true;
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
            if (!strcmp(mod, "alt")) in->alt = true;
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
            case KEY_THREE: in->k3 = true; break;          case KEY_R: in->kR = true; break;
            case KEY_FOUR: in->k4 = true; break;
            case KEY_M: in->kM = true; break;              case KEY_SPACE: in->kSpace = true; break;
            case KEY_PAGE_UP: in->kPageUp = true; break;   case KEY_PAGE_DOWN: in->kPageDown = true; break;
            case KEY_C: in->kC = true; break;              case KEY_V: in->kV = true; break;
            case KEY_X: in->kX = true; break;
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

// ---------------------------------------------------------------------------
// Theme switch transition
//
// When the theme changes, the last frame (old colours) is kept in a texture.
// "Reveal": the new theme grows as a circle from the theme button over the old
// frame. "Fade": the old frame fades out over the new one.
// ---------------------------------------------------------------------------
static struct {
    bool            active;
    int             style;
    float           t, dur;
    float           ox, oy, maxR;
    int             w, h;
    RenderTexture2D oldRT, newRT;
} g_fx;

static Color to_rl(Clay_Color c) { return (Color){ (unsigned char)c.r, (unsigned char)c.g, (unsigned char)c.b, (unsigned char)c.a }; }

static void fx_end(void) {
    if (g_fx.oldRT.id) UnloadRenderTexture(g_fx.oldRT);
    if (g_fx.newRT.id) UnloadRenderTexture(g_fx.newRT);
    memset(&g_fx, 0, sizeof(g_fx));
}

static float ease_in_out_cubic(float x) {
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    return x < 0.5f ? 4 * x * x * x : 1 - powf(-2 * x + 2, 3) / 2;
}

static void draw_rt(RenderTexture2D rt, Color tint) {
    Rectangle src = { 0, 0, (float)rt.texture.width, -(float)rt.texture.height };   // render textures are bottom-up
    DrawTexturePro(rt.texture, src, (Rectangle){ 0, 0, (float)rt.texture.width, (float)rt.texture.height }, (Vector2){ 0, 0 }, 0, tint);
}

// Draws the part of `rt` inside the circle (cx, cy, r) as a textured triangle fan.
static void draw_rt_circle(RenderTexture2D rt, float cx, float cy, float r) {
    if (r <= 0.5f) return;
    float W = (float)rt.texture.width, H = (float)rt.texture.height;
    int segs = (int)(r / 3.0f);
    if (segs < 48) segs = 48;
    if (segs > 720) segs = 720;
    float step = 2.0f * PI / (float)segs;
    rlSetTexture(rt.texture.id);
    for (int i = 0; i < segs; i++) {
        if (i % 64 == 0) rlCheckRenderBatchLimit(3 * 64);
        rlBegin(RL_TRIANGLES);
        rlColor4ub(255, 255, 255, 255);
        float a0 = step * (float)i, a1 = step * (float)(i + 1);
        float x0 = cx + cosf(a0) * r, y0 = cy + sinf(a0) * r, x1 = cx + cosf(a1) * r, y1 = cy + sinf(a1) * r;
        rlTexCoord2f(cx / W, 1.0f - cy / H); rlVertex2f(cx, cy);
        rlTexCoord2f(x1 / W, 1.0f - y1 / H); rlVertex2f(x1, y1);
        rlTexCoord2f(x0 / W, 1.0f - y0 / H); rlVertex2f(x0, y0);
        rlEnd();
    }
    rlSetTexture(0);
}

static void fx_start(ThemeMode mode, float ox, float oy, Clay_RenderCommandArray lastFrame) {
    fx_end();
    int style = settings_animations() ? g_settings.themeFx : THEME_FX_NONE;   // all animations can be turned off
    int w = GetScreenWidth(), h = GetScreenHeight();
    if (style != THEME_FX_NONE && w > 0 && h > 0) {
        g_fx.oldRT = LoadRenderTexture(w, h);
        if (IsRenderTextureValid(g_fx.oldRT)) {
            BeginTextureMode(g_fx.oldRT);
            ClearBackground(to_rl(g_theme.bg));
            renderer_draw(lastFrame);
            EndTextureMode();
            if (style == THEME_FX_REVEAL) {
                g_fx.newRT = LoadRenderTexture(w, h);
                if (!IsRenderTextureValid(g_fx.newRT)) { g_fx.newRT.id = 0; style = THEME_FX_FADE; }   // fall back to a crossfade
            }
            g_fx.active = true;
            g_fx.style = style;
            g_fx.dur = style == THEME_FX_REVEAL ? 0.70f : 0.35f;
            g_fx.w = w;
            g_fx.h = h;
            g_fx.ox = ox;
            g_fx.oy = oy;
            float dx = fmaxf(ox, (float)w - ox), dy = fmaxf(oy, (float)h - oy);
            g_fx.maxR = sqrtf(dx * dx + dy * dy) + 2.0f;
        } else {
            g_fx.oldRT.id = 0;
        }
    }
    theme_apply(mode);
    plat_window_set_dark(GetWindowHandle(), g_theme.dark);
}

static void draw_frame(Clay_RenderCommandArray cmds) {
    if (g_fx.active && (GetScreenWidth() != g_fx.w || GetScreenHeight() != g_fx.h)) fx_end();   // resized mid-way
    if (!g_fx.active) {
        BeginDrawing();
        ClearBackground(to_rl(g_theme.bg));
        renderer_draw(cmds);
        EndDrawing();
        return;
    }
    float k = ease_in_out_cubic(g_fx.t / g_fx.dur);
    if (g_fx.style == THEME_FX_REVEAL) {
        BeginTextureMode(g_fx.newRT);
        ClearBackground(to_rl(g_theme.bg));
        renderer_draw(cmds);
        EndTextureMode();
        BeginDrawing();
        ClearBackground(to_rl(g_theme.bg));
        draw_rt(g_fx.oldRT, WHITE);
        float r = k * g_fx.maxR;
        draw_rt_circle(g_fx.newRT, g_fx.ox, g_fx.oy, r);
        // soft accent ring on the expanding edge
        Color ring = to_rl(g_theme.accent);
        ring.a = (unsigned char)(150.0f * (1.0f - k));
        float th = 2.0f * ui_dpi_scale();
        if (r > th) DrawRing((Vector2){ g_fx.ox, g_fx.oy }, r - th, r, 0, 360, 180, ring);
        EndDrawing();
    } else {
        BeginDrawing();
        ClearBackground(to_rl(g_theme.bg));
        renderer_draw(cmds);
        draw_rt(g_fx.oldRT, (Color){ 255, 255, 255, (unsigned char)(255.0f * (1.0f - k)) });
        EndDrawing();
    }
}

// Frame rate while active: the refresh rate of the window's monitor (60..240).
static int active_fps(void) {
    static int cached = 0;
    static double checkedAt = -10;
    if (GetTime() - checkedAt > 2.0) {     // the window may move to another monitor
        checkedAt = GetTime();
        int hz = GetMonitorRefreshRate(GetCurrentMonitor());
        cached = hz >= 60 && hz <= 240 ? hz : 60;
    }
    return cached;
}

int main(int argc, char **argv) {
    const char *screenshotPath = NULL;   // --screenshot FILE: render a few frames, save, exit
    int screenshotFrames = 90;
    int winW = 1280, winH = 800;
    bool adbGiven = false;
    const char *mirrorSerial = NULL;     // --mirror SERIAL: the separate phone-screen window
    const char *themeArg = getenv("ADBUDDY_THEME");   // same values as --theme (session override)
    const char *langArg = getenv("ADBUDDY_LANG");     // same values as --lang (session override)
    settings_load();
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) screenshotPath = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) screenshotFrames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sim") && i + 1 < argc) sim_load(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &winW, &winH);
        else if (!strcmp(argv[i], "--adb") && i + 1 < argc) { core_set_adb_path(argv[++i]); adbGiven = true; }
        else if (!strcmp(argv[i], "--theme") && i + 1 < argc) themeArg = argv[++i];
        else if (!strcmp(argv[i], "--mirror") && i + 1 < argc) mirrorSerial = argv[++i];
        else if (!strcmp(argv[i], "--lang") && i + 1 < argc) langArg = argv[++i];
        else if (!strcmp(argv[i], "--version")) { printf("ADBuddy %s\n", ADBUDDY_VERSION); return 0; }
        else if (!strcmp(argv[i], "--decoder")) {   // which H.264 decoder screen mirroring would use
            char why[600];
            if (h264dec_available(why, sizeof(why))) { printf("H.264 decoder: %s\n", h264dec_backend()); return 0; }
            printf("No H.264 decoder: %s\n", why);
            return 1;
        }
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("Usage: adbuddy [--adb PATH_TO_ADB] [--theme THEME] [--lang CODE] [--mirror SERIAL]\n\n"
                   "  --theme THEME            " THEME_KEYS " (this session only)\n"
                   "  --lang CODE              interface language for this session: fr, ar, pt-BR, zh-TW, ...\n"
                   "  --mirror SERIAL          only show (and control) the screen of that phone\n"
                   "  --decoder                print the H.264 decoder screen mirroring uses, and exit\n\n"
                   "Environment:\n  ADBUDDY_SCALE            UI scale factor (e.g. 1.25)\n  ADBUDDY_THEME            same as --theme\n"
                   "  ADBUDDY_LANG             same as --lang\n"
                   "  ADBUDDY_CONFIG           settings file (default: %s)\n"
                   "  ADBUDDY_SETUP            1 shows the first-start setup helper, 0 never shows it\n"
                   "  ADB                      path to the adb executable\n  ANDROID_ADB_SERVER_PORT  adb server port (default 5037)\n"
                   "  ADBUDDY_LIBAVCODEC       libavcodec library to decode the phone screen with\n",
                   settings_path());
            return 0;
        }
    }
    if (mirrorSerial) {
        settings_set_read_only(true);   // the main window owns the settings file
        if (winW == 1280 && winH == 800) { winW = 440; winH = 860; }
    }
    const char *envAdb = getenv("ADB");
    if (envAdb && envAdb[0]) { core_set_adb_path(envAdb); adbGiven = true; }
    if (!adbGiven && g_settings.adbPath[0]) core_set_adb_path(g_settings.adbPath);
    if (themeArg && themeArg[0]) {
        int t = theme_mode_from_key(themeArg);
        if (t >= 0) settings_override_theme(t);
        else fprintf(stderr, "Unknown theme '%s' (use " THEME_KEYS ")\n", themeArg);
    }
    {   // interface language: --lang / ADBUDDY_LANG, then the saved choice, then the system's
        int lang = -1;
        if (langArg && langArg[0]) {
            lang = i18n_match(langArg);
            if (lang < 0 && !strcmp(langArg, "en")) lang = 0;
            if (lang < 0) fprintf(stderr, "Unknown language '%s'\n", langArg);
        }
        if (lang < 0 && g_settings.language[0]) lang = i18n_match(g_settings.language);
        if (lang < 0) lang = i18n_system();
        if (!i18n_set(lang)) i18n_set(0);
    }
    theme_watch_start();   // detects the system theme now, then follows changes
    theme_apply((ThemeMode)g_settings.theme);
    const char *envPort = getenv("ANDROID_ADB_SERVER_PORT");   // same variable the adb tool uses
    if (envPort && atoi(envPort) > 0 && atoi(envPort) < 65536) adb_set_server("127.0.0.1", atoi(envPort));

    SetTraceLogLevel(LOG_WARNING);
    // No FLAG_WINDOW_HIGHDPI: with it raylib renders at logical size and stretches the
    // result by the DPI factor on the GPU, which blurs text. Instead we draw 1:1 in
    // physical pixels and scale the UI (fonts are rasterized at the final pixel size).
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    InitWindow(winW, winH, mirrorSerial ? _("Phone screen - ADBuddy") : "ADBuddy");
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
    if (mirrorSerial) SetWindowMinSize((int)lroundf(300 * fminf(scale, 1.5f)), (int)lroundf(420 * fminf(scale, 1.5f)));
    else SetWindowMinSize((int)lroundf(820 * fminf(scale, 1.5f)), (int)lroundf(520 * fminf(scale, 1.5f)));
    renderer_set_window_icon();
    plat_window_set_dark(GetWindowHandle(), g_theme.dark);
    SetExitKey(KEY_NULL);
    SetTargetFPS(active_fps());

    dragout_init(GetWindowHandle());
    core_init();
    ui_init(scale);
    if (mirrorSerial) ui_set_mirror_window(mirrorSerial);
    else {   // the setup helper, until it was finished with Done once
        const char *setup = getenv("ADBUDDY_SETUP");   // 1: show it anyway, 0: never (tests, screenshots)
        bool show = setup && setup[0] ? strcmp(setup, "0") != 0 : !g_settings.setupDone;
        if (show) ui_open_setup(UI_SETUP_LANGUAGE);
    }
    int exitCode = 0;

    double startTime = GetTime();
    int frame = 0;
    int lastCursor = -1;
    int wasFps = 60;
    double lastInputTime = 0;
    float lastMouseX = -1, lastMouseY = -1;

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

        renderer_set_mirror(i18n_rtl() ? (float)GetScreenWidth() : 0);
        draw_frame(cmds);
        i18n_collect(GetTime());   // free a language switched away from (after it was drawn)
        if (g_fx.active) {
            g_fx.t += in.dt;
            if (g_fx.t >= g_fx.dur) fx_end();
        }

        for (int i = 0; i < droppedCount; i++) free(dropped[i]);
        free(dropped);

        // Full frame rate (the monitor's, so 120/144 Hz screens don't judder against a
        // 60 FPS cap) while focused, animating or receiving input - also when the wheel
        // scrolls an unfocused window. Idle and unfocused: 15 FPS to save power.
        bool input = in.wheelX != 0 || in.wheelY != 0 || in.mouseDown || in.mousePressed || in.charCount > 0 ||
                     in.mouseX != lastMouseX || in.mouseY != lastMouseY;
        lastMouseX = in.mouseX;
        lastMouseY = in.mouseY;
        if (input) lastInputTime = GetTime();
        bool busy = ui_is_busy() || IsWindowFocused() || g_fx.active || GetTime() - lastInputTime < 1.0;
        int fps = busy ? active_fps() : 15;
        if (fps != wasFps) { SetTargetFPS(fps); wasFps = fps; }

        ui_after_frame();
        if (ui_should_quit(&exitCode)) break;

        if (g_simState.drop) {   // pending "shot" command
            save_screenshot(g_simState.drop);
            free(g_simState.drop);
            g_simState.drop = NULL;
        }
        if (g_simState.on) plat_sleep_ms(4);   // let worker threads make progress in deterministic runs

        // theme change requested by the UI (button, settings, or the OS theme changed)
        int want;
        float ox, oy;
        if (ui_take_theme_request(&want, &ox, &oy)) {
            if (i18n_rtl()) ox = (float)GetScreenWidth() - ox;   // UI coordinates are mirrored
            fx_start((ThemeMode)want, ox, oy, cmds);
        }

        frame++;
        if (screenshotPath && frame == screenshotFrames) {
            save_screenshot(screenshotPath);
            break;
        }
    }

    fx_end();
    ui_shutdown();
    core_shutdown();
    CloseWindow();
    return exitCode;
}
