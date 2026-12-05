// ADBuddy - colour themes (light / dark) and system theme detection
#include "theme.h"
#include "platform.h"

#define RGB(r, g, b)      ((Clay_Color){ (r), (g), (b), 255 })
#define RGBA(r, g, b, a)  ((Clay_Color){ (r), (g), (b), (a) })

static const Theme kDark = {
    .dark = true,
    .bg = RGB(16, 18, 23), .header = RGB(21, 24, 30), .panel = RGB(25, 28, 35), .panel2 = RGB(31, 35, 44),
    .panel3 = RGB(38, 43, 54), .border = RGB(42, 47, 58), .borderActive = RGB(52, 58, 72), .hover = RGB(35, 40, 50),
    .sel = RGB(27, 62, 47), .selHover = RGB(33, 74, 56),
    .rowStripe = RGBA(255, 255, 255, 4), .scrim = RGBA(0, 0, 0, 150), .ghost = RGBA(40, 46, 58, 240),
    .tipBg = RGB(8, 9, 12), .tipText = RGB(230, 233, 239),
    .scrollThumb = RGBA(140, 150, 170, 70), .scrollThumbHot = RGBA(160, 170, 190, 150),
    .btnSecondaryHover = RGB(48, 54, 67), .dropHover = RGB(27, 33, 36),
    .text = RGB(230, 233, 239), .textDim = RGB(158, 166, 180), .textMute = RGB(106, 114, 129),
    .iconDisabled = RGBA(106, 114, 129, 120),
    .accent = RGB(61, 220, 132), .accentHi = RGB(94, 234, 158), .accentDk = RGB(30, 110, 70), .accentTxt = RGB(8, 32, 18),
    .accentSoft = RGBA(61, 220, 132, 34), .accentStrong = RGBA(61, 220, 132, 70),
    .danger = RGB(239, 83, 80), .dangerHi = RGB(248, 113, 113), .dangerSoft = RGBA(239, 83, 80, 40),
    .dangerText = RGB(252, 165, 165), .onDanger = RGB(255, 255, 255),
    .warn = RGB(245, 176, 65), .blue = RGB(96, 165, 250), .blueSoft = RGBA(96, 165, 250, 36), .folder = RGB(240, 190, 80),
    .fileImage = RGB(167, 139, 250), .fileVideo = RGB(248, 113, 113), .fileAudio = RGB(244, 114, 182),
    .fileApk = RGB(52, 199, 116), .fileArchive = RGB(251, 146, 60), .fileText = RGB(129, 146, 170),
    .fileDoc = RGB(96, 165, 250), .fileOther = RGB(118, 128, 145),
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
    .iconDisabled = RGBA(128, 136, 149, 130),
    .accent = RGB(22, 163, 90), .accentHi = RGB(28, 184, 103), .accentDk = RGB(163, 222, 188), .accentTxt = RGB(255, 255, 255),
    .accentSoft = RGBA(22, 163, 90, 30), .accentStrong = RGBA(22, 163, 90, 60),
    .danger = RGB(220, 50, 50), .dangerHi = RGB(236, 72, 72), .dangerSoft = RGBA(220, 50, 50, 28),
    .dangerText = RGB(185, 28, 28), .onDanger = RGB(255, 255, 255),
    .warn = RGB(194, 120, 3), .blue = RGB(37, 99, 235), .blueSoft = RGBA(37, 99, 235, 30), .folder = RGB(236, 170, 36),
    .fileImage = RGB(139, 92, 246), .fileVideo = RGB(239, 68, 68), .fileAudio = RGB(236, 72, 153),
    .fileApk = RGB(22, 163, 74), .fileArchive = RGB(234, 88, 12), .fileText = RGB(100, 116, 139),
    .fileDoc = RGB(59, 130, 246), .fileOther = RGB(120, 130, 145),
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
