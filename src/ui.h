// ADBuddy - user interface (Clay layout + interaction logic)
#ifndef ADBUDDY_UI_H
#define ADBUDDY_UI_H

#include <stdbool.h>
#include <stdint.h>
#include "clay.h"

typedef struct UiInput {
    float  windowW, windowH;
    float  mouseX, mouseY;
    bool   mouseDown, mousePressed, mouseReleased;
    bool   rightPressed;
    bool   backPressed, forwardPressed;   // mouse side buttons
    float  wheelX, wheelY;
    float  dt;
    double time;
    bool   ctrl, shift, alt;

    // keys pressed this frame (with key repeat for navigation keys)
    bool kEnter, kEscape, kBackspace, kDelete, kTab;
    bool kUp, kDown, kLeft, kRight, kHome, kEnd, kPageUp, kPageDown;
    bool kF2, kF5;
    bool kA, kC, kV, kX, kH, kL, kR, kM, k1, k2, k3, k4, kPlus, kMinus, k0, kSpace;

    int    chars[32];        // unicode codepoints typed this frame
    int    charCount;

    char **dropped;          // files dropped onto the window this frame
    int    droppedCount;
} UiInput;

void ui_init(float scale);
void ui_shutdown(void);
// Monitor content scale changed (window moved to another monitor / DPI setting changed).
void ui_set_dpi_scale(float dpi);
float ui_dpi_scale(void);
// Builds the layout for this frame. The returned commands stay valid until the next call.
Clay_RenderCommandArray ui_frame(const UiInput *in);
// Runs work that must happen outside of layout/rendering (e.g. modal OS drag & drop).
void ui_after_frame(void);
// Desired mouse cursor (raylib MouseCursor value).
int  ui_cursor(void);
// True while something is animating / running (lets the main loop decide the frame rate).
bool ui_is_busy(void);
// The UI wants a different theme (user choice or OS change). Returns the target
// and the screen point the transition should start from; the caller applies it.
bool ui_take_theme_request(int *themeMode, float *originX, float *originY);
// Makes this process the separate phone-screen window for `serial` (--mirror).
void ui_set_mirror_window(const char *serial);
// True when the UI wants the program to end (separate phone window: "attach"),
// with the process exit code to use.
bool ui_should_quit(int *exitCode);
// Opens the setup helper (language, theme, adb) at the given step. main() opens it
// at start-up until it was finished with Done once.
typedef enum UiSetupStep { UI_SETUP_LANGUAGE = 0, UI_SETUP_THEME, UI_SETUP_ADB, UI_SETUP_STEPS } UiSetupStep;
void ui_open_setup(int step);
// Test helper: centre of the element with the given Clay id (name + index).
bool ui_debug_find(const char *name, uint32_t index, float *x, float *y);

#endif
