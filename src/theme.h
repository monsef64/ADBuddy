// ADBuddy - colour themes and system theme detection
#ifndef ADBUDDY_THEME_H
#define ADBUDDY_THEME_H

#include <stdbool.h>
#include "clay.h"

typedef struct Theme {
    bool dark;
    // surfaces
    Clay_Color bg, header, panel, panel2, panel3, border, borderActive, hover, sel, selHover;
    Clay_Color rowStripe, scrim, ghost, tipBg, tipText, scrollThumb, scrollThumbHot;
    Clay_Color btnSecondaryHover, dropHover;
    // text
    Clay_Color text, textDim, textMute, iconDisabled;
    Clay_Color icon;           // idle toolbar / control icons (hover uses text)
    // accents & states
    Clay_Color accent, accentHi, accentDk, accentTxt, accentSoft, accentStrong;
    Clay_Color danger, dangerHi, dangerSoft, dangerText, onDanger;
    Clay_Color warn, blue, blueSoft, folder;
    // file type colours
    Clay_Color fileImage, fileVideo, fileAudio, fileApk, fileArchive, fileText, fileDoc, fileOther;
} Theme;

extern Theme g_theme;

// Stored in settings.ini by name (theme_mode_key); append new themes at the end.
typedef enum ThemeMode {
    THEME_SYSTEM = 0, THEME_LIGHT, THEME_DARK, THEME_MOCHA, THEME_DRACULA, THEME_SOLARIZED,
    THEME_MODE_COUNT
} ThemeMode;

// Switches the active palette (THEME_SYSTEM is resolved first).
void theme_apply(ThemeMode mode);
const Theme *theme_palette(ThemeMode mode);
// The palette last applied (never THEME_SYSTEM).
ThemeMode theme_current(void);
// Keys for help text.
#define THEME_KEYS "system, light, dark, mocha, dracula or solarized"
// Display name ("Catppuccin Mocha") and settings / command line key ("mocha").
const char *theme_mode_name(ThemeMode mode);
const char *theme_mode_key(ThemeMode mode);
// Key -> mode, -1 if unknown.
int  theme_mode_from_key(const char *key);

// System theme: 1 = dark, 0 = light, -1 = unknown (treated as light).
// theme_watch_start() detects synchronously once, then re-checks every few
// seconds on a background thread so the app follows OS theme changes.
void theme_watch_start(void);
int  theme_system(void);

// Resolves THEME_SYSTEM to THEME_LIGHT / THEME_DARK (unknown system theme -> light);
// other modes are returned unchanged.
ThemeMode theme_resolve(ThemeMode mode);
bool theme_mode_is_dark(ThemeMode mode);

#endif
