// ADBuddy - colour themes (light / dark) and system theme detection
#include "theme.h"
#include "platform.h"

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

Theme g_theme = kLight;

const Theme *theme_palette(bool dark) { return dark ? &kDark : &kLight; }

void theme_apply(bool dark) { g_theme = dark ? kDark : kLight; }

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

bool theme_mode_is_dark(ThemeMode mode) {
    if (mode == THEME_DARK) return true;
    if (mode == THEME_LIGHT) return false;
    return g_system == 1;   // unknown -> light
}
