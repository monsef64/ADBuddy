// ADBuddy - persistent user settings (key=value text file in the config directory)
#ifndef ADBUDDY_SETTINGS_H
#define ADBUDDY_SETTINGS_H

#include <stdbool.h>
#include "platform.h"

typedef enum ThemeFx { THEME_FX_REVEAL = 0, THEME_FX_FADE, THEME_FX_NONE } ThemeFx;

typedef struct Settings {
    int   theme;           // ThemeMode (system / light / dark)
    int   themeFx;         // ThemeFx: transition when the theme changes
    float zoom;            // UI zoom 0.7 .. 2.0
    bool  showHidden;      // show dot files
    int   installFlags;    // default INSTALL_* flags
    bool  builtinViewer;   // open photos / videos in the built-in viewer
    bool  autoplay;        // start videos immediately
    float volume;          // 0 .. 1
    bool  muted;
    char  adbPath[PLAT_PATH_MAX];   // "" = auto-detect
} Settings;

extern Settings g_settings;

void        settings_defaults(Settings *s);
// Loads the settings file (missing keys keep their defaults). False if there was no file.
bool        settings_load(void);
bool        settings_save(void);
// Location of the settings file ($ADBUDDY_CONFIG overrides it).
const char *settings_path(void);
// Session-only theme (command line / environment); not written to the file.
void        settings_override_theme(int theme);

#endif
