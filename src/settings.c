// ADBuddy - persistent user settings
#include "settings.h"
#include "theme.h"
#include "core.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Settings g_settings;

// --theme / ADBUDDY_THEME apply to this session only: the file keeps the stored
// choice unless the user picks a different theme in the settings page.
static bool s_themeOverridden;
static int  s_themeOverride, s_themeStored;

void settings_override_theme(int theme) {
    s_themeStored = g_settings.theme;
    s_themeOverride = theme;
    s_themeOverridden = true;
    g_settings.theme = theme;
}

void settings_defaults(Settings *s) {
    memset(s, 0, sizeof(*s));
    s->theme = THEME_SYSTEM;
    s->themeFx = THEME_FX_REVEAL;
    s->zoom = 1.0f;
    s->installFlags = INSTALL_REPLACE;
    s->mirrorAttach = MIRROR_ATTACH_SAME_WINDOW;
    s->mirrorQuality = MIRROR_Q_BALANCED;
    s->animations = true;
}

static bool parse_bool(const char *v);

bool settings_animations(void) {
    static int env = -2;   // -2 = not read yet, -1 = not set
    if (env == -2) {
        const char *v = getenv("ADBUDDY_ANIMATIONS");
        env = (v && v[0]) ? (parse_bool(v) ? 1 : 0) : -1;
    }
    return env >= 0 ? env == 1 : g_settings.animations;
}

static bool s_readOnly;
void settings_set_read_only(bool readOnly) { s_readOnly = readOnly; }

const char *settings_path(void) {
    static char path[PLAT_PATH_MAX];
    if (path[0]) return path;
    const char *env = getenv("ADBUDDY_CONFIG");
    if (env && env[0]) snprintf(path, sizeof(path), "%s", env);
    else snprintf(path, sizeof(path), "%s%ssettings.ini", plat_config_dir(), PLAT_SEP_STR);
    return path;
}

static const char *kFxNames[] = { "reveal", "fade", "none" };
static const char *kAttachNames[] = { "same_window", "separate_window" };
static const char *kQualityNames[] = { "low", "balanced", "high" };

static int name_index(const char *v, const char *const *names, int n, int def) {
    for (int i = 0; i < n; i++) if (!strcmp(v, names[i])) return i;
    return def;
}

static bool parse_bool(const char *v) { return !strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "yes") || !strcmp(v, "on"); }

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

bool settings_load(void) {
    settings_defaults(&g_settings);
    FILE *f = plat_fopen(settings_path(), "rb");
    if (!f) return false;
    char line[PLAT_PATH_MAX + 64];
    Settings *s = &g_settings;
    while (fgets(line, sizeof(line), f)) {
        str_trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        str_trim(k);
        str_trim(v);
        if (!strcmp(k, "theme")) { int t = theme_mode_from_key(v); s->theme = t < 0 ? THEME_SYSTEM : t; }
        else if (!strcmp(k, "theme_transition")) s->themeFx = name_index(v, kFxNames, 3, THEME_FX_REVEAL);
        else if (!strcmp(k, "zoom")) s->zoom = clampf((float)atof(v), 0.7f, 2.0f);
        else if (!strcmp(k, "show_hidden")) s->showHidden = parse_bool(v);
        else if (!strcmp(k, "animations")) s->animations = parse_bool(v);
        else if (!strcmp(k, "apps_show_system")) s->appsShowSystem = parse_bool(v);
        else if (!strcmp(k, "setup_done")) s->setupDone = parse_bool(v);
        else if (!strcmp(k, "install_flags")) s->installFlags = atoi(v) & 0xF;
        else if (!strcmp(k, "adb_path")) str_copy(s->adbPath, sizeof(s->adbPath), v);
        else if (!strcmp(k, "mirror_window")) s->mirrorAttach = name_index(v, kAttachNames, 2, MIRROR_ATTACH_SAME_WINDOW);
        else if (!strcmp(k, "mirror_quality")) s->mirrorQuality = name_index(v, kQualityNames, 3, MIRROR_Q_BALANCED);
        else if (!strcmp(k, "mirror_screen_off")) s->mirrorScreenOff = parse_bool(v);
        else if (!strcmp(k, "language")) str_copy(s->language, sizeof(s->language), !strcmp(v, "system") ? "" : v);
        else if (!strcmp(k, "mirror_panel_width")) { int w = atoi(v); s->mirrorPanelWidth = w >= 200 && w <= 2000 ? w : 0; }
    }
    fclose(f);
    return true;
}

bool settings_save(void) {
    if (s_readOnly) return true;
    FILE *f = plat_fopen(settings_path(), "wb");
    if (!f) return false;
    const Settings *s = &g_settings;
    int theme = s->theme;
    if (s_themeOverridden) {
        if (theme == s_themeOverride) theme = s_themeStored;
        else s_themeOverridden = false;   // the user chose a theme: store it from now on
    }
    fprintf(f, "# ADBuddy settings\n");
    fprintf(f, "setup_done=%d\n", s->setupDone ? 1 : 0);
    fprintf(f, "theme=%s\n", theme_mode_key((ThemeMode)theme));
    fprintf(f, "language=%s\n", s->language[0] ? s->language : "system");
    fprintf(f, "animations=%d\n", s->animations ? 1 : 0);
    fprintf(f, "theme_transition=%s\n", kFxNames[s->themeFx >= 0 && s->themeFx < 3 ? s->themeFx : 0]);
    fprintf(f, "zoom=%.2f\n", s->zoom);
    fprintf(f, "show_hidden=%d\n", s->showHidden ? 1 : 0);
    fprintf(f, "apps_show_system=%d\n", s->appsShowSystem ? 1 : 0);
    fprintf(f, "install_flags=%d\n", s->installFlags);
    fprintf(f, "adb_path=%s\n", s->adbPath);
    fprintf(f, "mirror_window=%s\n", kAttachNames[s->mirrorAttach == MIRROR_ATTACH_SEPARATE ? 1 : 0]);
    fprintf(f, "mirror_quality=%s\n", kQualityNames[s->mirrorQuality >= 0 && s->mirrorQuality < 3 ? s->mirrorQuality : 1]);
    fprintf(f, "mirror_screen_off=%d\n", s->mirrorScreenOff ? 1 : 0);
    if (s->mirrorPanelWidth) fprintf(f, "mirror_panel_width=%d\n", s->mirrorPanelWidth);
    bool ok = fflush(f) == 0;
    fclose(f);
    return ok;
}
