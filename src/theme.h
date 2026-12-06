// ADBuddy - colour themes (light / dark) and system theme detection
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

typedef enum ThemeMode { THEME_SYSTEM = 0, THEME_LIGHT, THEME_DARK } ThemeMode;

// Switches the active palette.
void theme_apply(bool dark);
const Theme *theme_palette(bool dark);

// System theme: 1 = dark, 0 = light, -1 = unknown (treated as light).
// theme_watch_start() detects synchronously once, then re-checks every few
// seconds on a background thread so the app follows OS theme changes.
void theme_watch_start(void);
int  theme_system(void);

// Resolves a mode to dark/light (unknown system theme -> light).
bool theme_mode_is_dark(ThemeMode mode);

#endif
