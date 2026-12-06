// ADBuddy - colour themes and system theme detection
#include "theme.h"
#include "i18n.h"
#include "platform.h"

#include <string.h>

#define RGB(r, g, b)      ((Clay_Color){ (r), (g), (b), 255 })
#define RGBA(r, g, b, a)  ((Clay_Color){ (r), (g), (b), (a) })

// Icon and accent colours: muted (saturation about 0.5-0.7) so they are easy on the
// eyes, with distinct hues per file type, and at least 4:1 contrast against the
// panels (3:1 on a selected row) so every icon stays clear. Folders are large
// filled shapes and get a warmer, slightly lighter amber.
static const Theme kDark = {
    .dark = true,
    .bg = RGB(16, 18, 23), .header = RGB(21, 24, 30), .panel = RGB(25, 28, 35), .panel2 = RGB(31, 35, 44),
    .panel3 = RGB(38, 43, 54), .border = RGB(42, 47, 58), .borderActive = RGB(52, 58, 72), .hover = RGB(35, 40, 50),
    .sel = RGB(27, 62, 47), .selHover = RGB(33, 74, 56),
    .rowStripe = RGBA(255, 255, 255, 4), .scrim = RGBA(0, 0, 0, 150), .ghost = RGBA(40, 46, 58, 240),
    .tipBg = RGB(8, 9, 12), .tipText = RGB(230, 233, 239),
    .scrollThumb = RGBA(140, 150, 170, 70), .scrollThumbHot = RGBA(160, 170, 190, 150),
    .btnSecondaryHover = RGB(48, 54, 67), .dropHover = RGB(27, 33, 36),
    .text = RGB(230, 233, 239), .textDim = RGB(158, 166, 180), .textMute = RGB(118, 126, 142),
    .iconDisabled = RGBA(118, 126, 142, 110), .icon = RGB(160, 169, 184),
    .accent = RGB(74, 204, 136), .accentHi = RGB(104, 220, 160), .accentDk = RGB(30, 104, 68), .accentTxt = RGB(8, 32, 18),
    .accentSoft = RGBA(74, 204, 136, 34), .accentStrong = RGBA(74, 204, 136, 70),
    .danger = RGB(230, 100, 98), .dangerHi = RGB(240, 124, 122), .dangerSoft = RGBA(230, 100, 98, 40),
    .dangerText = RGB(252, 165, 165), .onDanger = RGB(255, 255, 255),
    .warn = RGB(230, 178, 96), .blue = RGB(118, 168, 230), .blueSoft = RGBA(118, 168, 230, 36), .folder = RGB(215, 162, 57),
    .fileImage = RGB(172, 143, 223), .fileVideo = RGB(226, 130, 136), .fileAudio = RGB(212, 132, 182),
    .fileApk = RGB(69, 181, 121), .fileArchive = RGB(212, 141, 93), .fileText = RGB(146, 158, 176),
    .fileDoc = RGB(114, 161, 214), .fileOther = RGB(130, 136, 149),
};

static const Theme kLight = {
    .dark = false,
    .bg = RGB(240, 242, 246), .header = RGB(255, 255, 255), .panel = RGB(255, 255, 255), .panel2 = RGB(246, 247, 250),
    .panel3 = RGB(233, 236, 241), .border = RGB(220, 224, 231), .borderActive = RGB(196, 203, 214), .hover = RGB(240, 242, 246),
    .sel = RGB(211, 244, 225), .selHover = RGB(193, 237, 212),
    .rowStripe = RGBA(15, 23, 42, 6), .scrim = RGBA(15, 20, 30, 110), .ghost = RGBA(255, 255, 255, 248),
    .tipBg = RGB(31, 35, 43), .tipText = RGB(240, 242, 246),
    .scrollThumb = RGBA(100, 110, 130, 80), .scrollThumbHot = RGBA(80, 90, 110, 160),
    .btnSecondaryHover = RGB(224, 228, 235), .dropHover = RGB(241, 250, 245),
    .text = RGB(22, 26, 33), .textDim = RGB(72, 82, 97), .textMute = RGB(128, 136, 149),
    .iconDisabled = RGBA(128, 136, 149, 130), .icon = RGB(92, 104, 122),
    .accent = RGB(22, 142, 80), .accentHi = RGB(26, 156, 88), .accentDk = RGB(163, 222, 188), .accentTxt = RGB(255, 255, 255),
    .accentSoft = RGBA(22, 142, 80, 30), .accentStrong = RGBA(22, 142, 80, 60),
    .danger = RGB(204, 55, 55), .dangerHi = RGB(220, 70, 70), .dangerSoft = RGBA(204, 55, 55, 28),
    .dangerText = RGB(185, 28, 28), .onDanger = RGB(255, 255, 255),
    .warn = RGB(178, 112, 22), .blue = RGB(44, 104, 206), .blueSoft = RGBA(44, 104, 206, 30), .folder = RGB(222, 160, 46),
    .fileImage = RGB(141, 100, 210), .fileVideo = RGB(210, 75, 84), .fileAudio = RGB(196, 78, 152),
    .fileApk = RGB(35, 139, 83), .fileArchive = RGB(187, 98, 38), .fileText = RGB(107, 123, 148),
    .fileDoc = RGB(50, 123, 207), .fileOther = RGB(123, 129, 142),
};

// Catppuccin Mocha (catppuccin.com/palette): crust / mantle / base / surface0-2 for
// the surfaces, text / subtext / overlay for text, mauve as the accent.
static const Theme kMocha = {
    .dark = true,
    .bg = RGB(17, 17, 27), .header = RGB(24, 24, 37), .panel = RGB(30, 30, 46), .panel2 = RGB(37, 37, 55),
    .panel3 = RGB(49, 50, 68), .border = RGB(49, 50, 68), .borderActive = RGB(69, 71, 90), .hover = RGB(42, 43, 60),
    .sel = RGB(64, 56, 88), .selHover = RGB(75, 65, 101),
    .rowStripe = RGBA(205, 214, 244, 4), .scrim = RGBA(0, 0, 0, 150), .ghost = RGBA(49, 50, 68, 240),
    .tipBg = RGB(17, 17, 27), .tipText = RGB(205, 214, 244),
    .scrollThumb = RGBA(108, 112, 134, 110), .scrollThumbHot = RGBA(147, 153, 178, 170),
    .btnSecondaryHover = RGB(69, 71, 90), .dropHover = RGB(41, 38, 60),
    .text = RGB(205, 214, 244), .textDim = RGB(166, 173, 200), .textMute = RGB(127, 132, 156),
    .iconDisabled = RGBA(108, 112, 134, 130), .icon = RGB(147, 153, 178),
    .accent = RGB(203, 166, 247), .accentHi = RGB(216, 188, 250), .accentDk = RGB(88, 70, 122), .accentTxt = RGB(17, 17, 27),
    .accentSoft = RGBA(203, 166, 247, 34), .accentStrong = RGBA(203, 166, 247, 72),
    .danger = RGB(243, 139, 168), .dangerHi = RGB(246, 162, 186), .dangerSoft = RGBA(243, 139, 168, 40),
    .dangerText = RGB(243, 139, 168), .onDanger = RGB(17, 17, 27),
    .warn = RGB(250, 179, 135), .blue = RGB(137, 180, 250), .blueSoft = RGBA(137, 180, 250, 36), .folder = RGB(249, 226, 175),
    .fileImage = RGB(180, 190, 254), .fileVideo = RGB(243, 139, 168), .fileAudio = RGB(245, 194, 231),
    .fileApk = RGB(166, 227, 161), .fileArchive = RGB(250, 179, 135), .fileText = RGB(166, 173, 200),
    .fileDoc = RGB(116, 199, 236), .fileOther = RGB(127, 132, 156),
};
// Dracula (draculatheme.com/spec): background #282a36 with its darker UI shades,
// selection #44475a, purple as the accent.
static const Theme kDracula = {
    .dark = true,
    .bg = RGB(25, 26, 33), .header = RGB(33, 34, 44), .panel = RGB(40, 42, 54), .panel2 = RGB(46, 48, 62),
    .panel3 = RGB(52, 55, 70), .border = RGB(52, 55, 70), .borderActive = RGB(66, 68, 80), .hover = RGB(50, 52, 67),
    .sel = RGB(68, 71, 90), .selHover = RGB(80, 84, 107),
    .rowStripe = RGBA(248, 248, 242, 4), .scrim = RGBA(0, 0, 0, 150), .ghost = RGBA(52, 55, 70, 240),
    .tipBg = RGB(25, 26, 33), .tipText = RGB(248, 248, 242),
    .scrollThumb = RGBA(98, 114, 164, 120), .scrollThumbHot = RGBA(128, 142, 190, 180),
    .btnSecondaryHover = RGB(68, 71, 90), .dropHover = RGB(50, 48, 70),
    .text = RGB(248, 248, 242), .textDim = RGB(191, 193, 208), .textMute = RGB(131, 142, 186),
    .iconDisabled = RGBA(98, 114, 164, 130), .icon = RGB(170, 175, 200),
    .accent = RGB(189, 147, 249), .accentHi = RGB(205, 172, 251), .accentDk = RGB(84, 66, 122), .accentTxt = RGB(25, 26, 33),
    .accentSoft = RGBA(189, 147, 249, 36), .accentStrong = RGBA(189, 147, 249, 76),
    .danger = RGB(255, 85, 85), .dangerHi = RGB(255, 115, 115), .dangerSoft = RGBA(255, 85, 85, 40),
    .dangerText = RGB(255, 140, 140), .onDanger = RGB(25, 26, 33),
    .warn = RGB(255, 184, 108), .blue = RGB(139, 233, 253), .blueSoft = RGBA(139, 233, 253, 32), .folder = RGB(241, 250, 140),
    .fileImage = RGB(189, 147, 249), .fileVideo = RGB(255, 85, 85), .fileAudio = RGB(255, 121, 198),
    .fileApk = RGB(80, 250, 123), .fileArchive = RGB(255, 184, 108), .fileText = RGB(191, 193, 208),
    .fileDoc = RGB(139, 233, 253), .fileOther = RGB(131, 142, 186),
};
// Solarized Light (ethanschoonover.com/solarized): warm base3 / base2 paper, base02
// text. Accents are the Solarized hues; blue, green and yellow are taken a little
// darker so text and icons keep at least 4.5:1 / 3:1 contrast on the cream panels.
static const Theme kSolarized = {
    .dark = false,
    .bg = RGB(238, 232, 213), .header = RGB(253, 246, 227), .panel = RGB(253, 246, 227), .panel2 = RGB(247, 240, 220),
    .panel3 = RGB(238, 232, 213), .border = RGB(224, 217, 194), .borderActive = RGB(204, 196, 172), .hover = RGB(244, 237, 216),
    .sel = RGB(218, 230, 226), .selHover = RGB(204, 222, 224),
    .rowStripe = RGBA(88, 110, 117, 9), .scrim = RGBA(0, 43, 54, 110), .ghost = RGBA(253, 246, 227, 248),
    .tipBg = RGB(7, 54, 66), .tipText = RGB(238, 232, 213),
    .scrollThumb = RGBA(101, 123, 131, 90), .scrollThumbHot = RGBA(88, 110, 117, 170),
    .btnSecondaryHover = RGB(230, 223, 200), .dropHover = RGB(236, 239, 228),
    .text = RGB(7, 54, 66), .textDim = RGB(88, 110, 117), .textMute = RGB(101, 123, 131),
    .iconDisabled = RGBA(147, 161, 161, 170), .icon = RGB(88, 110, 117),
    .accent = RGB(31, 117, 178), .accentHi = RGB(38, 139, 210), .accentDk = RGB(173, 207, 228), .accentTxt = RGB(253, 246, 227),
    .accentSoft = RGBA(38, 139, 210, 30), .accentStrong = RGBA(38, 139, 210, 64),
    .danger = RGB(220, 50, 47), .dangerHi = RGB(232, 72, 68), .dangerSoft = RGBA(220, 50, 47, 28),
    .dangerText = RGB(178, 34, 31), .onDanger = RGB(253, 246, 227),
    .warn = RGB(158, 112, 0), .blue = RGB(31, 117, 178), .blueSoft = RGBA(38, 139, 210, 28), .folder = RGB(181, 137, 0),
    .fileImage = RGB(108, 113, 196), .fileVideo = RGB(220, 50, 47), .fileAudio = RGB(211, 54, 130),
    .fileApk = RGB(106, 124, 0), .fileArchive = RGB(203, 75, 22), .fileText = RGB(88, 110, 117),
    .fileDoc = RGB(31, 117, 178), .fileOther = RGB(120, 134, 136),
};

Theme g_theme = kLight;

static const struct { const char *key, *name; const Theme *pal; } kModes[THEME_MODE_COUNT] = {
    [THEME_SYSTEM]    = { "system", N_("System"), NULL },
    [THEME_LIGHT]     = { "light", N_("Light"), &kLight },
    [THEME_DARK]      = { "dark", N_("Dark"), &kDark },
    [THEME_MOCHA]     = { "mocha", "Catppuccin Mocha", &kMocha },
    [THEME_DRACULA]   = { "dracula", "Dracula", &kDracula },
    [THEME_SOLARIZED] = { "solarized", "Solarized Light", &kSolarized },
};

static ThemeMode valid_mode(ThemeMode m) { return (int)m >= 0 && m < THEME_MODE_COUNT ? m : THEME_SYSTEM; }

const char *theme_mode_key(ThemeMode mode) { return kModes[valid_mode(mode)].key; }
const char *theme_mode_name(ThemeMode mode) { return tr(kModes[valid_mode(mode)].name); }

int theme_mode_from_key(const char *key) {
    if (!key) return -1;
    for (int i = 0; i < THEME_MODE_COUNT; i++) if (!strcmp(key, kModes[i].key)) return i;
    if (!strcmp(key, "catppuccin") || !strcmp(key, "catppuccin-mocha")) return THEME_MOCHA;
    if (!strcmp(key, "solarized-light")) return THEME_SOLARIZED;
    return -1;
}

const Theme *theme_palette(ThemeMode mode) { return kModes[theme_resolve(mode)].pal; }
static ThemeMode g_applied = THEME_LIGHT;
void theme_apply(ThemeMode mode) {
    g_applied = theme_resolve(mode);
    g_theme = *kModes[g_applied].pal;
}
ThemeMode theme_current(void) { return g_applied; }

// ---------------------------------------------------------------------------
// System theme watcher
// ---------------------------------------------------------------------------
static volatile int g_system = -1;
static volatile bool g_watching = false;

static void watch_thread(void *arg) {
    (void)arg;
    for (;;) {
        plat_sleep_ms(2500);
        g_system = plat_system_theme();
    }
}

void theme_watch_start(void) {
    if (g_watching) return;
    g_watching = true;
    g_system = plat_system_theme();
    plat_thread_start(watch_thread, NULL);
}

int theme_system(void) { return g_system; }

ThemeMode theme_resolve(ThemeMode mode) {
    mode = valid_mode(mode);
    if (mode != THEME_SYSTEM) return mode;
    return g_system == 1 ? THEME_DARK : THEME_LIGHT;   // unknown -> light
}

bool theme_mode_is_dark(ThemeMode mode) { return theme_palette(mode)->dark; }
