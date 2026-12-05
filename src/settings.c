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
    s->builtinViewer = true;
    s->autoplay = true;
    s->volume = 0.8f;
}

const char *settings_path(void) {
    static char path[PLAT_PATH_MAX];
    if (path[0]) return path;
    const char *env = getenv("ADBUDDY_CONFIG");
    if (env && env[0]) snprintf(path, sizeof(path), "%s", env);
    else snprintf(path, sizeof(path), "%s%ssettings.ini", plat_config_dir(), PLAT_SEP_STR);
    return path;
}

static const char *kThemeNames[] = { "system", "light", "dark" };
static const char *kFxNames[] = { "reveal", "fade", "none" };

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
        if (!strcmp(k, "theme")) s->theme = name_index(v, kThemeNames, 3, THEME_SYSTEM);
        else if (!strcmp(k, "theme_transition")) s->themeFx = name_index(v, kFxNames, 3, THEME_FX_REVEAL);
        else if (!strcmp(k, "zoom")) s->zoom = clampf((float)atof(v), 0.7f, 2.0f);
        else if (!strcmp(k, "show_hidden")) s->showHidden = parse_bool(v);
        else if (!strcmp(k, "install_flags")) s->installFlags = atoi(v) & 0xF;
        else if (!strcmp(k, "builtin_viewer")) s->builtinViewer = parse_bool(v);
        else if (!strcmp(k, "autoplay")) s->autoplay = parse_bool(v);
        else if (!strcmp(k, "volume")) s->volume = clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "muted")) s->muted = parse_bool(v);
        else if (!strcmp(k, "adb_path")) str_copy(s->adbPath, sizeof(s->adbPath), v);
    }
    fclose(f);
    return true;
}

bool settings_save(void) {
    FILE *f = plat_fopen(settings_path(), "wb");
    if (!f) return false;
    const Settings *s = &g_settings;
    int theme = s->theme;
    if (s_themeOverridden) {
        if (theme == s_themeOverride) theme = s_themeStored;
        else s_themeOverridden = false;   // the user chose a theme: store it from now on
    }
    fprintf(f, "# ADBuddy settings\n");
    fprintf(f, "theme=%s\n", kThemeNames[theme >= 0 && theme < 3 ? theme : 0]);
    fprintf(f, "theme_transition=%s\n", kFxNames[s->themeFx >= 0 && s->themeFx < 3 ? s->themeFx : 0]);
    fprintf(f, "zoom=%.2f\n", s->zoom);
    fprintf(f, "show_hidden=%d\n", s->showHidden ? 1 : 0);
    fprintf(f, "install_flags=%d\n", s->installFlags);
    fprintf(f, "builtin_viewer=%d\n", s->builtinViewer ? 1 : 0);
    fprintf(f, "autoplay=%d\n", s->autoplay ? 1 : 0);
    fprintf(f, "volume=%.2f\n", s->volume);
    fprintf(f, "muted=%d\n", s->muted ? 1 : 0);
    fprintf(f, "adb_path=%s\n", s->adbPath);
    bool ok = fflush(f) == 0;
    fclose(f);
    return ok;
}
