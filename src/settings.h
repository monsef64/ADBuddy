// ADBuddy - persistent user settings (key=value text file in the config directory)
#ifndef ADBUDDY_SETTINGS_H
#define ADBUDDY_SETTINGS_H

#include <stdbool.h>
#include "platform.h"

typedef enum ThemeFx { THEME_FX_REVEAL = 0, THEME_FX_FADE, THEME_FX_NONE } ThemeFx;
typedef enum MirrorAttach { MIRROR_ATTACH_SAME_WINDOW = 0, MIRROR_ATTACH_SEPARATE } MirrorAttach;
typedef enum MirrorQuality { MIRROR_Q_LOW = 0, MIRROR_Q_BALANCED, MIRROR_Q_HIGH } MirrorQuality;

typedef struct Settings {
    int   theme;           // ThemeMode (system / light / dark / mocha / dracula / solarized)
    int   themeFx;         // ThemeFx: transition when the theme changes
    float zoom;            // UI zoom 0.7 .. 2.0
    bool  showHidden;      // show dot files
    int   installFlags;    // default INSTALL_* flags
    char  adbPath[PLAT_PATH_MAX];   // "" = auto-detect
    int   mirrorAttach;    // MirrorAttach: phone screen in the main window (default) or its own
    int   mirrorQuality;   // MirrorQuality: resolution / bit rate of the phone screen
    bool  mirrorScreenOff; // turn the phone's display off while mirroring
    int   mirrorPanelWidth;   // docked panel width in unscaled pixels (0 = default)
    char  language[16];    // interface language code ("" = the system language)
    bool  animations;      // tab / selection / hover animations, smooth scrolling, theme transition
    bool  appsShowSystem;  // Apps tab: list the phone's system apps too
    bool  setupDone;       // the first-launch setup helper was finished with Done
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
// Never write the file in this process (the separate mirror window shares it).
void        settings_set_read_only(bool readOnly);
// True when animations should play: the setting, unless ADBUDDY_ANIMATIONS=0/1 overrides it.
bool        settings_animations(void);

#endif
