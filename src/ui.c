// ADBuddy - user interface (Clay layout + interaction logic)
//
// Immediate-mode style: every frame the whole layout is declared with Clay,
// interaction is resolved with Clay_Hovered()/Clay_PointerOver() against the
// previous frame's layout. Anything that frees memory referenced by Clay text
// (directory listings) is deferred to the start of the next frame.
#include "raylib.h"
#include "ui.h"
#include "renderer.h"
#include "core.h"
#include "install.h"
#include "dragout.h"
#include "platform.h"
#include "util.h"
#include "theme.h"
#include "settings.h"
#include "mirror.h"
#include "h264dec.h"
#include "apps.h"
#include "adbsetup.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#ifndef ADBUDDY_VERSION
#define ADBUDDY_VERSION "1.0.0"
#endif

// ---------------------------------------------------------------------------
// Theme
// ---------------------------------------------------------------------------
#define RGB(r, g, b)      ((Clay_Color){ (r), (g), (b), 255 })
#define RGBA(r, g, b, a)  ((Clay_Color){ (r), (g), (b), (a) })

#define C_BG          (g_theme.bg)
#define C_HEADER      (g_theme.header)
#define C_PANEL       (g_theme.panel)
#define C_PANEL2      (g_theme.panel2)
#define C_PANEL3      (g_theme.panel3)
#define C_BORDER      (g_theme.border)
#define C_HOVER       (g_theme.hover)
#define C_SEL         (g_theme.sel)
#define C_SEL_HOVER   (g_theme.selHover)
#define C_TEXT        (g_theme.text)
#define C_TEXT_DIM    (g_theme.textDim)
#define C_TEXT_MUTE   (g_theme.textMute)
#define C_ACCENT      (g_theme.accent)
#define C_ACCENT_HI   (g_theme.accentHi)
#define C_ACCENT_DK   (g_theme.accentDk)
#define C_ACCENT_TXT  (g_theme.accentTxt)
#define C_DANGER      (g_theme.danger)
#define C_WARN        (g_theme.warn)
#define C_BLUE        (g_theme.blue)
#define C_FOLDER      (g_theme.folder)
#define C_TRANSPARENT RGBA(0, 0, 0, 0)

#define S(x)  ((uint16_t)((float)(x) * U.scale + 0.5f))
#define SF(x) ((float)(x) * U.scale)

#define PANE_LOCAL  0
#define PANE_REMOTE 1
#define MAX_DEVICES 32

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
typedef struct FileItem {
    char    *name;
    bool     isDir;
    bool     isLink;
    bool     selected;
    uint64_t size;
    int64_t  mtime;
} FileItem;

typedef struct TextField {
    char buf[PLAT_PATH_MAX];
    int  cursor;   // byte offset
    bool selAll;   // whole text selected (typing replaces it)
} TextField;

#define PANE_HISTORY_MAX 64

typedef struct Pane {
    int       kind;
    char      path[PLAT_PATH_MAX];
    bool      loaded;
    FileItem *items;
    int       count;
    int      *vis;          // visible (filtered) item indices
    int       visCount;
    int       visCap;
    int       anchor;       // visible index for shift-select
    int       cursor;       // visible index with keyboard focus
    int       hoverRow;     // visible index hovered this frame (-1)
    bool      hoverRowSeen;

    // deferred operations
    bool      navRequested;
    char      navPath[PLAT_PATH_MAX];
    bool      refreshRequested;
    bool      scrollToTop;
    bool      scrollToCursor;

    // remote loading
    int       pendingRequest;
    bool      pendingKeepSel;
    bool      loading;
    char      error[512];

    // item to select after the next listing (new folder / renamed item)
    char      selectName[256];

    // path editing
    bool      editingPath;
    TextField pathField;

    // click tracking
    double    lastClickTime;
    int       lastClickRow;

    // back / forward history (heap strings, oldest first)
    char     *back[PANE_HISTORY_MAX];
    int       backCount;
    char     *fwd[PANE_HISTORY_MAX];
    int       fwdCount;
    int       histMove;     // -1 / +1 while a back / forward navigation is loading
} Pane;

typedef enum Tab { TAB_FILES, TAB_INSTALL, TAB_APPS, TAB_SETTINGS, TAB_COUNT } Tab;

typedef enum ModalKind { MODAL_NONE, MODAL_INPUT, MODAL_CONFIRM, MODAL_CONFLICT, MODAL_SETUP } ModalKind;
typedef enum InputPurpose {
    INPUT_NEW_FOLDER_REMOTE,
    INPUT_NEW_FOLDER_LOCAL,
    INPUT_RENAME_REMOTE,
    INPUT_ADB_PATH,
    INPUT_INSTALL_PATH,
} InputPurpose;
typedef enum ConfirmPurpose {
    CONFIRM_DELETE_REMOTE, CONFIRM_TRASH_LOCAL, CONFIRM_DELETE_LOCAL,
    CONFIRM_UNINSTALL_APP, CONFIRM_UNINSTALL_SYSTEM_APP, CONFIRM_DISABLE_APP,
} ConfirmPurpose;

typedef struct DragState {
    bool   pressed;        // button went down on a row
    bool   active;         // moved past the threshold -> dragging
    int    pane;
    int    pressRow;       // visible row index
    bool   deferSelect;    // select only pressRow on release if no drag happened
    float  startX, startY;
    int    itemCount;
    // OS drag-out
    int    exportTaskId;
    bool   startOsDrag;
    char **osPaths;
    int    osCount;
    bool   osIsTemp;
} DragState;

static struct {
    float  scale;          // effective UI scale = dpi * zoom
    float  pendingScale;   // applied at the start of the next frame (fonts are rebuilt)
    float  dpi;            // monitor content scale (1.0 = 96 DPI)
    float  zoom;           // user zoom, Ctrl +/-/0
    bool   zoomChanged;
    Tab    tab;
    Pane   panes[2];
    int    activePane;
    bool   showHidden;

    // devices
    AdbDevice  devices[MAX_DEVICES];
    int        deviceCount;
    bool       serverOk;
    char       adbErr[ADB_ERR_MAX];
    char       serial[128];          // selected device ("" = none)
    bool       deviceReady;          // selected device is in "device" state
    DeviceInfo info;
    bool       deviceMenuOpen;
    // folder last shown for each phone, so switching device tabs comes back to it
    struct { char serial[128]; char path[1024]; } devPaths[16];
    int        devPathNext;
    uint64_t   lastDevicePoll;

    // tasks
    TaskView   tasks[CORE_MAX_TASKS];
    int        taskCount;
    int        activeTasks;
    uint32_t   finishedCounter;
    bool       transfersCollapsed;

    // install options
    int        installFlags;

    // status bar
    char       status[512];
    bool       statusError;
    double     statusTime;

    // modal
    ModalKind      modal;
    InputPurpose   inputPurpose;
    ConfirmPurpose confirmPurpose;
    char           modalTitle[128];
    char           modalMessage[1024];
    char           modalOk[64];
    TextField      modalField;
    char         **confirmPaths;
    int            confirmCount;
    char           renameFrom[PLAT_PATH_MAX];
    bool           modalJustOpened;
    TaskView       conflict;          // MODAL_CONFLICT: the transfer waiting for an answer
    bool           conflictAll;       // "apply to the remaining items"

    // context menu
    bool   ctxOpen;
    bool   ctxJustOpened;
    float  ctxX, ctxY;
    int    ctxPane;

    // tooltip
    uint32_t tipId;
    double   tipStart;
    bool     tipSeen;
    char     tipText[128];

    DragState drag;

    // theme / settings
    bool   themeReq;          // waiting for the main loop to apply a theme change
    int    themeReqMode;      // resolved ThemeMode to switch to
    float  themeReqX, themeReqY;
    bool   themeOriginSet;    // a click asked for the change: start the transition there
    float  themeOriginX, themeOriginY;
    bool   settingsDirty;
    double settingsChangedAt;

    // tab switching animation
    Tab    tabPrev;
    double tabSwitchAt;

    // Apps tab
    AppEntry  *apps;              // snapshot from apps.c, sorted by package
    int        appCount;
    uint32_t   appsGen;
    AppsStatus appsSt;
    char       appsReqSerial[128];   // phone the list was requested for
    int       *appVis;            // indexes into apps: filtered and in display order
    int        appVisCount;
    bool       appVisDirty;
    char       appSel[192];       // selected package
    TextField  appSearch;
    char       appSearchShown[256];
    bool       appScrollToSel;
    double     appLastClick;
    int        appLastClickRow;
    bool       appCtxOpen, appCtxJustOpened;
    float      appCtxX, appCtxY;
    char       confirmPkg[192];   // app the confirmation dialog is about
    char       confirmPkgName[160];

    int    cursor;            // raylib mouse cursor
    const UiInput *in;
    double time;
} U;

// ---------------------------------------------------------------------------
// Per-frame arena for strings handed to Clay
// ---------------------------------------------------------------------------
#define ARENA_SIZE (2 * 1024 * 1024)
static char  *g_arena;
static size_t g_arenaUsed;

static void *arena_alloc(size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (g_arenaUsed + n > ARENA_SIZE) return NULL;
    void *p = g_arena + g_arenaUsed;
    g_arenaUsed += n;
    return p;
}

#if defined(__GNUC__) || defined(__clang__)
#define UI_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#define UI_PRINTF(f, a)
#endif
static Clay_String FMT(const char *fmt, ...) UI_PRINTF(1, 2);
static Clay_String FMT(const char *fmt, ...) {
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n >= (int)sizeof(tmp)) n = (int)sizeof(tmp) - 1;
    char *p = (char *)arena_alloc((size_t)n + 1);
    Clay_String s = { .isStaticallyAllocated = false, .length = 0, .chars = "" };
    if (!p) return s;
    memcpy(p, tmp, (size_t)n + 1);
    s.length = n;
    s.chars = p;
    return s;
}

// Copies s into the arena (safe for strings that may change before rendering).
static Clay_String STR(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)arena_alloc(n + 1);
    Clay_String r = { .isStaticallyAllocated = false, .length = 0, .chars = "" };
    if (!p) return r;
    memcpy(p, s, n + 1);
    r.length = (int32_t)n;
    r.chars = p;
    return r;
}

// Clay_String for a slice of a string (copied).
static Clay_String STRN(const char *s, int n) {
    char *p = (char *)arena_alloc((size_t)n + 1);
    Clay_String r = { .isStaticallyAllocated = false, .length = 0, .chars = "" };
    if (!p) return r;
    memcpy(p, s, (size_t)n);
    p[n] = 0;
    r.length = n;
    r.chars = p;
    return r;
}

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static Clay_TextElementConfig T(FontId f, Clay_Color c) {
    Clay_TextElementConfig t;
    memset(&t, 0, sizeof(t));
    t.fontId = (uint16_t)f;
    t.fontSize = (uint16_t)renderer_font_size(f);
    t.textColor = c;
    t.wrapMode = CLAY_TEXT_WRAP_NONE;
    return t;
}

static Clay_TextElementConfig TW(FontId f, Clay_Color c) {
    Clay_TextElementConfig t = T(f, c);
    t.wrapMode = CLAY_TEXT_WRAP_WORDS;
    t.lineHeight = (uint16_t)(t.fontSize * 1.35f);
    return t;
}

static void set_status(bool error, const char *fmt, ...) UI_PRINTF(2, 3);
static void set_status(bool error, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(U.status, sizeof(U.status), fmt, ap);
    va_end(ap);
    U.statusError = error;
    U.statusTime = U.time;
}

static void Icon(IconId icon, Clay_Color color, float size) {
    IconData *d = (IconData *)arena_alloc(sizeof(IconData));
    if (!d) return;
    d->kind = CUSTOM_ICON;
    d->icon = icon;
    d->color = color;
    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size) } }, .custom = { .customData = d } }) {}
}

static void Spacer(void) {
    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {}
}

static void VSpacer(void) {
    CLAY_AUTO_ID({ .layout = { .sizing = { .height = CLAY_SIZING_GROW(0) } } }) {}
}

static Clay_Color mix(Clay_Color a, Clay_Color b, float t) {
    Clay_Color r = { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
    return r;
}

// ---------------------------------------------------------------------------
// Animations
// ---------------------------------------------------------------------------
// Everything that moves goes through these helpers, so Settings > Animations (or
// ADBUDDY_ANIMATIONS=0) turns all of it off at once. While something animates,
// ui_is_busy() keeps the frames coming.
#define ANIM_COLOR_DUR 0.15   // selection / hover / toggle colour fades
#define ANIM_TAB_DUR   0.26   // page slide + fade and the tab indicator

static double   g_animUntil;   // keep drawing at full rate until then
static uint32_t g_frameNo;

static bool anim_on(void) { return settings_animations(); }
static void anim_keep(double until) { if (until > g_animUntil) g_animUntil = until; }
static bool anim_running(void) { return anim_on() && U.time < g_animUntil; }

static float ease_out_cubic(float x) {
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    float f = 1 - x;
    return 1 - f * f * f;
}

// 0..1 progress of an animation that started at `start`; always 1 when animations are off.
static float anim_progress(double start, double dur) {
    if (!anim_on() || dur <= 0) return 1;
    double t = (U.time - start) / dur;
    return t >= 1 ? 1 : (t <= 0 ? 0 : (float)t);
}

// Blends colours where one side may be fully transparent without passing through
// a dark half-transparent grey (transparent is stored as black).
static Clay_Color mix_alpha(Clay_Color a, Clay_Color b, float t) {
    if (a.a <= 0.5f) { a.r = b.r; a.g = b.g; a.b = b.b; }
    if (b.a <= 0.5f) { b.r = a.r; b.g = a.g; b.b = a.b; }
    return mix(a, b, t);
}

// Animated colours: a background or border fades to its new colour instead of
// jumping (selection, hover, the active tab, check boxes, theme cards...). Call it
// inside the element's CLAY(...) declaration: it is keyed by the element being
// declared, plus a salt for a second property of the same element.
#define ACOL_SLOTS 1024
static struct AnimColor {
    uint32_t   key;
    uint32_t   seen;    // frame number it was last asked for
    Clay_Color from, to;
    double     start;
} g_acol[ACOL_SLOTS];

static bool col_eq(Clay_Color a, Clay_Color b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

static Clay_Color anim_color_k(uint32_t salt, Clay_Color target) {
    if (!anim_on()) return target;
    uint32_t key = (Clay_GetOpenElementId() * 2654435761u) ^ salt;
    if (!key) key = 1;
    uint32_t h = (key ^ (key >> 15)) & (ACOL_SLOTS - 1);
    struct AnimColor *slot = NULL, *spare = NULL;
    for (int i = 0; i < 8; i++) {
        struct AnimColor *e = &g_acol[(h + (uint32_t)i) & (ACOL_SLOTS - 1)];
        if (e->key == key) { slot = e; break; }
        if (!spare && (e->key == 0 || e->seen + 2 < g_frameNo)) spare = e;
    }
    if (!slot || slot->seen + 2 < g_frameNo) {
        // first sighting (or back after being hidden): show the colour as it is
        if (!slot) slot = spare;
        if (!slot) return target;
        slot->key = key;
        slot->from = slot->to = target;
        slot->start = -1e9;
        slot->seen = g_frameNo;
        return target;
    }
    slot->seen = g_frameNo;
    float k = ease_out_cubic(anim_progress(slot->start, ANIM_COLOR_DUR));
    Clay_Color cur = k >= 1 ? slot->to : mix_alpha(slot->from, slot->to, k);
    if (!col_eq(slot->to, target)) {
        slot->from = cur;
        slot->to = target;
        slot->start = U.time;
        anim_keep(U.time + ANIM_COLOR_DUR);
        return cur;
    }
    if (k < 1) anim_keep(slot->start + ANIM_COLOR_DUR);
    return cur;
}
#define ACOL(c)        anim_color_k(0, (c))
#define ACOL_BORDER(c) anim_color_k(0x9E3779B9u, (c))

// Switches the page; the new one slides in from the side of its tab.
static void set_tab(Tab t) {
    if (U.tab == t) return;
    U.tabPrev = U.tab;
    U.tab = t;
    U.tabSwitchAt = U.time;
    U.ctxOpen = false;
    U.appCtxOpen = false;
    if (anim_on()) anim_keep(U.time + ANIM_TAB_DUR);
}

static void file_icon_for(const char *name, bool isDir, IconId *icon, Clay_Color *color) {
    if (isDir) { *icon = ICON_FOLDER; *color = C_FOLDER; return; }
    char ext[16];
    path_ext_lower(name, ext, sizeof(ext));
    static const char *img[] = { ".jpg", ".jpeg", ".png", ".gif", ".webp", ".bmp", ".heic", ".heif", ".svg", ".tif", ".tiff", ".ico", ".dng", ".raw" };
    static const char *vid[] = { ".mp4", ".mkv", ".avi", ".mov", ".webm", ".3gp", ".m4v", ".wmv", ".flv", ".ts" };
    static const char *aud[] = { ".mp3", ".wav", ".ogg", ".flac", ".m4a", ".aac", ".opus", ".amr", ".wma", ".mid" };
    static const char *arc[] = { ".zip", ".rar", ".7z", ".tar", ".gz", ".xz", ".bz2", ".tgz", ".zst", ".obb", ".img", ".iso" };
    static const char *apk[] = { ".apk", ".xapk", ".apks", ".apkm", ".aab" };
    static const char *txt[] = { ".txt", ".log", ".md", ".json", ".xml", ".csv", ".ini", ".cfg", ".conf", ".yaml", ".yml", ".sh", ".prop", ".html", ".js", ".c", ".h", ".py", ".java", ".kt" };
    static const char *doc[] = { ".pdf", ".doc", ".docx", ".xls", ".xlsx", ".ppt", ".pptx", ".odt", ".ods", ".odp", ".rtf", ".epub" };
#define MATCH(arr) for (size_t i = 0; i < ARRAY_COUNT(arr); i++) if (!strcmp(ext, arr[i]))
    MATCH(img) { *icon = ICON_FILE_IMAGE;   *color = g_theme.fileImage; return; }
    MATCH(vid) { *icon = ICON_FILE_VIDEO;   *color = g_theme.fileVideo; return; }
    MATCH(aud) { *icon = ICON_FILE_AUDIO;   *color = g_theme.fileAudio; return; }
    MATCH(apk) { *icon = ICON_FILE_APK;     *color = g_theme.fileApk; return; }
    MATCH(arc) { *icon = ICON_FILE_ARCHIVE; *color = g_theme.fileArchive; return; }
    MATCH(txt) { *icon = ICON_FILE_TEXT;    *color = g_theme.fileText; return; }
    MATCH(doc) { *icon = ICON_FILE_DOC;     *color = g_theme.fileDoc; return; }
#undef MATCH
    *icon = ICON_FILE;
    *color = g_theme.fileOther;
}

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------
typedef enum BtnStyle { BTN_GHOST, BTN_PRIMARY, BTN_SECONDARY, BTN_DANGER } BtnStyle;

static void note_tooltip(const char *text) {
    if (!text || !text[0]) return;
    uint32_t id = Clay_GetOpenElementId();
    if (U.tipId != id) {
        U.tipId = id;
        U.tipStart = U.time;
        str_copy(U.tipText, sizeof(U.tipText), text);
    }
    U.tipSeen = true;
}

static bool Button(const char *label, IconId icon, BtnStyle style, bool enabled) {
    bool clicked = false;
    Clay_Color bg, fg, border = C_TRANSPARENT;
    switch (style) {
    case BTN_PRIMARY:   bg = C_ACCENT; fg = C_ACCENT_TXT; break;
    case BTN_DANGER:    bg = C_DANGER; fg = g_theme.onDanger; break;
    case BTN_SECONDARY: bg = C_PANEL3; fg = C_TEXT; border = C_BORDER; break;
    default:            bg = C_TRANSPARENT; fg = C_TEXT_DIM; break;
    }
    if (!enabled) { fg = C_TEXT_MUTE; if (style != BTN_GHOST) bg = C_PANEL2; }
    CLAY_AUTO_ID({
        .layout = { .sizing = { .height = CLAY_SIZING_FIXED(SF(30)) }, .padding = { S(11), S(12), 0, 0 }, .childGap = S(7),
                    .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = ACOL((enabled && Clay_Hovered())
            ? (style == BTN_PRIMARY ? C_ACCENT_HI : style == BTN_DANGER ? g_theme.dangerHi : style == BTN_SECONDARY ? g_theme.btnSecondaryHover : C_HOVER)
            : bg),
        .cornerRadius = CLAY_CORNER_RADIUS(SF(7)),
        .border = { .color = border, .width = { (uint16_t)(border.a > 0), (uint16_t)(border.a > 0), (uint16_t)(border.a > 0), (uint16_t)(border.a > 0), 0 } },
    }) {
        if (enabled && Clay_Hovered()) {
            U.cursor = MOUSE_CURSOR_POINTING_HAND;
            if (U.in->mousePressed) clicked = true;
        }
        if (icon != ICON_NONE) Icon(icon, fg, SF(16));
        if (label && label[0]) CLAY_TEXT(STR(label), T(FONT_MEDIUM, fg));
    }
    return clicked;
}

// Toolbar icon buttons get stable ids "Tool" (pane * 100 + icon) so scripted tests can
// target them by name; other icon buttons are numbered in order of appearance.
static int g_toolPane = -1;
static uint32_t g_iconSeq;

static bool IconButton(IconId icon, const char *tooltip, bool enabled, bool toggled) {
    bool clicked = false;
    Clay_Color fg = enabled ? (toggled ? C_ACCENT : g_theme.icon) : g_theme.iconDisabled;
    Clay_ElementId id = g_toolPane >= 0 ? CLAY_IDI("Tool", (uint32_t)(g_toolPane * 100 + (int)icon))
                                        : CLAY_IDI("IconBtn", g_iconSeq++);
    CLAY(id, {
        .layout = { .sizing = { CLAY_SIZING_FIXED(SF(30)), CLAY_SIZING_FIXED(SF(30)) },
                    .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = ACOL((enabled && Clay_Hovered()) ? C_PANEL3 : (toggled ? g_theme.accentSoft : C_TRANSPARENT)),
        .cornerRadius = CLAY_CORNER_RADIUS(SF(7)),
    }) {
        if (Clay_Hovered()) {
            note_tooltip(tooltip);
            if (enabled) {
                U.cursor = MOUSE_CURSOR_POINTING_HAND;
                if (U.in->mousePressed) clicked = true;
            }
        }
        Icon(icon, (enabled && Clay_Hovered()) ? C_TEXT : fg, SF(17));
    }
    return clicked;
}

// The box of a check box: fills with the accent colour and the tick fades in.
static void CheckBoxSquare(bool value) {
    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(18)), CLAY_SIZING_FIXED(SF(18)) },
                               .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ACOL(value ? C_ACCENT : C_PANEL),
                   .cornerRadius = CLAY_CORNER_RADIUS(SF(4)),
                   .border = { .color = ACOL_BORDER(value ? C_ACCENT : C_TEXT_MUTE), .width = CLAY_BORDER_OUTSIDE(1) } }) {
        Clay_Color tick = C_ACCENT_TXT;
        if (!value) tick.a = 0;
        tick = anim_color_k(0x7F4A7C15u, tick);   // keyed by the box (the open element)
        if (tick.a > 1) Icon(ICON_CHECK, tick, SF(14));
    }
}

static bool Checkbox(bool value, const char *label, const char *hint) {
    bool clicked = false;
    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(8), S(8), S(7), S(7) }, .childGap = S(10),
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ACOL(Clay_Hovered() ? C_HOVER : C_TRANSPARENT),
                   .cornerRadius = CLAY_CORNER_RADIUS(SF(7)) }) {
        if (Clay_Hovered()) { U.cursor = MOUSE_CURSOR_POINTING_HAND; if (U.in->mousePressed) clicked = true; }
        CheckBoxSquare(value);
        CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = S(2), .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
            CLAY_TEXT(STR(label), T(FONT_BODY, C_TEXT));
            if (hint) CLAY_TEXT(STR(hint), TW(FONT_SMALL, C_TEXT_MUTE));
        }
    }
    return clicked;
}

static void ProgressBar(double frac, Clay_Color color, float height) {
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height) } },
                   .backgroundColor = C_PANEL3, .cornerRadius = CLAY_CORNER_RADIUS(height / 2) }) {
        if (frac > 0.002) {
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_PERCENT((float)frac), CLAY_SIZING_GROW(0) } },
                           .backgroundColor = color, .cornerRadius = CLAY_CORNER_RADIUS(height / 2) }) {}
        }
    }
}

static void Badge(const char *text, Clay_Color fg, Clay_Color bg) {
    CLAY_AUTO_ID({ .layout = { .padding = { S(7), S(7), S(2), S(3) } }, .backgroundColor = bg, .cornerRadius = CLAY_CORNER_RADIUS(SF(9)) }) {
        CLAY_TEXT(STR(text), T(FONT_SMALL, fg));
    }
}

// Text field ------------------------------------------------------------------
static void tf_set(TextField *tf, const char *s) {
    str_copy(tf->buf, sizeof(tf->buf), s);
    tf->cursor = (int)strlen(tf->buf);
    tf->selAll = false;
}

static void tf_set_selected(TextField *tf, const char *s) {
    tf_set(tf, s);
    tf->selAll = tf->buf[0] != 0;
}

static int utf8_encode(int cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) { out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (char)(0x80 | (cp & 0x3F)); return 3; }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static void tf_insert(TextField *tf, const char *s) {
    size_t len = strlen(tf->buf), n = strlen(s);
    if (len + n + 1 >= sizeof(tf->buf)) return;
    memmove(tf->buf + tf->cursor + n, tf->buf + tf->cursor, len - (size_t)tf->cursor + 1);
    memcpy(tf->buf + tf->cursor, s, n);
    tf->cursor += (int)n;
}

static void tf_handle(TextField *tf, const UiInput *in) {
    if (tf->selAll) {
        bool replaces = in->charCount > 0 || (in->ctrl && in->kV);
        bool erases = in->kBackspace || in->kDelete;
        if (replaces || erases) {
            tf->buf[0] = 0;
            tf->cursor = 0;
            tf->selAll = false;
            if (erases) return;
        } else if (in->kLeft || in->kHome) {
            tf->selAll = false; tf->cursor = 0; return;
        } else if (in->kRight || in->kEnd) {
            tf->selAll = false; tf->cursor = (int)strlen(tf->buf); return;
        }
    }
    for (int i = 0; i < in->charCount; i++) {
        int cp = in->chars[i];
        if (cp < 32 || cp == 127) continue;
        char enc[5] = { 0 };
        utf8_encode(cp, enc);
        tf_insert(tf, enc);
    }
    int len = (int)strlen(tf->buf);
    if (in->kBackspace && tf->cursor > 0) {
        int start = tf->cursor - 1;
        while (start > 0 && ((unsigned char)tf->buf[start] & 0xC0) == 0x80) start--;
        memmove(tf->buf + start, tf->buf + tf->cursor, (size_t)(len - tf->cursor + 1));
        tf->cursor = start;
    }
    if (in->kDelete && tf->cursor < len) {
        int end = tf->cursor + 1;
        while (end < len && ((unsigned char)tf->buf[end] & 0xC0) == 0x80) end++;
        memmove(tf->buf + tf->cursor, tf->buf + end, (size_t)(len - end + 1));
    }
    if (in->kLeft && tf->cursor > 0) {
        tf->cursor--;
        while (tf->cursor > 0 && ((unsigned char)tf->buf[tf->cursor] & 0xC0) == 0x80) tf->cursor--;
    }
    if (in->kRight && tf->cursor < len) {
        tf->cursor++;
        while (tf->cursor < len && ((unsigned char)tf->buf[tf->cursor] & 0xC0) == 0x80) tf->cursor++;
    }
    if (in->kHome) tf->cursor = 0;
    if (in->kEnd) tf->cursor = (int)strlen(tf->buf);
    if (in->ctrl && in->kV) {
        const char *clip = GetClipboardText();
        if (clip) {
            char tmp[PLAT_PATH_MAX];
            str_copy(tmp, sizeof(tmp), clip);
            for (char *p = tmp; *p; p++) if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
            str_trim(tmp);
            tf_insert(tf, tmp);
        }
    }
    if (in->ctrl && in->kA) { tf->cursor = (int)strlen(tf->buf); tf->selAll = tf->buf[0] != 0; }
}

// Floating layer the text field is drawn in: the caret of right-to-left text floats
// just above it (modals are zIndex 91).
static int16_t g_tfLayer;
// Hint shown in an empty text field (set around a tf_render call).
static const char *g_tfPlaceholder;
// Menu items drawn so far this frame (gives them stable ids).
static uint32_t g_menuItemSeq;

static void tf_render(TextField *tf, bool focused, float height) {
    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height) }, .padding = { S(10), S(10), 0, 0 },
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = C_BG, .cornerRadius = CLAY_CORNER_RADIUS(SF(7)),
                   .border = { .color = focused ? C_ACCENT : C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
                   .clip = { .horizontal = true } }) {
        if (Clay_Hovered()) U.cursor = MOUSE_CURSOR_IBEAM;
        int len = (int)strlen(tf->buf);
        if (tf->selAll && len > 0) {
            CLAY_AUTO_ID({ .layout = { .padding = { S(2), S(2), S(1), S(1) } }, .backgroundColor = g_theme.accentStrong, .cornerRadius = CLAY_CORNER_RADIUS(SF(3)) }) {
                CLAY_TEXT(STR(tf->buf), T(FONT_BODY, C_TEXT));
            }
            bool blink = fmod(U.time, 1.0) < 0.6;
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(2)), CLAY_SIZING_FIXED(SF(17)) } },
                           .backgroundColor = (focused && blink) ? C_ACCENT : C_TRANSPARENT }) {}
        } else if (renderer_text_is_complex(tf->buf, len) || i18n_rtl()) {
            // Arabic / Hebrew: drawn in one piece (splitting at the caret would break
            // the letter joining and the right-to-left order); the caret floats at its
            // visual position. Also used when the whole interface is mirrored, where
            // split pieces would swap places.
            if (len == 0 && g_tfPlaceholder) CLAY_TEXT(STR(g_tfPlaceholder), T(FONT_BODY, C_TEXT_MUTE));
            else CLAY_TEXT(STR(tf->buf), T(FONT_BODY, C_TEXT));
            float size = (float)renderer_font_size(FONT_BODY);
            float cx = renderer_caret_x(FONT_BODY, size, tf->buf, len, tf->cursor);
            if (i18n_rtl()) cx = renderer_text_width(FONT_BODY, size, tf->buf, len) - cx;   // mirrored back when drawn
            bool blink = fmod(U.time, 1.0) < 0.6;
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(2)), CLAY_SIZING_FIXED(SF(17)) } },
                           .backgroundColor = (focused && blink) ? C_ACCENT : C_TRANSPARENT,
                           .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .attachPoints = { CLAY_ATTACH_POINT_LEFT_CENTER, CLAY_ATTACH_POINT_LEFT_CENTER },
                                         .offset = { SF(10) + roundf(cx) - SF(1), 0 }, .zIndex = (int16_t)(g_tfLayer + 1),
                                         .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT } }) {}
        } else {
            if (tf->cursor > 0) CLAY_TEXT(STRN(tf->buf, tf->cursor), T(FONT_BODY, C_TEXT));
            bool blink = fmod(U.time, 1.0) < 0.6;
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(2)), CLAY_SIZING_FIXED(SF(17)) } },
                           .backgroundColor = (focused && blink) ? C_ACCENT : C_TRANSPARENT }) {}
            if (tf->cursor < len) CLAY_TEXT(STRN(tf->buf + tf->cursor, len - tf->cursor), T(FONT_BODY, C_TEXT));
            if (len == 0 && g_tfPlaceholder) {
                CLAY_AUTO_ID({ .layout = { .padding = { S(4), 0, 0, 0 } } }) { CLAY_TEXT(STR(g_tfPlaceholder), T(FONT_BODY, C_TEXT_MUTE)); }
            }
        }
    }
}

// Scrollbar ---------------------------------------------------------------------
static struct { uint32_t id; float grab; bool active; } g_sb;

// Draws a scrollbar over the right edge of the scroll container `id` (declare it
// after the container). The thumb can be dragged.
static void Scrollbar(Clay_ElementId id) {
    Clay_ScrollContainerData sd = Clay_GetScrollContainerData(id);
    Clay_ElementData ed = Clay_GetElementData(id);
    if (!sd.found || !ed.found) return;
    float viewH = sd.scrollContainerDimensions.height, contentH = sd.contentDimensions.height;
    if (contentH <= viewH + 1) { if (g_sb.id == id.id) g_sb.active = false; return; }
    float maxScroll = contentH - viewH;
    float track = viewH - SF(8);
    float thumbH = fmaxf(SF(28), track * viewH / contentH);
    float scroll = fminf(fmaxf(-sd.scrollPosition->y, 0), maxScroll);
    float thumbY = SF(4) + (track - thumbH) * (scroll / maxScroll);
    bool dragging = g_sb.active && g_sb.id == id.id;

    if (dragging) {
        if (!U.in->mouseDown) g_sb.active = false;
        else {
            float y = U.in->mouseY - ed.boundingBox.y - SF(4) - g_sb.grab;
            float frac = fminf(fmaxf(y / (track - thumbH), 0), 1);
            sd.scrollPosition->y = -frac * maxScroll;
        }
    }
    CLAY_AUTO_ID({
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_FIXED(SF(12)), CLAY_SIZING_FIXED(viewH) }, .padding = { S(3), S(3), 0, 0 } },
        .floating = { .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = id.id,
                      .attachPoints = { CLAY_ATTACH_POINT_RIGHT_TOP, CLAY_ATTACH_POINT_RIGHT_TOP }, .zIndex = 5 },
    }) {
        bool hot = Clay_Hovered() || dragging;
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(thumbY) } } }) {}
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(thumbH) } },
                       .backgroundColor = hot ? g_theme.scrollThumbHot : g_theme.scrollThumb,
                       .cornerRadius = CLAY_CORNER_RADIUS(SF(3)) }) {
            if (Clay_Hovered() && U.in->mousePressed) {
                g_sb.id = id.id;
                g_sb.active = true;
                g_sb.grab = U.in->mouseY - (ed.boundingBox.y + thumbY);
            }
        }
        // click on the track pages up / down
        if (Clay_Hovered() && U.in->mousePressed && !g_sb.active) {
            float my = U.in->mouseY - ed.boundingBox.y;
            float ns = scroll + (my < thumbY ? -viewH : viewH) * 0.9f;
            sd.scrollPosition->y = -fminf(fmaxf(ns, 0), maxScroll);
        }
    }
}

// Smooth scrolling ------------------------------------------------------------
// The wheel is not handed to Clay (which jumps a fixed step per notch). Each
// scroll container instead eases towards a target offset; positions are written
// in whole pixels so text and backgrounds move together without shimmering.
// Anything else that moves a container (scrollbar drag, keyboard, a new folder)
// is detected and simply becomes the new resting point.
#define SMOOTH_MAX 8
static struct SmoothScroll {
    uint32_t id;
    float    exact;      // animated position (fractional)
    float    target;
    float    written;    // last value stored in Clay's scroll position
    bool     animating;
} g_ss[SMOOTH_MAX];

static struct SmoothScroll *smooth_get(uint32_t id) {
    for (int i = 0; i < SMOOTH_MAX; i++) if (g_ss[i].id == id) return &g_ss[i];
    for (int i = 0; i < SMOOTH_MAX; i++) if (g_ss[i].id == 0) { memset(&g_ss[i], 0, sizeof(g_ss[i])); g_ss[i].id = id; return &g_ss[i]; }
    return NULL;
}

static bool smooth_scrolling(void) {
    for (int i = 0; i < SMOOTH_MAX; i++) if (g_ss[i].id && g_ss[i].animating) return true;
    return false;
}

static void smooth_scroll_update(const UiInput *in, bool acceptWheel) {
    const Clay_ElementId ids[] = { CLAY_IDI("PaneList", 0), CLAY_IDI("PaneList", 1), CLAY_ID("TransferList"),
                                   CLAY_ID("InstallList"), CLAY_ID("SettingsPage"), CLAY_ID("AppsList"), CLAY_ID("SetupBody") };
    const int setupBody = (int)ARRAY_COUNT(ids) - 1;
    // the innermost hovered container takes the wheel (the transfer list sits below the panes);
    // only the setup helper's page scrolls while it is open
    int wheelTarget = -1;
    if (U.modal == MODAL_SETUP) {
        if (in->wheelY != 0 && Clay_PointerOver(ids[setupBody])) wheelTarget = setupBody;
    } else if (acceptWheel && in->wheelY != 0) {
        for (int i = 0; i < setupBody; i++) if (Clay_PointerOver(ids[i])) wheelTarget = i;
    }
    float k = 1.0f - expf(-fmaxf(in->dt, 0.001f) * 18.0f);    // ~95% of the way in 170 ms, frame-rate independent
    if (!anim_on()) k = 1.0f;                                   // animations off: jump straight there
    for (int i = 0; i < (int)ARRAY_COUNT(ids); i++) {
        Clay_ScrollContainerData sd = Clay_GetScrollContainerData(ids[i]);
        if (!sd.found || !sd.scrollPosition) continue;
        struct SmoothScroll *ss = smooth_get(ids[i].id);
        if (!ss) continue;
        float pos = sd.scrollPosition->y;
        if (!ss->animating || fabsf(pos - ss->written) > 0.5f) {   // moved by something else: rest there
            ss->exact = ss->target = ss->written = pos;
            ss->animating = false;
        }
        if (i == wheelTarget) {
            float maxScroll = fmaxf(0, sd.contentDimensions.height - sd.scrollContainerDimensions.height);
            ss->target += in->wheelY * SF(60);
            ss->target = fminf(0, fmaxf(-maxScroll, ss->target));
            ss->animating = fabsf(ss->target - ss->exact) > 0.25f;
        }
        if (!ss->animating) continue;
        ss->exact += (ss->target - ss->exact) * k;
        if (fabsf(ss->target - ss->exact) < 0.5f) { ss->exact = ss->target; ss->animating = false; }
        ss->written = roundf(ss->exact);
        sd.scrollPosition->y = ss->written;
    }
}

// ---------------------------------------------------------------------------
// Panes: data
// ---------------------------------------------------------------------------
static void pane_select_only(Pane *p, int row);
static Pane *P_local(void)  { return &U.panes[PANE_LOCAL]; }
static Pane *P_remote(void) { return &U.panes[PANE_REMOTE]; }

static void pane_free_items(Pane *p) {
    for (int i = 0; i < p->count; i++) free(p->items[i].name);
    free(p->items);
    p->items = NULL;
    p->count = 0;
    p->visCount = 0;
}

static int item_cmp(const void *a, const void *b) {
    const FileItem *x = (const FileItem *)a, *y = (const FileItem *)b;
    if (x->isDir != y->isDir) return x->isDir ? -1 : 1;
    return str_cmp_natural_ci(x->name, y->name);
}

static void pane_rebuild_visible(Pane *p) {
    if (p->visCap < p->count) {
        p->visCap = p->count + 64;
        p->vis = (int *)realloc(p->vis, sizeof(int) * (size_t)p->visCap);
    }
    p->visCount = 0;
    for (int i = 0; i < p->count; i++) {
        if (!U.showHidden && p->items[i].name[0] == '.') { p->items[i].selected = false; continue; }
        p->vis[p->visCount++] = i;
    }
    if (p->cursor >= p->visCount) p->cursor = p->visCount - 1;
    if (p->anchor >= p->visCount) p->anchor = p->visCount - 1;
}

// Replaces the items; optionally keeps the selection (matched by name).
static void pane_set_items(Pane *p, FileItem *items, int count, bool keepSelection) {
    if (keepSelection) {
        for (int i = 0; i < count; i++) {
            for (int j = 0; j < p->count; j++) {
                if (p->items[j].selected && !strcmp(p->items[j].name, items[i].name)) { items[i].selected = true; break; }
            }
        }
    }
    pane_free_items(p);
    p->items = items;
    p->count = count;
    qsort(p->items, (size_t)p->count, sizeof(FileItem), item_cmp);
    if (!keepSelection) { p->cursor = -1; p->anchor = -1; }
    pane_rebuild_visible(p);
    if (p->selectName[0]) {
        for (int v = 0; v < p->visCount; v++) {
            if (!strcmp(p->items[p->vis[v]].name, p->selectName)) { pane_select_only(p, v); p->scrollToCursor = true; break; }
        }
        p->selectName[0] = 0;
    }
}

// History -------------------------------------------------------------------------
static void hist_push(char **stack, int *count, const char *path) {
    if (*count > 0 && !strcmp(stack[*count - 1], path)) return;
    if (*count == PANE_HISTORY_MAX) {   // drop the oldest
        free(stack[0]);
        memmove(stack, stack + 1, sizeof(char *) * (PANE_HISTORY_MAX - 1));
        (*count)--;
    }
    size_t n = strlen(path) + 1;
    stack[*count] = (char *)malloc(n);
    if (!stack[*count]) return;
    memcpy(stack[*count], path, n);
    (*count)++;
}

static void hist_pop(char **stack, int *count) {
    if (*count > 0) free(stack[--(*count)]);
}

static void pane_history_clear(Pane *p) {
    while (p->backCount) hist_pop(p->back, &p->backCount);
    while (p->fwdCount) hist_pop(p->fwd, &p->fwdCount);
    p->histMove = 0;
}

// The pane moved from `from` to its current path.
static void pane_history_moved(Pane *p, const char *from) {
    if (p->histMove < 0) {
        hist_pop(p->back, &p->backCount);
        hist_push(p->fwd, &p->fwdCount, from);
    } else if (p->histMove > 0) {
        hist_pop(p->fwd, &p->fwdCount);
        hist_push(p->back, &p->backCount, from);
    } else {
        hist_push(p->back, &p->backCount, from);
        while (p->fwdCount) hist_pop(p->fwd, &p->fwdCount);
    }
    p->histMove = 0;
}

// A back / forward target could not be opened (deleted, phone unplugged): forget it
// so the button does not keep pointing at it.
static void pane_history_failed(Pane *p) {
    if (p->histMove < 0) hist_pop(p->back, &p->backCount);
    else if (p->histMove > 0) hist_pop(p->fwd, &p->fwdCount);
    p->histMove = 0;
}

static void pane_load_local(Pane *p, const char *path, bool keepSelection) {
    PlatDirEntry *entries = NULL;
    int n = plat_list_dir(path, &entries);
    if (n < 0) {
        set_status(true, _("Cannot open folder: %s"), path[0] ? path : _("This PC"));
        if (!p->loaded) { str_copy(p->path, sizeof(p->path), plat_home_dir()); }
        pane_history_failed(p);
        return;
    }
    FileItem *items = (FileItem *)calloc((size_t)(n > 0 ? n : 1), sizeof(FileItem));
    for (int i = 0; i < n; i++) {
        items[i].name = entries[i].name;
        entries[i].name = NULL;
        items[i].isDir = entries[i].isDir;
        items[i].isLink = entries[i].isLink;
        items[i].size = entries[i].size;
        items[i].mtime = entries[i].mtime;
    }
    plat_free_dir_entries(entries, n);
    bool changed = strcmp(p->path, path) != 0;
    if (changed && p->loaded) pane_history_moved(p, p->path);
    else p->histMove = 0;
    str_copy(p->path, sizeof(p->path), path);
    pane_set_items(p, items, n, keepSelection && !changed);
    p->loaded = true;
    p->error[0] = 0;
    if (changed) p->scrollToTop = true;
}

static void pane_load_remote(Pane *p, const char *path, bool keepSelection) {
    if (!U.deviceReady) return;
    p->pendingRequest = core_request_list(U.serial, path);
    p->pendingKeepSel = keepSelection;
    p->loading = true;
}

static void pane_poll_remote(Pane *p) {
    if (!p->loading) return;
    ListResult r;
    if (!core_take_list_result(p->pendingRequest, &r)) return;
    p->loading = false;
    if (!r.ok) {
        if (!p->loaded) {
            str_copy(p->error, sizeof(p->error), r.error);
            str_copy(p->path, sizeof(p->path), r.path);
        }
        set_status(true, "%s", r.error);
        pane_history_failed(p);
        return;
    }
    FileItem *items = (FileItem *)calloc((size_t)(r.count > 0 ? r.count : 1), sizeof(FileItem));
    for (int i = 0; i < r.count; i++) {
        items[i].name = r.entries[i].name;
        r.entries[i].name = NULL;
        items[i].isDir = r.entries[i].isDir;
        items[i].isLink = r.entries[i].isLink;
        items[i].size = r.entries[i].size;
        items[i].mtime = r.entries[i].mtime;
    }
    adb_free_entries(r.entries, r.count);
    bool changed = strcmp(p->path, r.path) != 0;
    if (changed && p->loaded) pane_history_moved(p, p->path);
    else p->histMove = 0;
    str_copy(p->path, sizeof(p->path), r.path);
    pane_set_items(p, items, r.count, p->pendingKeepSel && !changed);
    p->loaded = true;
    p->error[0] = 0;
    if (changed) p->scrollToTop = true;
}

static void pane_navigate(Pane *p, const char *path) {
    str_copy(p->navPath, sizeof(p->navPath), path);
    p->navRequested = true;
    p->editingPath = false;
}

static void pane_refresh(Pane *p) { p->refreshRequested = true; }

static bool pane_can_go(const Pane *p, int dir) { return dir < 0 ? p->backCount > 0 : p->fwdCount > 0; }

// Back (dir -1) / forward (+1) through the folders this pane showed.
static void pane_go(Pane *p, int dir) {
    if (!pane_can_go(p, dir)) return;
    pane_navigate(p, dir < 0 ? p->back[p->backCount - 1] : p->fwd[p->fwdCount - 1]);
    p->histMove = dir;
}

static void pane_full_path(Pane *p, int itemIndex, char *out, size_t cap) {
    if (p->kind == PANE_LOCAL) path_join_local(out, cap, p->path, p->items[itemIndex].name);
    else path_join_remote(out, cap, p->path, p->items[itemIndex].name);
}

static int pane_selected_count(Pane *p, uint64_t *bytes) {
    int n = 0;
    uint64_t b = 0;
    for (int v = 0; v < p->visCount; v++) {
        FileItem *it = &p->items[p->vis[v]];
        if (it->selected) { n++; if (!it->isDir) b += it->size; }
    }
    if (bytes) *bytes = b;
    return n;
}

// Collects full paths of selected items (heap; free with free_path_list).
static char **pane_selected_paths(Pane *p, int *count) {
    int n = pane_selected_count(p, NULL);
    char **out = (char **)calloc((size_t)(n > 0 ? n : 1), sizeof(char *));
    int k = 0;
    for (int v = 0; v < p->visCount && k < n; v++) {
        int i = p->vis[v];
        if (!p->items[i].selected) continue;
        char full[PLAT_PATH_MAX];
        pane_full_path(p, i, full, sizeof(full));
        out[k] = (char *)malloc(strlen(full) + 1);
        strcpy(out[k], full);
        k++;
    }
    *count = k;
    return out;
}

static void free_path_list(char **paths, int count) {
    if (!paths) return;
    for (int i = 0; i < count; i++) free(paths[i]);
    free(paths);
}

static void pane_select_only(Pane *p, int row) {
    for (int i = 0; i < p->count; i++) p->items[i].selected = false;
    if (row >= 0 && row < p->visCount) p->items[p->vis[row]].selected = true;
    p->cursor = row;
    p->anchor = row;
}

static void pane_select_range(Pane *p, int a, int b, bool additive) {
    if (!additive) for (int i = 0; i < p->count; i++) p->items[i].selected = false;
    if (a > b) { int t = a; a = b; b = t; }
    for (int r = a; r <= b; r++) if (r >= 0 && r < p->visCount) p->items[p->vis[r]].selected = true;
}

static const char *remote_home(void) { return "/sdcard"; }

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
static bool require_device(void) {
    if (!U.serial[0]) { set_status(true, _("No device selected. Connect a phone with USB debugging enabled.")); return false; }
    if (!U.deviceReady) { set_status(true, _("The selected device is not ready (check the phone for the USB debugging prompt).")); return false; }
    return true;
}

static void act_upload_paths(char **paths, int count, const char *remoteDir) {
    if (!require_device() || count <= 0) return;
    core_add_push(U.serial, (const char *const *)paths, count, remoteDir);
    U.transfersCollapsed = false;
    set_status(false, _n("Uploading %d item to %s", "Uploading %d items to %s", count), count, remoteDir);
}

static void act_download_paths(char **paths, int count, const char *localDir) {
    if (!require_device() || count <= 0) return;
    if (!localDir[0]) { set_status(true, _("Choose a folder on the computer first (not the drive list).")); return; }
    core_add_pull(U.serial, (const char *const *)paths, count, localDir);
    U.transfersCollapsed = false;
    set_status(false, _n("Downloading %d item to %s", "Downloading %d items to %s", count), count, localDir);
}

static void act_install_paths(char **paths, int count) {
    if (!require_device()) return;
    int queued = 0, skipped = 0;
    for (int i = 0; i < count; i++) {
        if (install_is_package_file(paths[i])) { core_add_install(U.serial, paths[i], U.installFlags); queued++; }
        else skipped++;
    }
    if (queued && skipped) set_status(false, _n("Queued %d package for installation (non-APK files were ignored)", "Queued %d packages for installation (non-APK files were ignored)", queued), queued);
    else if (queued) set_status(false, _n("Queued %d package for installation", "Queued %d packages for installation", queued), queued);
    else set_status(true, _("Only .apk, .xapk, .apks and .apkm files can be installed."));
}

static void act_copy_to_other(int paneIdx) {
    Pane *p = &U.panes[paneIdx];
    int n = 0;
    char **paths = pane_selected_paths(p, &n);
    if (n == 0) { set_status(true, _("Select files first.")); free_path_list(paths, n); return; }
    if (paneIdx == PANE_LOCAL) act_upload_paths(paths, n, P_remote()->path);
    else act_download_paths(paths, n, P_local()->path);
    free_path_list(paths, n);
}

static void open_input_modal(InputPurpose purpose, const char *title, const char *message, const char *initial, const char *ok) {
    U.modal = MODAL_INPUT;
    U.inputPurpose = purpose;
    str_copy(U.modalTitle, sizeof(U.modalTitle), title);
    str_copy(U.modalMessage, sizeof(U.modalMessage), message ? message : "");
    str_copy(U.modalOk, sizeof(U.modalOk), ok);
    tf_set_selected(&U.modalField, initial ? initial : "");
    U.modalJustOpened = true;
    U.ctxOpen = false;
    U.deviceMenuOpen = false;
}

static void open_confirm_modal(ConfirmPurpose purpose, const char *title, const char *message, const char *ok, char **paths, int count) {
    U.modal = MODAL_CONFIRM;
    U.confirmPurpose = purpose;
    str_copy(U.modalTitle, sizeof(U.modalTitle), title);
    str_copy(U.modalMessage, sizeof(U.modalMessage), message);
    str_copy(U.modalOk, sizeof(U.modalOk), ok);
    free_path_list(U.confirmPaths, U.confirmCount);
    U.confirmPaths = paths;
    U.confirmCount = count;
    U.modalJustOpened = true;
    U.ctxOpen = false;
    U.deviceMenuOpen = false;
}

static void open_conflict_modal(const TaskView *t) {
    U.modal = MODAL_CONFLICT;
    U.conflict = *t;
    U.conflictAll = false;
    tf_set_selected(&U.modalField, t->conflictSuggest[0] ? t->conflictSuggest : t->conflictName);
    U.modalJustOpened = true;
    U.ctxOpen = false;
    U.deviceMenuOpen = false;
}

static void answer_conflict(ConflictChoice choice) {
    char name[256];
    str_copy(name, sizeof(name), U.modalField.buf);
    str_trim(name);
    if (choice == CONFLICT_RENAME) {
        if (!is_valid_filename(name)) { set_status(true, _("Invalid name.")); return; }
        if (!strcmp(name, U.conflict.conflictName)) { set_status(true, _("That name is taken - type a different one.")); return; }
    }
    core_resolve_conflict(U.conflict.id, choice, name, U.conflictAll);
    U.modal = MODAL_NONE;
}

// Opens the name-clash dialog for the first transfer that is waiting for one, and
// closes it when its transfer stopped waiting (cancelled from elsewhere).
static void update_conflicts(void) {
    if (U.modal == MODAL_CONFLICT) {
        bool waiting = false;
        for (int i = 0; i < U.taskCount; i++) if (U.tasks[i].id == U.conflict.id && U.tasks[i].conflict) waiting = true;
        if (!waiting) U.modal = MODAL_NONE;
        return;
    }
    if (U.modal != MODAL_NONE || U.drag.active) return;
    for (int i = 0; i < U.taskCount; i++) {
        if (U.tasks[i].conflict) { open_conflict_modal(&U.tasks[i]); return; }
    }
}

static void close_modal(void) {
    U.modal = MODAL_NONE;
    free_path_list(U.confirmPaths, U.confirmCount);
    U.confirmPaths = NULL;
    U.confirmCount = 0;
}

static void act_new_folder(int paneIdx) {
    if (paneIdx == PANE_REMOTE) {
        if (!require_device()) return;
        open_input_modal(INPUT_NEW_FOLDER_REMOTE, _("New folder on phone"), P_remote()->path, _("New folder"), _("Create"));
    } else {
        if (!P_local()->path[0]) { set_status(true, _("Open a drive first.")); return; }
        open_input_modal(INPUT_NEW_FOLDER_LOCAL, _("New folder on computer"), P_local()->path, _("New folder"), _("Create"));
    }
}

static void act_rename_remote(void) {
    Pane *p = P_remote();
    if (!require_device()) return;
    if (pane_selected_count(p, NULL) != 1) { set_status(true, _("Select exactly one item to rename.")); return; }
    for (int v = 0; v < p->visCount; v++) {
        int i = p->vis[v];
        if (!p->items[i].selected) continue;
        pane_full_path(p, i, U.renameFrom, sizeof(U.renameFrom));
        open_input_modal(INPUT_RENAME_REMOTE, _("Rename"), U.renameFrom, p->items[i].name, _("Rename"));
        break;
    }
}

static void act_delete_remote(void) {
    Pane *p = P_remote();
    if (!require_device()) return;
    int n = 0;
    char **paths = pane_selected_paths(p, &n);
    if (n == 0) { free_path_list(paths, n); set_status(true, _("Select files to delete.")); return; }
    char msg[1024];
    if (n == 1) snprintf(msg, sizeof(msg), _("Permanently delete \"%s\" from the phone? This cannot be undone."), path_basename(paths[0]));
    else snprintf(msg, sizeof(msg), _n("Permanently delete %d item from the phone? This cannot be undone.", "Permanently delete %d items from the phone? This cannot be undone.", n), n);
    open_confirm_modal(CONFIRM_DELETE_REMOTE, _("Delete from phone"), msg, _("Delete"), paths, n);
}

// ---- Deleting computer files -----------------------------------------------
// Del moves the selection to the Trash / Recycle Bin, Shift+Del deletes it
// permanently. Both ask first and run on a worker thread (big folders take time).
typedef struct LocalDeleteJob {
    char     **paths;
    int        count;
    bool       permanent;
    PlatMutex *mu;
    bool       done;
    int        ok, failed;
    char       firstFail[256];
    char       err[256];
} LocalDeleteJob;
static LocalDeleteJob *g_localDel;

static void local_delete_worker(void *arg) {
    LocalDeleteJob *j = (LocalDeleteJob *)arg;
    int ok = 0, failed = 0;
    char firstFail[256] = "", err[256] = "";
    for (int i = 0; i < j->count; i++) {
        char e[256] = "";
        bool done;
        if (j->permanent) {
            done = plat_remove_tree(j->paths[i]) && !plat_exists(j->paths[i]);
            if (!done) snprintf(e, sizeof(e), _("it is in use or you lack permission"));
        } else {
            done = plat_trash(j->paths[i], e, sizeof(e));
        }
        if (done) ok++;
        else {
            if (!failed) { str_copy(firstFail, sizeof(firstFail), path_basename(j->paths[i])); str_copy(err, sizeof(err), e); }
            failed++;
        }
    }
    plat_mutex_lock(j->mu);
    j->ok = ok;
    j->failed = failed;
    str_copy(j->firstFail, sizeof(j->firstFail), firstFail);
    str_copy(j->err, sizeof(j->err), err);
    j->done = true;
    plat_mutex_unlock(j->mu);
}

static void local_delete_start(char **paths, int count, bool permanent) {
    LocalDeleteJob *j = (LocalDeleteJob *)calloc(1, sizeof(LocalDeleteJob));
    if (!j) return;
    j->paths = paths;
    j->count = count;
    j->permanent = permanent;
    j->mu = plat_mutex_create();
    g_localDel = j;
    set_status(false, permanent ? _n("Deleting %d item...", "Deleting %d items...", count)
                                 : TRASHS(_n("Moving %d item to the Recycle Bin...", "Moving %d items to the Recycle Bin...", count),
                                          _n("Moving %d item to the Trash...", "Moving %d items to the Trash...", count)), count);
    if (!plat_thread_start(local_delete_worker, j)) local_delete_worker(j);
}

// Once per frame: reports a finished job and refreshes the computer pane.
static void local_delete_poll(void) {
    LocalDeleteJob *j = g_localDel;
    if (!j) return;
    plat_mutex_lock(j->mu);
    bool done = j->done;
    plat_mutex_unlock(j->mu);
    if (!done) return;
    char more[48] = "";
    if (j->failed > 1) snprintf(more, sizeof(more), _n(" and %d more", " and %d more", j->failed - 1), j->failed - 1);
    if (j->failed == 0) {
        if (j->permanent) set_status(false, _n("Deleted %d item", "Deleted %d items", j->ok), j->ok);
        else set_status(false, TRASHS(_n("Moved %d item to the Recycle Bin", "Moved %d items to the Recycle Bin", j->ok),
                                      _n("Moved %d item to the Trash", "Moved %d items to the Trash", j->ok)), j->ok);
    } else if (j->permanent) {
        set_status(true, _("Could not delete \"%s\"%s: %s"), j->firstFail,
                   more, j->err);
    } else {
        set_status(true, TRASHS(_("Could not move \"%s\"%s to the Recycle Bin: %s. Shift+Delete deletes permanently."),
                               _("Could not move \"%s\"%s to the Trash: %s. Shift+Delete deletes permanently.")), j->firstFail,
                   more, j->err);
    }
    pane_refresh(P_local());
    free_path_list(j->paths, j->count);
    plat_mutex_destroy(j->mu);
    free(j);
    g_localDel = NULL;
}

static void act_delete_local(bool permanent) {
    Pane *p = P_local();
    if (g_localDel) { set_status(true, _("Still deleting the previous items...")); return; }
    if (plat_is_root_path(p->path)) { set_status(true, _("Drives cannot be deleted.")); return; }
    int n = 0;
    char **paths = pane_selected_paths(p, &n);
    if (n == 0) { free_path_list(paths, n); set_status(true, _("Select files to delete.")); return; }
    char msg[1024];
    if (permanent) {
        if (n == 1) snprintf(msg, sizeof(msg), TRASHS(_("Permanently delete \"%s\" from this computer? It does not go to the Recycle Bin and cannot be undone."),
                                                      _("Permanently delete \"%s\" from this computer? It does not go to the Trash and cannot be undone.")), path_basename(paths[0]));
        else snprintf(msg, sizeof(msg), TRASHS(_n("Permanently delete %d item from this computer? It does not go to the Recycle Bin and cannot be undone.",
                                                  "Permanently delete %d items from this computer? They do not go to the Recycle Bin and this cannot be undone.", n),
                                               _n("Permanently delete %d item from this computer? It does not go to the Trash and cannot be undone.",
                                                  "Permanently delete %d items from this computer? They do not go to the Trash and this cannot be undone.", n)), n);
        open_confirm_modal(CONFIRM_DELETE_LOCAL, _("Delete permanently"), msg, _("Delete"), paths, n);
    } else {
        if (n == 1) snprintf(msg, sizeof(msg), TRASHS(_("Move \"%s\" to the Recycle Bin? You can restore it from there."),
                                                      _("Move \"%s\" to the Trash? You can restore it from there.")), path_basename(paths[0]));
        else snprintf(msg, sizeof(msg), TRASHS(_n("Move %d item to the Recycle Bin? You can restore it from there.", "Move %d items to the Recycle Bin? You can restore them from there.", n),
                                               _n("Move %d item to the Trash? You can restore it from there.", "Move %d items to the Trash? You can restore them from there.", n)), n);
        const char *title = TRASHS(_("Move to Recycle Bin"), _("Move to Trash"));
        open_confirm_modal(CONFIRM_TRASH_LOCAL, title, msg, title, paths, n);
    }
}

// ---------------------------------------------------------------------------
// Opening files with the system's default app (photo viewer, video player,
// PDF reader, text editor, ...). Phone files are first copied into the temp
// folder with the same export task drag & drop uses, then opened from there.
// ---------------------------------------------------------------------------
static void settings_touch(void);

// Busy indicator (also used by the phone screen panel).
static void Spinner(float size, Clay_Color color) {
    SpinnerData *d = (SpinnerData *)arena_alloc(sizeof(SpinnerData));
    if (!d) return;
    d->kind = CUSTOM_SPINNER;
    d->time = anim_on() ? (float)U.time : 0.0f;   // a still arc when animations are off
    d->color = color;
    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size) } }, .custom = { .customData = d } }) {}
}

#define OPEN_MAX_PENDING 16
static struct { int task; char name[256]; } g_opening[OPEN_MAX_PENDING];
static int g_openingCount;

// Phone files opened with the default app live in their own folder, which is not
// removed on exit (the app may still be using the file): %TEMP%\ADBuddy-opened on
// Windows, ~/.cache/adbuddy/opened on Linux. Copies older than a week are cleared
// at startup.
static const char *opened_files_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
#if defined(_WIN32)
    char base[PLAT_PATH_MAX];
    if (!path_parent_local(base, sizeof(base), plat_app_temp_dir())) str_copy(base, sizeof(base), plat_app_temp_dir());
    path_join_local(dir, sizeof(dir), base, "ADBuddy-opened");
#else
    const char *xdg = getenv("XDG_CACHE_HOME");
    char base[PLAT_PATH_MAX];
    if (xdg && xdg[0] == '/') snprintf(base, sizeof(base), "%s/adbuddy", xdg);
    else snprintf(base, sizeof(base), "%s/.cache/adbuddy", plat_home_dir());
    path_join_local(dir, sizeof(dir), base, "opened");
#endif
    return dir;
}

static void opened_files_cleanup(void) {
    PlatDirEntry *e = NULL;
    int n = plat_list_dir(opened_files_dir(), &e);
    int64_t now = plat_unix_time();
    for (int i = 0; i < n; i++) {
        if (now - e[i].mtime < 7 * 24 * 3600) continue;
        char full[PLAT_PATH_MAX];
        path_join_local(full, sizeof(full), opened_files_dir(), e[i].name);
        plat_remove_tree(full);
    }
    plat_free_dir_entries(e, n);
}

static void open_remote_file(const char *remotePath) {
    if (!require_device()) return;
    if (g_openingCount >= OPEN_MAX_PENDING) { set_status(true, _("Still copying other files to open...")); return; }
    // a fresh sub-folder per open, so the file keeps its own name
    static unsigned seq;
    char dir[PLAT_PATH_MAX], sub[64];
    snprintf(sub, sizeof(sub), "%lld-%u", (long long)plat_unix_time(), ++seq);
    path_join_local(dir, sizeof(dir), opened_files_dir(), sub);
    int task = core_add_open_export(U.serial, remotePath, dir);
    if (task <= 0) { set_status(true, _("Could not copy %s from the phone."), path_basename(remotePath)); return; }
    g_opening[g_openingCount].task = task;
    str_copy(g_opening[g_openingCount].name, sizeof(g_opening[0].name), path_basename(remotePath));
    g_openingCount++;
    set_status(false, _("Opening %s..."), path_basename(remotePath));
}

// Once per frame: opens phone files whose copy has finished.
static void open_update(void) {
    for (int i = 0; i < g_openingCount; i++) {
        TaskView tv;
        bool known = core_get_task(g_opening[i].task, &tv);
        bool finished = !known || tv.state == TS_DONE || tv.state == TS_FAILED || tv.state == TS_CANCELLED;
        if (!finished) continue;
        if (known && tv.state == TS_DONE) {
            char **paths = NULL;
            int n = 0;
            if (core_take_export_paths(g_opening[i].task, &paths, &n) && n > 0) {
                plat_open_path(paths[0]);
                set_status(false, _("Opened %s with the default app"), g_opening[i].name);
            } else {
                set_status(true, _("Could not copy %s from the phone."), g_opening[i].name);
            }
            free_path_list(paths, n);
        } else if (known && tv.state == TS_FAILED) {
            set_status(true, _("Could not copy %s from the phone: %s"), g_opening[i].name, tv.message);
        }
        g_opening[i] = g_opening[--g_openingCount];
        i--;
    }
}

static void act_open_row(int paneIdx, int row) {
    Pane *p = &U.panes[paneIdx];
    if (row < 0 || row >= p->visCount) return;
    FileItem *it = &p->items[p->vis[row]];
    char full[PLAT_PATH_MAX];
    pane_full_path(p, p->vis[row], full, sizeof(full));
    if (it->isDir) { pane_navigate(p, full); return; }
    if (paneIdx == PANE_LOCAL) {
        if (install_is_package_file(full)) {
            char *paths[1] = { full };
            act_install_paths(paths, 1);
        } else {
            plat_open_path(full);
            set_status(false, _("Opened %s with the default app"), it->name);
        }
    } else {
        open_remote_file(full);
    }
}

static void act_up(int paneIdx) {
    Pane *p = &U.panes[paneIdx];
    char parent[PLAT_PATH_MAX];
    bool ok = paneIdx == PANE_LOCAL ? path_parent_local(parent, sizeof(parent), p->path)
                                    : path_parent_remote(parent, sizeof(parent), p->path);
    if (ok) pane_navigate(p, parent);
}

static void submit_modal(void) {
    if (U.modal == MODAL_CONFIRM) {
        if (U.confirmPurpose == CONFIRM_DELETE_REMOTE && require_device()) {
            core_request_delete(U.serial, (const char *const *)U.confirmPaths, U.confirmCount);
            set_status(false, _n("Deleting %d item...", "Deleting %d items...", U.confirmCount), U.confirmCount);
        } else if ((U.confirmPurpose == CONFIRM_TRASH_LOCAL || U.confirmPurpose == CONFIRM_DELETE_LOCAL) && !g_localDel) {
            // the job takes over the path list
            local_delete_start(U.confirmPaths, U.confirmCount, U.confirmPurpose == CONFIRM_DELETE_LOCAL);
            U.confirmPaths = NULL;
            U.confirmCount = 0;
        } else if ((U.confirmPurpose == CONFIRM_UNINSTALL_APP || U.confirmPurpose == CONFIRM_UNINSTALL_SYSTEM_APP ||
                    U.confirmPurpose == CONFIRM_DISABLE_APP) && require_device()) {
            AppAction a = U.confirmPurpose == CONFIRM_UNINSTALL_APP ? APP_UNINSTALL
                        : U.confirmPurpose == CONFIRM_UNINSTALL_SYSTEM_APP ? APP_UNINSTALL_SYSTEM : APP_DISABLE;
            apps_action(U.serial, U.confirmPkg, U.confirmPkgName, a, NULL);
            set_status(false, a == APP_DISABLE ? _("Disabling %s...") : _("Uninstalling %s..."), U.confirmPkgName);
        }
        close_modal();
        return;
    }
    char value[PLAT_PATH_MAX];
    str_copy(value, sizeof(value), U.modalField.buf);
    str_trim(value);
    switch (U.inputPurpose) {
    case INPUT_NEW_FOLDER_REMOTE:
    case INPUT_NEW_FOLDER_LOCAL:
    case INPUT_RENAME_REMOTE:
        if (!is_valid_filename(value)) { set_status(true, _("Invalid name.")); return; }
        break;
    default: break;
    }
    switch (U.inputPurpose) {
    case INPUT_NEW_FOLDER_REMOTE: {
        char full[PLAT_PATH_MAX];
        path_join_remote(full, sizeof(full), P_remote()->path, value);
        if (require_device()) { core_request_mkdir(U.serial, full); str_copy(P_remote()->selectName, sizeof(P_remote()->selectName), value); }
    } break;
    case INPUT_NEW_FOLDER_LOCAL: {
        char full[PLAT_PATH_MAX];
        path_join_local(full, sizeof(full), P_local()->path, value);
        if (plat_mkdir(full)) { set_status(false, _("Created folder %s"), value); str_copy(P_local()->selectName, sizeof(P_local()->selectName), value); pane_refresh(P_local()); }
        else set_status(true, _("Could not create folder %s"), full);
    } break;
    case INPUT_RENAME_REMOTE: {
        char parent[PLAT_PATH_MAX], dest[PLAT_PATH_MAX];
        if (!path_parent_remote(parent, sizeof(parent), U.renameFrom)) str_copy(parent, sizeof(parent), "/");
        path_join_remote(dest, sizeof(dest), parent, value);
        if (strcmp(dest, U.renameFrom) != 0 && require_device()) {
            core_request_rename(U.serial, U.renameFrom, dest);
            str_copy(P_remote()->selectName, sizeof(P_remote()->selectName), value);
        }
    } break;
    case INPUT_ADB_PATH:
        if (!plat_exists(value)) { set_status(true, _("File not found: %s"), value); return; }
        core_set_adb_path(value);
        str_copy(g_settings.adbPath, sizeof(g_settings.adbPath), value);
        U.settingsDirty = true;
        U.settingsChangedAt = U.time;
        set_status(false, _("Using adb at %s"), value);
        break;
    case INPUT_INSTALL_PATH: {
        // allow surrounding quotes from "copy as path"
        size_t n = strlen(value);
        if (n >= 2 && value[0] == '"' && value[n - 1] == '"') { memmove(value, value + 1, n - 2); value[n - 2] = 0; }
        if (!plat_exists(value)) { set_status(true, _("File not found: %s"), value); return; }
        char *paths[1] = { value };
        act_install_paths(paths, 1);
    } break;
    }
    close_modal();
}

// ---------------------------------------------------------------------------
// Device handling
// ---------------------------------------------------------------------------
static int device_path_slot(const char *serial) {
    for (int i = 0; i < (int)(sizeof(U.devPaths) / sizeof(U.devPaths[0])); i++)
        if (U.devPaths[i].serial[0] && !strcmp(U.devPaths[i].serial, serial)) return i;
    return -1;
}

static void remember_device_path(void) {
    const Pane *r = &U.panes[PANE_REMOTE];
    if (!U.serial[0] || !r->loaded || !r->path[0] || strlen(r->path) >= sizeof(U.devPaths[0].path)) return;
    int slot = device_path_slot(U.serial);
    if (slot < 0) {   // oldest entry goes first
        int n = (int)(sizeof(U.devPaths) / sizeof(U.devPaths[0]));
        slot = U.devPathNext;
        U.devPathNext = (U.devPathNext + 1) % n;
        str_copy(U.devPaths[slot].serial, sizeof(U.devPaths[slot].serial), U.serial);
    }
    str_copy(U.devPaths[slot].path, sizeof(U.devPaths[slot].path), r->path);
}

// Switches the phone pane to another device. Only one phone's files are ever shown;
// the folder each phone was in is remembered for when its tab is picked again.
static void select_device(const char *serial) {
    if (!strcmp(U.serial, serial)) return;
    remember_device_path();
    str_copy(U.serial, sizeof(U.serial), serial);
    Pane *r = P_remote();
    pane_free_items(r);
    r->loaded = false;
    r->loading = false;   // a listing still in flight for the old phone is dropped by request id
    r->error[0] = 0;
    r->editingPath = false;
    r->navRequested = r->refreshRequested = false;
    r->selectName[0] = 0;
    pane_history_clear(r);   // history belongs to the phone it was made on
    int slot = serial[0] ? device_path_slot(serial) : -1;
    str_copy(r->path, sizeof(r->path), slot >= 0 ? U.devPaths[slot].path : remote_home());
    memset(&U.info, 0, sizeof(U.info));
    U.deviceReady = false;
}

static void update_devices(void) {
    U.deviceCount = core_get_devices(U.devices, MAX_DEVICES, &U.serverOk, U.adbErr, sizeof(U.adbErr));
    // keep selection if still present
    int sel = -1;
    for (int i = 0; i < U.deviceCount; i++) if (!strcmp(U.devices[i].serial, U.serial)) sel = i;
    if (sel < 0) {
        // pick the first usable device, else the first device
        int pick = -1;
        for (int i = 0; i < U.deviceCount && pick < 0; i++) if (!strcmp(U.devices[i].state, "device")) pick = i;
        if (pick < 0 && U.deviceCount > 0) pick = 0;
        if (pick >= 0) {
            select_device(U.devices[pick].serial);
            sel = pick;
            set_status(false, _("Connected to %s"), U.devices[pick].model[0] ? U.devices[pick].model : U.devices[pick].serial);
        } else if (U.serial[0]) {
            select_device("");
            set_status(true, _("Device disconnected"));
        }
    }
    bool ready = sel >= 0 && !strcmp(U.devices[sel].state, "device");
    if (ready && !U.deviceReady) {
        U.deviceReady = true;
        Pane *r = P_remote();
        if (!r->loaded && !r->loading) pane_load_remote(r, r->path[0] ? r->path : remote_home(), false);
        core_request_volumes(U.serial);   // internal storage + SD card for the storage picker
    }
    U.deviceReady = ready;
    if (ready && !U.info.valid) core_get_device_info(U.serial, &U.info);
}

static const AdbDevice *selected_device(void) {
    for (int i = 0; i < U.deviceCount; i++) if (!strcmp(U.devices[i].serial, U.serial)) return &U.devices[i];
    return NULL;
}

static const char *device_display_name(const AdbDevice *d) {
    if (d->model[0]) return d->model;
    if (d->product[0]) return d->product;
    return d->serial;
}

// ---------------------------------------------------------------------------
// Phone screen: mirroring and remote control
//
// Same window (default): a panel docked at the right of the main window.
// Separate window: a second ADBuddy process started with --mirror SERIAL that
// shows only the phone; its "attach" button exits with MIRROR_EXIT_ATTACH and
// the main window docks the screen again.
// ---------------------------------------------------------------------------
#define MIRROR_EXIT_ATTACH   3
#define MIRROR_PANEL_DEFAULT 400   // docked panel width, unscaled pixels
#define MIRROR_PANEL_MIN     260

static struct MirrorUi {
    Mirror      *m;
    char         serial[128];
    Texture2D    tex;
    uint32_t     seq;
    MirrorState  state;
    char         msg[512];
    bool         focus;            // keyboard input goes to the phone
    bool         touching;         // left button held on the screen
    float        lastNX, lastNY;
    bool         windowOnly;       // this process is the separate phone window
    bool         quit;
    int          exitCode;
    PlatProcess *child;            // main window: the separate phone window
    char         childSerial[128];
    bool         resizing;         // dragging the splitter of the docked panel
    float        resizeX0, resizeW0;
    double       copyAt;           // waiting for the phone's clipboard (Ctrl+C / Ctrl+X)
    char         title[160];
    bool         stopRequested;    // close button: stopped before the next layout
    MirrorShot  *shot;             // screenshot being saved (camera button)
    char         shotPath[PLAT_PATH_MAX];
} M;

static bool drives_menu_open(void);

static MirrorOptions mirror_options(void) {
    static const int sizes[3] = { 800, 1280, 1920 };
    static const int rates[3] = { 2000000, 8000000, 16000000 };
    int q = g_settings.mirrorQuality >= 0 && g_settings.mirrorQuality < 3 ? g_settings.mirrorQuality : MIRROR_Q_BALANCED;
    MirrorOptions o;
    memset(&o, 0, sizeof(o));
    o.maxSize = sizes[q];
    o.bitRate = rates[q];
    o.maxFps = 60;
    o.screenOff = g_settings.mirrorScreenOff;
    o.stayAwake = true;
    return o;
}

static const char *mirror_device_label(const char *serial) {
    for (int i = 0; i < U.deviceCount; i++) if (!strcmp(U.devices[i].serial, serial)) return device_display_name(&U.devices[i]);
    return serial;
}

static void mirror_ui_stop(void) {
    if (M.m) { mirror_stop(M.m); M.m = NULL; }
    if (M.tex.id) { UnloadTexture(M.tex); memset(&M.tex, 0, sizeof(M.tex)); }
    M.seq = 0;
    M.focus = M.touching = M.resizing = false;
    M.copyAt = 0;
    M.state = MIRROR_ENDED;
    M.msg[0] = 0;
}

static void mirror_ui_start(const char *serial) {
    mirror_ui_stop();
    str_copy(M.serial, sizeof(M.serial), serial);
    MirrorOptions o = mirror_options();
    M.m = mirror_start(serial, &o);
    M.state = MIRROR_CONNECTING;
    M.focus = true;
}

static void mirror_ui_close_child(void) {
    if (!M.child) return;
    plat_process_kill(M.child);
    plat_process_free(M.child);
    M.child = NULL;
}

static void mirror_ui_spawn(const char *serial) {
    if (M.child) { set_status(false, _("The phone screen is already open in its own window")); return; }
    char adb[PLAT_PATH_MAX];
    core_get_adb_path(adb, sizeof(adb));
    const char *args[8];
    int n = 0;
    args[n++] = "--mirror";
    args[n++] = serial;
    args[n++] = "--theme";
    args[n++] = theme_mode_key((ThemeMode)g_settings.theme);
    if (adb[0]) { args[n++] = "--adb"; args[n++] = adb; }
    args[n] = NULL;
    M.child = plat_spawn(plat_self_exe(), args);
    if (!M.child) {
        set_status(true, _("Could not open a separate window - showing the phone screen here instead"));
        mirror_ui_start(serial);
        return;
    }
    str_copy(M.childSerial, sizeof(M.childSerial), serial);
    set_status(false, _("Opened the screen of %s in its own window"), mirror_device_label(serial));
}

// Header button: show / hide the phone screen the way the settings say.
static void mirror_ui_toggle(void) {
    if (M.m) { mirror_ui_stop(); set_status(false, _("Stopped showing the phone screen")); return; }
    if (M.child) { mirror_ui_close_child(); set_status(false, _("Closed the phone screen window")); return; }
    if (!require_device()) return;
    if (g_settings.mirrorAttach == MIRROR_ATTACH_SEPARATE) mirror_ui_spawn(U.serial);
    else mirror_ui_start(U.serial);
}

// Camera button: saves the phone screen as Pictures/ADBuddy/Screenshot_<phone>_<time>.png.
static void mirror_ui_screenshot(void) {
    if (M.shot || !M.m) return;
    char dir[PLAT_PATH_MAX], pics[PLAT_PATH_MAX];
    path_join_local(pics, sizeof(pics), plat_home_dir(), "Pictures");   // real folder name, not translated
    path_join_local(dir, sizeof(dir), pics, "ADBuddy");
    if (!plat_mkdirs(dir)) { set_status(true, _("Could not create the folder %s"), dir); return; }
    // file name: phone model (letters, digits, - and _ only) and local time
    char model[64];
    size_t k = 0;
    for (const char *c = mirror_device_label(M.serial); *c && k + 1 < sizeof(model); c++) {
        char ch = *c;
        bool okc = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        model[k++] = okc ? ch : (ch == ' ' ? '_' : '-');
    }
    model[k] = 0;
    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    char stamp[32] = "screen";
    if (lt) strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", lt);
    char name[160];
    for (int n = 1; n < 100; n++) {   // never overwrite (two shots in the same second)
        if (n == 1) snprintf(name, sizeof(name), "Screenshot_%s_%s.png", model[0] ? model : "phone", stamp);
        else snprintf(name, sizeof(name), "Screenshot_%s_%s_%d.png", model[0] ? model : "phone", stamp, n);
        path_join_local(M.shotPath, sizeof(M.shotPath), dir, name);
        if (!plat_stat(M.shotPath, NULL, NULL, NULL)) break;
    }
    M.shot = mirror_screenshot_start(M.serial, M.m, M.shotPath);
    if (M.shot) set_status(false, _("Taking a screenshot of %s..."), mirror_device_label(M.serial));
    else set_status(true, _("Could not take a screenshot"));
}

static void mirror_ui_poll_screenshot(void) {
    if (!M.shot) return;
    char err[512];
    bool fromStream = false;
    int r = mirror_screenshot_poll(M.shot, err, sizeof(err), &fromStream);
    if (r == 0) return;
    M.shot = NULL;
    if (r < 0) { set_status(true, _("Screenshot failed: %s"), err); return; }
    set_status(false, fromStream ? _("Screenshot saved (mirror resolution) to %s") : _("Screenshot saved to %s"), M.shotPath);
    // show it if the computer pane is looking at that folder
    Pane *lp = P_local();
    char dir[PLAT_PATH_MAX];
    str_copy(dir, sizeof(dir), M.shotPath);
    char *slash = strrchr(dir, '/');
#ifdef _WIN32
    char *bs = strrchr(dir, '\\');
    if (!slash || (bs && bs > slash)) slash = bs;
#endif
    if (slash && !M.windowOnly) {
        str_copy(lp->selectName, sizeof(lp->selectName), slash + 1);
        *slash = 0;
        if (!strcmp(lp->path, dir)) pane_refresh(lp);
        else lp->selectName[0] = 0;
    }
}

static void mirror_ui_popout(void) {
    char serial[128];
    str_copy(serial, sizeof(serial), M.serial);
    mirror_ui_stop();
    mirror_ui_spawn(serial);
}

static void mirror_ui_upload(const uint8_t *rgba, int w, int h) {
    if (!M.tex.id || M.tex.width != w || M.tex.height != h) {
        if (M.tex.id) UnloadTexture(M.tex);
        Image im = { (void *)rgba, w, h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
        M.tex = LoadTextureFromImage(im);
        if (M.tex.id) SetTextureFilter(M.tex, TEXTURE_FILTER_BILINEAR);
    } else {
        UpdateTexture(M.tex, rgba);
    }
}

// Once per frame, before layout.
static void mirror_ui_update(void) {
    mirror_ui_poll_screenshot();
    if (M.m && !M.windowOnly && strcmp(M.serial, U.serial) != 0) {
        // Another phone was chosen (device tab or header menu), or this one was
        // unplugged: the docked screen follows the selected phone when it can.
        bool wasLive = M.state == MIRROR_CONNECTING || M.state == MIRROR_RUNNING;
        mirror_ui_stop();
        const AdbDevice *d = selected_device();
        if (wasLive && d && !strcmp(d->state, "device")) {
            char s[128];
            str_copy(s, sizeof(s), U.serial);
            mirror_ui_start(s);
            set_status(false, _("Showing the screen of %s"), device_display_name(d));
        } else {
            set_status(false, _("Stopped showing the screen of the previous phone"));
        }
    }
    if (M.stopRequested) {
        M.stopRequested = false;
        mirror_ui_stop();
        if (M.windowOnly) { M.quit = true; M.exitCode = 0; }   // closing the phone window ends it
        else set_status(false, _("Stopped showing the phone screen"));
    }
    if (M.child) {
        int code = 0;
        if (plat_process_poll(M.child, &code)) {
            plat_process_free(M.child);
            M.child = NULL;
            if (code == MIRROR_EXIT_ATTACH && !M.m) {
                mirror_ui_start(M.childSerial);
                set_status(false, _("The phone screen is back in the main window"));
            }
        }
    }
    if (!M.m) return;
    char msg[512];
    MirrorState st = mirror_state(M.m, msg, sizeof(msg));
    if (st != M.state) {
        if (st == MIRROR_RUNNING) set_status(false, _("Showing the screen of %s - click it to control the phone"), mirror_device_label(M.serial));
        else if (st == MIRROR_FAILED || st == MIRROR_ENDED) set_status(st == MIRROR_FAILED, "%s", msg);
        M.state = st;
    }
    str_copy(M.msg, sizeof(M.msg), msg);
    const uint8_t *px;
    int w, h;
    if (mirror_lock_frame(M.m, &M.seq, &px, &w, &h)) {
        mirror_ui_upload(px, w, h);
        mirror_unlock_frame(M.m);
    }
    char *clip = mirror_take_clipboard(M.m);
    if (clip && M.copyAt > 0) {
        SetClipboardText(clip);
        set_status(false, _("Copied from the phone"));
        M.copyAt = 0;
    }
    free(clip);
    if (M.copyAt > 0 && U.time - M.copyAt > 3) M.copyAt = 0;
    if (st != MIRROR_RUNNING) M.touching = false;
    if (M.windowOnly) {
        char title[160];
        snprintf(title, sizeof(title), "%s - ADBuddy", mirror_device_label(M.serial));
        if (strcmp(title, M.title) != 0) { str_copy(M.title, sizeof(M.title), title); SetWindowTitle(title); }
    }
}

// Normalised position of a window point on the phone picture (last frame's layout).
static bool mirror_point(float mx, float my, float *nx, float *ny, bool clamp) {
    Clay_ElementData d = Clay_GetElementData(CLAY_ID("MirrorScreen"));
    if (!d.found || d.boundingBox.width < 2 || d.boundingBox.height < 2) return false;
    float x = (mx - d.boundingBox.x) / d.boundingBox.width, y = (my - d.boundingBox.y) / d.boundingBox.height;
    if (i18n_rtl()) x = 1.0f - x;   // the layout is drawn mirrored, the phone picture is not
    bool inside = x >= 0 && x <= 1 && y >= 0 && y <= 1;
    if (clamp) { x = x < 0 ? 0 : x > 1 ? 1 : x; y = y < 0 ? 0 : y > 1 ? 1 : y; }
    *nx = x;
    *ny = y;
    return inside || clamp;
}

static bool mirror_blocked(void) {
    return U.modal != MODAL_NONE || U.ctxOpen || U.deviceMenuOpen || drives_menu_open() || U.drag.active;
}

static bool mirror_pointer_over_screen(void) {
    return M.m && M.tex.id && Clay_PointerOver(CLAY_ID("MirrorScreen"));
}

// Mouse on the phone picture: touch, drag, right click = back, wheel = scroll.
static void mirror_ui_mouse(const UiInput *in) {
    if (!M.m) return;
    float nx, ny;
    if (M.touching) {   // the finger follows the mouse even outside the picture
        if (mirror_point(in->mouseX, in->mouseY, &nx, &ny, true)) {
            if (!in->mouseDown) {
                mirror_touch(M.m, AMOTION_UP, nx, ny);
                M.touching = false;
            } else if (fabsf(nx - M.lastNX) > 0.0005f || fabsf(ny - M.lastNY) > 0.0005f) {
                mirror_touch(M.m, AMOTION_MOVE, nx, ny);
                M.lastNX = nx;
                M.lastNY = ny;
            }
        } else if (!in->mouseDown) {
            M.touching = false;
        }
        return;
    }
    if (in->mousePressed && !Clay_PointerOver(CLAY_ID("MirrorPanel"))) M.focus = false;
    if (M.state != MIRROR_RUNNING || !M.tex.id || mirror_blocked() || !mirror_pointer_over_screen()) return;
    if (!mirror_point(in->mouseX, in->mouseY, &nx, &ny, false)) return;
    if (in->mousePressed) {
        mirror_touch(M.m, AMOTION_DOWN, nx, ny);
        M.touching = true;
        M.lastNX = nx;
        M.lastNY = ny;
        M.focus = true;
        U.panes[0].editingPath = U.panes[1].editingPath = false;
    }
    if (in->rightPressed) { mirror_back(M.m); M.focus = true; }
    if (in->wheelX != 0 || in->wheelY != 0) mirror_scroll(M.m, nx, ny, in->wheelX, in->wheelY);
}

static int utf8_put(char *out, int cp) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) { out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (char)(0x80 | (cp & 0x3F)); return 3; }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// Keyboard while the phone has focus. Returns true when the keys were used.
static bool mirror_ui_keys(const UiInput *in) {
    if (!M.m || !M.focus || M.state != MIRROR_RUNNING || mirror_blocked()) return false;
    if (in->ctrl && (in->k1 || in->k2 || in->k3)) return false;   // switching tabs still works
    if (in->ctrl && in->kV) {
        const char *t = GetClipboardText();
        if (t && t[0]) mirror_set_clipboard(M.m, t, true);
        return true;
    }
    if (in->ctrl && (in->kC || in->kX)) {
        mirror_request_clipboard(M.m, in->kC ? 1 : 2);
        M.copyAt = U.time;
        return true;
    }
    if (in->ctrl && in->kA) { mirror_key(M.m, AKEYCODE_A, AMETA_CTRL_ON); return true; }
    if (in->kEscape) { mirror_back(M.m); return true; }
    int meta = (in->shift ? AMETA_SHIFT_ON : 0) | (in->ctrl ? AMETA_CTRL_ON : 0) | (in->alt ? AMETA_ALT_ON : 0);
    const struct { bool hit; int code; } keys[] = {
        { in->kEnter, AKEYCODE_ENTER }, { in->kBackspace, AKEYCODE_DEL }, { in->kDelete, AKEYCODE_FORWARD_DEL },
        { in->kTab, AKEYCODE_TAB }, { in->kUp, AKEYCODE_DPAD_UP }, { in->kDown, AKEYCODE_DPAD_DOWN },
        { in->kLeft, AKEYCODE_DPAD_LEFT }, { in->kRight, AKEYCODE_DPAD_RIGHT }, { in->kHome, AKEYCODE_MOVE_HOME },
        { in->kEnd, AKEYCODE_MOVE_END }, { in->kPageUp, AKEYCODE_PAGE_UP }, { in->kPageDown, AKEYCODE_PAGE_DOWN },
    };
    for (size_t i = 0; i < ARRAY_COUNT(keys); i++) if (keys[i].hit) mirror_key(M.m, keys[i].code, meta);
    if (in->charCount > 0 && !in->ctrl) {
        char text[32 * 4 + 1];
        int n = 0;
        for (int i = 0; i < in->charCount; i++) if (in->chars[i] >= 32) n += utf8_put(text + n, in->chars[i]);
        text[n] = 0;
        if (n) mirror_text(M.m, text);
    }
    return true;
}

static bool MirrorButton(IconId icon, const char *tip, bool enabled, bool toggled) {
    bool clicked = false;
    CLAY(CLAY_IDI("MirrorBtn", (uint32_t)icon), {
        .layout = { .sizing = { CLAY_SIZING_FIXED(SF(32)), CLAY_SIZING_FIXED(SF(32)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = (enabled && Clay_Hovered()) ? C_PANEL3 : (toggled ? g_theme.accentSoft : C_TRANSPARENT),
        .cornerRadius = CLAY_CORNER_RADIUS(SF(8)),
    }) {
        if (Clay_Hovered()) {
            note_tooltip(tip);
            if (enabled) { U.cursor = MOUSE_CURSOR_POINTING_HAND; if (U.in->mousePressed) clicked = true; }
        }
        Icon(icon, !enabled ? g_theme.iconDisabled : (toggled ? C_ACCENT : (Clay_Hovered() ? C_TEXT : g_theme.icon)), SF(18));
    }
    return clicked;
}

static float mirror_panel_width(void) {
    float w = SF(g_settings.mirrorPanelWidth > 0 ? g_settings.mirrorPanelWidth : MIRROR_PANEL_DEFAULT);
    float maxW = U.in->windowW - SF(420);   // leave room for the rest of the window
    if (w > maxW) w = maxW;
    if (w < SF(MIRROR_PANEL_MIN)) w = SF(MIRROR_PANEL_MIN);
    return w;
}

// The phone: header, picture and navigation buttons. fill = the whole window.
static void MirrorPanel(bool fill) {
    bool running = M.state == MIRROR_RUNNING;
    bool showPic = M.tex.id && (running || M.state == MIRROR_CONNECTING);
    CLAY(CLAY_ID("MirrorPanel"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { fill ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(mirror_panel_width()), CLAY_SIZING_GROW(0) },
                    .padding = { 0, 0, 0, S(8) }, .childGap = S(4) },
        .backgroundColor = fill ? C_BG : C_PANEL,
        .cornerRadius = CLAY_CORNER_RADIUS(fill ? 0 : SF(14)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE((uint16_t)(fill ? 0 : 1)) },
    }) {
        // header
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(14), S(8), S(8), S(2) }, .childGap = S(2),
                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            Icon(ICON_MIRROR, C_ACCENT, SF(20));
            CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(8), 0, 0, 0 }, .childGap = S(1) },
                           .clip = { .horizontal = true } }) {
                char name[64] = "";
                if (M.m) mirror_device_name(M.m, name, sizeof(name));
                CLAY_TEXT(STR(name[0] ? name : mirror_device_label(M.serial)), T(FONT_MEDIUM, C_TEXT));
                if (running && M.m) {
                    char desc[64];
                    mirror_describe(M.m, desc, sizeof(desc));
                    float fps = mirror_fps(M.m);
                    if (Clay_Hovered()) note_tooltip(desc);   // the line can be clipped in a narrow panel
                    // frame rate first: it stays visible when the decoder name is clipped
                    if (fps >= 1) CLAY_TEXT(FMT(_("%d fps  ·  %s"), (int)lroundf(fps), desc), T(FONT_SMALL, C_TEXT_MUTE));
                    else CLAY_TEXT(STR(desc), T(FONT_SMALL, C_TEXT_MUTE));
                } else {
                    CLAY_TEXT(M.state == MIRROR_CONNECTING ? STR(_("Connecting...")) : STR(_("Not connected")), T(FONT_SMALL, C_TEXT_MUTE));
                }
            }
            if (MirrorButton(ICON_CAMERA, M.shot ? _("Saving the screenshot...") : _("Save a screenshot to Pictures/ADBuddy"), running && !M.shot, M.shot != NULL))
                mirror_ui_screenshot();
            if (MirrorButton(ICON_ROTATE, _("Rotate the phone"), running, false)) mirror_rotate(M.m);
            bool on = M.m ? mirror_display_on(M.m) : true;
            if (MirrorButton(ICON_SCREEN_OFF, on ? _("Turn the phone's display off (mirroring continues)") : _("Turn the phone's display back on"), running, !on))
                mirror_set_display_power(M.m, !on);
            if (M.windowOnly) {
                if (MirrorButton(ICON_DOCK, _("Attach to the main window"), true, false)) { M.quit = true; M.exitCode = MIRROR_EXIT_ATTACH; }
            } else {
                if (MirrorButton(ICON_POPOUT, _("Open in a separate window"), true, false)) mirror_ui_popout();
                if (MirrorButton(ICON_CLOSE, _("Stop showing the phone screen"), true, false)) M.stopRequested = true;
            }
        }

        // picture
        Clay_ElementData sd = Clay_GetElementData(CLAY_ID("MirrorStage"));
        CLAY(CLAY_ID("MirrorStage"), {
            .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = { S(12), S(12), S(6), S(6) },
                        .childGap = S(12), .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
            // clipped: the picture is sized from this element, so it must not grow it in turn
            .clip = { .horizontal = true, .vertical = true },
        }) {
            if (showPic) {
                float aw = (sd.found ? sd.boundingBox.width : SF(300)) - SF(24), ah = (sd.found ? sd.boundingBox.height : SF(500)) - SF(12);
                float k = fminf(aw / (float)M.tex.width, ah / (float)M.tex.height);
                if (k <= 0) k = 0.01f;
                ImageData *im = (ImageData *)arena_alloc(sizeof(ImageData));
                if (im) {
                    memset(im, 0, sizeof(*im));
                    im->kind = CUSTOM_IMAGE;
                    im->texId = M.tex.id;
                    im->texW = M.tex.width;
                    im->texH = M.tex.height;
                    im->scale = k;
                }
                // the custom image goes on a child: Clay draws an element's background over its custom content
                CLAY(CLAY_ID("MirrorScreen"), {
                    .layout = { .sizing = { CLAY_SIZING_FIXED(floorf((float)M.tex.width * k)), CLAY_SIZING_FIXED(floorf((float)M.tex.height * k)) } },
                    .backgroundColor = RGB(0, 0, 0),
                    // neutral edge only (keyboard focus is shown by the hint line below)
                    .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
                }) {
                    if (Clay_Hovered() && running && !mirror_blocked()) U.cursor = MOUSE_CURSOR_POINTING_HAND;
                    CLAY(CLAY_ID("MirrorPicture"), { .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } }, .custom = { .customData = im } }) {}
                }
            } else if (!M.m || M.state == MIRROR_CONNECTING) {
                Spinner(SF(34), C_ACCENT);
                CLAY_TEXT(STR(_("Starting screen mirroring...")), T(FONT_BODY, C_TEXT_DIM));
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIT(0, SF(300)) } } }) {
                    CLAY_TEXT(STR(_("Unlock the phone if it asks for permission.")), TW(FONT_SMALL, C_TEXT_MUTE));
                }
            } else {
                Icon(ICON_WARNING, C_WARN, SF(36));
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIT(0, SF(320)) } } }) {
                    CLAY_TEXT(STR(M.msg[0] ? M.msg : _("The phone screen is not available")), TW(FONT_BODY, C_TEXT));
                }
                if (Button(_("Try again"), ICON_REFRESH, BTN_PRIMARY, true)) { char s[128]; str_copy(s, sizeof(s), M.serial); mirror_ui_start(s); }
            }
        }

        // Android navigation + hardware keys
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(8), S(8), 0, 0 }, .childGap = S(2),
                                   .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
            if (MirrorButton(ICON_NAV_BACK, _("Back (right click, Esc)"), running, false)) mirror_back(M.m);
            if (MirrorButton(ICON_NAV_HOME, _("Home"), running, false)) mirror_key(M.m, AKEYCODE_HOME, 0);
            if (MirrorButton(ICON_NAV_RECENTS, _("Recent apps"), running, false)) mirror_key(M.m, AKEYCODE_APP_SWITCH, 0);
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(1)), CLAY_SIZING_FIXED(SF(20)) } }, .backgroundColor = C_BORDER }) {}
            if (MirrorButton(ICON_VOLUME_DOWN, _("Volume down"), running, false)) mirror_key(M.m, AKEYCODE_VOLUME_DOWN, 0);
            if (MirrorButton(ICON_VOLUME_UP, _("Volume up"), running, false)) mirror_key(M.m, AKEYCODE_VOLUME_UP, 0);
            if (MirrorButton(ICON_POWER, _("Power (lock / wake)"), running, false)) mirror_key(M.m, AKEYCODE_POWER, 0);
            if (MirrorButton(ICON_BELL, _("Notifications"), running, false)) mirror_expand_notifications(M.m);
        }
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(12), S(12), 0, 0 }, .childAlignment = { .x = CLAY_ALIGN_X_CENTER } },
                       .clip = { .horizontal = true } }) {
            if (running)
                CLAY_TEXT(M.focus ? STR(_("Typing goes to the phone  ·  Ctrl+V pastes  ·  Esc = Back"))
                                  : STR(_("Click the screen to use the phone  ·  drop files to copy them")), T(FONT_SMALL, C_TEXT_MUTE));
        }
    }
}

// Splitter + panel at the right of the main window.
static void MirrorDock(void) {
    CLAY_AUTO_ID({ .layout = { .sizing = { .height = CLAY_SIZING_GROW(0) }, .padding = { 0, S(12), S(12), S(12) } } }) {
        CLAY(CLAY_ID("MirrorSplit"), { .layout = { .sizing = { CLAY_SIZING_FIXED(SF(10)), CLAY_SIZING_GROW(0) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
            bool hot = Clay_Hovered() || M.resizing;
            if (hot) U.cursor = MOUSE_CURSOR_RESIZE_EW;
            if (Clay_Hovered() && U.in->mousePressed && !mirror_blocked()) {
                M.resizing = true;
                M.resizeX0 = U.in->mouseX;
                M.resizeW0 = mirror_panel_width();
            }
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(3)), CLAY_SIZING_FIXED(SF(36)) } },
                           .backgroundColor = hot ? C_ACCENT : C_TRANSPARENT, .cornerRadius = CLAY_CORNER_RADIUS(SF(2)) }) {}
        }
        MirrorPanel(false);
    }
    if (M.resizing) {
        float w = M.resizeW0 - (U.in->mouseX - M.resizeX0);
        int unscaled = (int)lroundf(w / U.scale);
        if (unscaled < MIRROR_PANEL_MIN) unscaled = MIRROR_PANEL_MIN;
        if (unscaled > 2000) unscaled = 2000;
        g_settings.mirrorPanelWidth = unscaled;
        if (!U.in->mouseDown) { M.resizing = false; settings_touch(); }
    }
}

// Header button.
static void MirrorToggle(bool compact) {
    bool active = M.m || M.child;
    bool enabled = active || U.deviceReady;
    CLAY(CLAY_ID("MirrorToggle"), {
        .layout = { .sizing = { .height = CLAY_SIZING_FIXED(SF(40)) }, .padding = { compact ? S(10) : S(12), compact ? S(10) : S(14), 0, 0 }, .childGap = S(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = active ? g_theme.accentSoft : ((enabled && Clay_Hovered()) ? C_PANEL3 : C_PANEL2),
        .cornerRadius = CLAY_CORNER_RADIUS(SF(9)),
        .border = { .color = active ? C_ACCENT : C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
    }) {
        if (Clay_Hovered()) {
            note_tooltip(active ? _("Stop showing the phone screen") : (enabled ? _("Show and control the phone screen") : _("Connect a phone to show its screen")));
            if (enabled) { U.cursor = MOUSE_CURSOR_POINTING_HAND; if (U.in->mousePressed) mirror_ui_toggle(); }
        }
        Icon(ICON_MIRROR, active ? C_ACCENT : (enabled ? C_TEXT_DIM : C_TEXT_MUTE), SF(19));
        if (!compact) CLAY_TEXT(STR(_("Screen")), T(FONT_MEDIUM, active ? C_ACCENT : (enabled ? C_TEXT : C_TEXT_MUTE)));
    }
}

// ---------------------------------------------------------------------------
// Layout: header
// ---------------------------------------------------------------------------
// iconOnly: the header is too narrow for every label (long translations, small windows)
static void TabButton(const char *label, IconId icon, Tab tab, bool iconOnly) {
    bool active = U.tab == tab;
    CLAY(CLAY_IDI("TabBtn", (uint32_t)tab), {
                   .layout = { .sizing = { .height = CLAY_SIZING_FIXED(SF(32)) }, .padding = { iconOnly ? S(10) : S(14), iconOnly ? S(10) : S(14), 0, 0 }, .childGap = S(8),
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ACOL(active ? C_PANEL3 : (Clay_Hovered() ? C_HOVER : C_TRANSPARENT)),
                   .cornerRadius = CLAY_CORNER_RADIUS(SF(8)) }) {
        if (Clay_Hovered()) {
            U.cursor = MOUSE_CURSOR_POINTING_HAND;
            if (U.in->mousePressed) set_tab(tab);
            if (iconOnly) note_tooltip(label);
        }
        Icon(icon, active ? C_ACCENT : C_TEXT_DIM, SF(16));
        if (!iconOnly) CLAY_TEXT(STR(label), T(FONT_MEDIUM, active ? C_TEXT : C_TEXT_DIM));
    }
}

static Clay_Color state_color(const char *state) {
    if (!strcmp(state, "device")) return C_ACCENT;
    if (!strcmp(state, "unauthorized") || !strcmp(state, "authorizing")) return C_WARN;
    return C_DANGER;
}

static void DeviceMenu(void) {
    CLAY(CLAY_ID("DeviceMenu"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_FIXED(SF(320)) }, .padding = CLAY_PADDING_ALL(S(6)), .childGap = S(2) },
        .backgroundColor = C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(10)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .attachPoints = { CLAY_ATTACH_POINT_RIGHT_TOP, CLAY_ATTACH_POINT_RIGHT_BOTTOM },
                      .offset = { 0, SF(6) }, .zIndex = 60 },
    }) {
        if (U.deviceCount == 0) {
            CLAY_AUTO_ID({ .layout = { .padding = CLAY_PADDING_ALL(S(10)) } }) {
                CLAY_TEXT(STR(_("No devices found")), T(FONT_BODY, C_TEXT_DIM));
            }
        }
        for (int i = 0; i < U.deviceCount; i++) {
            const AdbDevice *d = &U.devices[i];
            bool sel = !strcmp(d->serial, U.serial);
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(10), S(10), S(8), S(8) }, .childGap = S(10),
                                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = ACOL(Clay_Hovered() ? C_HOVER : (sel ? C_PANEL3 : C_TRANSPARENT)),
                           .cornerRadius = CLAY_CORNER_RADIUS(SF(7)) }) {
                if (Clay_Hovered()) {
                    U.cursor = MOUSE_CURSOR_POINTING_HAND;
                    if (U.in->mousePressed) { select_device(d->serial); U.deviceMenuOpen = false; update_devices(); }
                }
                Icon(ICON_PHONE, state_color(d->state), SF(20));
                CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(2) } }) {
                    CLAY_TEXT(STR(device_display_name(d)), T(FONT_MEDIUM, C_TEXT));
                    CLAY_TEXT(FMT("%s  -  %s", d->serial, d->state), T(FONT_SMALL, C_TEXT_MUTE));
                }
                if (sel) Icon(ICON_CHECK, C_ACCENT, SF(16));
            }
        }
    }
}

static void settings_touch(void) {
    U.settingsDirty = true;
    U.settingsChangedAt = U.time;
}

// Changes the theme mode; the transition starts from (x, y).
static void set_theme_mode(ThemeMode mode, float x, float y) {
    if (g_settings.theme == (int)mode) return;
    g_settings.theme = mode;
    U.themeOriginSet = true;
    U.themeOriginX = x;
    U.themeOriginY = y;
    settings_touch();
}

// Sun / moon button in the header: flips between light and dark, going back to
// the light (or dark) theme used last, e.g. Dracula <-> Solarized Light.
static void ThemeToggle(void) {
    static ThemeMode lastLight = THEME_LIGHT, lastDark = THEME_DARK;
    bool dark = g_theme.dark;
    if (dark) lastDark = theme_current(); else lastLight = theme_current();
    CLAY(CLAY_ID("ThemeToggle"), {
        .layout = { .sizing = { CLAY_SIZING_FIXED(SF(40)), CLAY_SIZING_FIXED(SF(40)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = Clay_Hovered() ? C_PANEL3 : C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(9)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
    }) {
        bool hot = Clay_Hovered();
        if (hot) {
            note_tooltip(dark ? _("Switch to light theme") : _("Switch to dark theme"));
            U.cursor = MOUSE_CURSOR_POINTING_HAND;
            if (U.in->mousePressed) {
                Clay_ElementData d = Clay_GetElementData(CLAY_ID("ThemeToggle"));
                float x = d.found ? d.boundingBox.x + d.boundingBox.width * 0.5f : U.in->mouseX;
                float y = d.found ? d.boundingBox.y + d.boundingBox.height * 0.5f : U.in->mouseY;
                set_theme_mode(dark ? lastLight : lastDark, x, y);
            }
        }
        Icon(dark ? ICON_SUN : ICON_MOON, hot ? (dark ? g_theme.warn : g_theme.blue) : C_TEXT_DIM, SF(19));
    }
}

static float text_w(FontId f, const char *s) {
    return renderer_text_width(f, (float)renderer_font_size(f), s, (int)strlen(s));
}

// How much the header has to collapse to fit the window: 0 = everything,
// 1 = only the active tab keeps its label, 2 = icons only (tabs and Screen).
static int header_compact_level(const AdbDevice *d) {
    static const char *tabs[TAB_COUNT] = { N_("Files"), N_("Install APK"), N_("Apps"), N_("Settings") };
    float fixed = SF(16) * 2 + SF(18) * 4;                                    // padding + gaps
    fixed += SF(32) + SF(10) + text_w(FONT_TITLE, "ADBuddy");                 // logo
    fixed += SF(6) + SF(4) * (TAB_COUNT - 1) + TAB_COUNT * (SF(20) + SF(16)); // tab strip, icon-only tabs
    fixed += SF(20) + SF(19);                                                 // Screen button, icon only
    char sub[160];
    const char *name = d ? device_display_name(d) : _("No device");
    if (d) snprintf(sub, sizeof(sub), _("Android %s  -  %s"), U.info.valid ? U.info.android : "00", d->serial);
    else str_copy(sub, sizeof(sub), _("Connect a phone via USB"));
    float dw = text_w(FONT_MEDIUM, name), sw = text_w(FONT_SMALL, sub);
    fixed += SF(22) + SF(20) + SF(10) + (dw > sw ? dw : sw) + SF(10) + SF(16) + (U.deviceCount > 1 ? SF(34) : 0);
    fixed += SF(40);                                                          // theme toggle
    float avail = U.in->windowW - SF(12);                                     // a little slack
    float labels[TAB_COUNT], all = 0;
    for (int i = 0; i < TAB_COUNT; i++) { labels[i] = SF(12) + text_w(FONT_MEDIUM, _(tabs[i])); all += labels[i]; }
    float screen = SF(10) + text_w(FONT_MEDIUM, _("Screen"));
    if (fixed + all + screen <= avail) return 0;
    if (fixed + labels[U.tab] + screen <= avail) return 1;
    return 2;
}

// Accent bar under the active tab; slides over to the new tab when it changes.
static void TabIndicator(void) {
    Clay_ElementData strip = Clay_GetElementData(CLAY_ID("TabStrip"));
    Clay_ElementData to = Clay_GetElementData(CLAY_IDI("TabBtn", (uint32_t)U.tab));
    if (!strip.found || !to.found) return;
    float x = to.boundingBox.x - strip.boundingBox.x, w = to.boundingBox.width;
    float k = ease_out_cubic(anim_progress(U.tabSwitchAt, ANIM_TAB_DUR));
    Clay_ElementData from = Clay_GetElementData(CLAY_IDI("TabBtn", (uint32_t)U.tabPrev));
    if (k < 1 && from.found) {
        float fx = from.boundingBox.x - strip.boundingBox.x, fw = from.boundingBox.width;
        x = fx + (x - fx) * k;
        w = fw + (w - fw) * k;
    }
    float inset = fminf(SF(12), w * 0.25f);
    CLAY(CLAY_ID("TabIndicator"), {
        .layout = { .sizing = { CLAY_SIZING_FIXED(fmaxf(w - inset * 2, SF(6))), CLAY_SIZING_FIXED(SF(3)) } },
        .backgroundColor = C_ACCENT,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(1.5f)),
        .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .attachPoints = { CLAY_ATTACH_POINT_LEFT_BOTTOM, CLAY_ATTACH_POINT_LEFT_BOTTOM },
                      .offset = { roundf(x + inset), -SF(4) }, .zIndex = 2, .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
    }) {}
}

static void Header(void) {
    const AdbDevice *hd = selected_device();
    int compact = header_compact_level(hd);
    CLAY(CLAY_ID("Header"), {
        .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(56)) }, .padding = { S(16), S(16), 0, 0 }, .childGap = S(18),
                    .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .clip = { .horizontal = true },   // never widen the window, whatever the translation
        .backgroundColor = C_HEADER,
        .border = { .color = C_BORDER, .width = { 0, 0, 0, 1, 0 } },
    }) {
        CLAY_AUTO_ID({ .layout = { .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(32)), CLAY_SIZING_FIXED(SF(32)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = g_theme.accentSoft, .cornerRadius = CLAY_CORNER_RADIUS(SF(9)) }) {
                Icon(ICON_ANDROID, C_ACCENT, SF(22));
            }
            CLAY_TEXT(CLAY_STRING("ADBuddy"), T(FONT_TITLE, C_TEXT));
        }
        CLAY(CLAY_ID("TabStrip"), { .layout = { .childGap = S(4), .padding = CLAY_PADDING_ALL(S(3)), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = C_PANEL, .cornerRadius = CLAY_CORNER_RADIUS(SF(10)) }) {
            TabButton(_("Files"), ICON_FILES, TAB_FILES, compact == 2 || (compact == 1 && U.tab != TAB_FILES));
            TabButton(_("Install APK"), ICON_PACKAGE, TAB_INSTALL, compact == 2 || (compact == 1 && U.tab != TAB_INSTALL));
            TabButton(_("Apps"), ICON_ANDROID, TAB_APPS, compact == 2 || (compact == 1 && U.tab != TAB_APPS));
            TabButton(_("Settings"), ICON_GEAR, TAB_SETTINGS, compact == 2 || (compact == 1 && U.tab != TAB_SETTINGS));
            TabIndicator();
        }
        Spacer();
        MirrorToggle(compact == 2);

        const AdbDevice *d = selected_device();
        CLAY(CLAY_ID("DeviceButton"), {
            .layout = { .sizing = { .height = CLAY_SIZING_FIXED(SF(40)) }, .padding = { S(12), S(10), 0, 0 }, .childGap = S(10),
                        .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
            .backgroundColor = (Clay_Hovered() || U.deviceMenuOpen) ? C_PANEL3 : C_PANEL2,
            .cornerRadius = CLAY_CORNER_RADIUS(SF(9)),
            .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        }) {
            if (Clay_Hovered()) {
                U.cursor = MOUSE_CURSOR_POINTING_HAND;
                if (U.in->mousePressed) { U.deviceMenuOpen = !U.deviceMenuOpen; U.ctxOpen = false; }
            }
            Icon(ICON_PHONE, d ? state_color(d->state) : C_TEXT_MUTE, SF(20));
            CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = S(1) } }) {
                if (d) {
                    CLAY_TEXT(STR(device_display_name(d)), T(FONT_MEDIUM, C_TEXT));
                    if (!strcmp(d->state, "device") && U.info.valid)
                        CLAY_TEXT(FMT(_("Android %s  -  %s"), U.info.android, d->serial), T(FONT_SMALL, C_TEXT_MUTE));
                    else
                        CLAY_TEXT(FMT("%s  -  %s", d->serial, d->state), T(FONT_SMALL, state_color(d->state)));
                } else {
                    CLAY_TEXT(STR(_("No device")), T(FONT_MEDIUM, C_TEXT_DIM));
                    CLAY_TEXT(U.serverOk ? STR(_("Connect a phone via USB")) : STR(_("adb server not running")), T(FONT_SMALL, C_TEXT_MUTE));
                }
            }
            if (U.deviceCount > 1) Badge(FMT("%d", U.deviceCount).chars, C_TEXT_DIM, C_PANEL3);
            Icon(ICON_CHEVRON_DOWN, C_TEXT_DIM, SF(16));
            if (U.deviceMenuOpen) DeviceMenu();
        }
        ThemeToggle();
    }
}

// ---------------------------------------------------------------------------
// Layout: file panes
// ---------------------------------------------------------------------------
static Clay_ElementId pane_id(int idx)      { return CLAY_IDI("Pane", (uint32_t)idx); }
static Clay_ElementId pane_list_id(int idx) { return CLAY_IDI("PaneList", (uint32_t)idx); }

static void PlaceChip(const char *label, const char *path, int paneIdx) {
    Pane *p = &U.panes[paneIdx];
    bool active = !strcmp(p->path, path);
    CLAY_AUTO_ID({ .layout = { .padding = { S(9), S(9), S(4), S(5) } },
                   .backgroundColor = active ? g_theme.accentSoft : (Clay_Hovered() ? C_PANEL3 : C_PANEL2),
                   .cornerRadius = CLAY_CORNER_RADIUS(SF(11)) }) {
        if (Clay_Hovered()) { U.cursor = MOUSE_CURSOR_POINTING_HAND; if (U.in->mousePressed) pane_navigate(p, path); }
        CLAY_TEXT(STR(label), T(FONT_SMALL, active ? C_ACCENT : C_TEXT_DIM));
    }
}

// One breadcrumb segment; returns true when clicked.
static bool Crumb(int paneIdx, int idx, const char *label, int len, bool current, bool clickable) {
    bool clicked = false;
    CLAY(CLAY_IDI("Crumb", (uint32_t)(paneIdx * 100 + idx)), {
        .layout = { .sizing = { .height = CLAY_SIZING_FIXED(SF(24)) }, .padding = { S(6), S(6), 0, 0 }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = (clickable && Clay_Hovered()) ? C_HOVER : C_TRANSPARENT,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(5)),
    }) {
        if (clickable && Clay_Hovered()) {
            U.cursor = MOUSE_CURSOR_POINTING_HAND;
            if (U.in->mousePressed) clicked = true;
        }
        Clay_Color c = current ? C_TEXT : (clickable && Clay_Hovered() ? C_ACCENT : C_TEXT_DIM);
        CLAY_TEXT(STRN(label, len), T(current ? FONT_MEDIUM : FONT_BODY, c));
    }
    return clicked;
}

// Path bar: clickable breadcrumbs (Home > Downloads > example); clicking the empty
// part of the bar turns it into a text field for typing a path.
static void PathBar(int paneIdx) {
    Pane *p = &U.panes[paneIdx];
    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(12), S(12), 0, S(8) } } }) {
        if (p->editingPath) {
            tf_render(&p->pathField, true, SF(30));
        } else {
            bool usable = paneIdx == PANE_LOCAL || U.deviceReady;
            Clay_ElementId barId = CLAY_IDI("PathBar", (uint32_t)paneIdx);
            // keep the end of long paths (the current folder) in view
            Clay_ScrollContainerData bd = Clay_GetScrollContainerData(barId);
            float offX = 0;
            if (bd.found && bd.contentDimensions.width > bd.scrollContainerDimensions.width)
                offX = bd.scrollContainerDimensions.width - bd.contentDimensions.width;
            char navTo[PLAT_PATH_MAX] = "";
            bool crumbHot = false;
            CLAY(barId, { .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(30)) }, .padding = { S(4), S(10), 0, 0 }, .childGap = S(1),
                                      .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                          .backgroundColor = Clay_Hovered() ? C_PANEL3 : C_PANEL2, .cornerRadius = CLAY_CORNER_RADIUS(SF(7)),
                          .clip = { .horizontal = true, .childOffset = { offX, 0 } } }) {
                bool barHot = Clay_Hovered();
                const char *shown = p->path;
#if defined(_WIN32)
                if (paneIdx == PANE_LOCAL && !shown[0]) shown = _("This PC");
                bool unc = paneIdx == PANE_LOCAL && shown[0] == '\\' && shown[1] == '\\';
#else
                bool unc = false;
#endif
                if (!usable) shown = "";
                bool virtualRoot = shown != p->path;   // "This PC": not a real folder
                int idx = 0;
                const char *s = shown;
                bool first = true;
                while (*s) {
                    const char *e = s;
                    while (*e && *e != '/' && *e != '\\') e++;
                    if (e > s) {
                        if (!first) Icon(ICON_CHEVRON_RIGHT, C_TEXT_MUTE, SF(12));
                        bool current = *e == 0 || (e[1] == 0);   // last segment (ignores a trailing separator)
                        // the target folder: everything up to the end of this segment
                        char target[PLAT_PATH_MAX];
                        size_t n = (size_t)(e - shown);
                        if (n >= sizeof(target)) n = sizeof(target) - 1;
                        memcpy(target, shown, n);
                        target[n] = 0;
                        if (n == 2 && target[1] == ':') str_copy(target + 2, sizeof(target) - 2, "\\");   // "C:" -> "C:\"
                        bool clickable = usable && !virtualRoot && !(unc && idx == 0);   // "\\server" alone can't be listed
                        if (Crumb(paneIdx, idx, s, (int)(e - s), current, clickable)) str_copy(navTo, sizeof(navTo), target);
                        if (clickable && Clay_PointerOver(CLAY_IDI("Crumb", (uint32_t)(paneIdx * 100 + idx)))) crumbHot = true;
                        idx++;
                        first = false;
                    } else if (first && *e == '/') {
                        // file system root
                        if (Crumb(paneIdx, idx, "/", 1, e[1] == 0, usable)) str_copy(navTo, sizeof(navTo), "/");
                        if (usable && Clay_PointerOver(CLAY_IDI("Crumb", (uint32_t)(paneIdx * 100 + idx)))) crumbHot = true;
                        idx++;
                    }
                    s = *e ? e + 1 : e;
                }
                Spacer();
                if (p->loading) CLAY_TEXT(STR(_("Loading...")), T(FONT_SMALL, C_TEXT_MUTE));
                // empty part of the bar: edit the path as text
                if (barHot && !crumbHot) {
                    U.cursor = MOUSE_CURSOR_IBEAM;
                    if (U.in->mousePressed && usable) {
                        p->editingPath = true;
                        tf_set_selected(&p->pathField, p->path);
                        U.panes[1 - paneIdx].editingPath = false;
                    }
                }
            }
            if (navTo[0]) {
                U.activePane = paneIdx;
                if (strcmp(navTo, p->path) != 0) pane_navigate(p, navTo);
                else pane_refresh(p);
            }
        }
    }
}

// ---- Drive picker (computer panel): mounted disks, USB sticks, network shares
static PlatDrive g_drives[32];
static int       g_driveCount;
static bool      g_drivesOpen;

static bool g_storageOpen;   // phone storage picker
static bool drives_menu_open(void) { return g_drivesOpen || g_storageOpen; }

static IconId drive_icon(int kind) {
    switch (kind) {
    case PLAT_DRIVE_REMOVABLE: return ICON_USB_DRIVE;
    case PLAT_DRIVE_NETWORK:   return ICON_NETWORK_DRIVE;
    case PLAT_DRIVE_OPTICAL:   return ICON_DISC;
    default:                   return ICON_DRIVE;
    }
}

static void DrivesMenu(int paneIdx) {
    Pane *p = &U.panes[paneIdx];
    // the drive containing the current folder: longest matching mount point
    int current = -1;
    size_t best = 0;
    for (int i = 0; i < g_driveCount; i++) {
        size_t n = strlen(g_drives[i].path);
        if (n >= best && path_is_inside(p->path, g_drives[i].path)) { best = n; current = i; }
    }
    CLAY(CLAY_ID("DrivesMenu"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_FIXED(SF(400)) }, .padding = CLAY_PADDING_ALL(S(6)), .childGap = S(2) },
        .backgroundColor = C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(10)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .attachPoints = { CLAY_ATTACH_POINT_LEFT_TOP, CLAY_ATTACH_POINT_LEFT_BOTTOM },
                      .offset = { 0, SF(6) }, .zIndex = 60, .clipTo = CLAY_CLIP_TO_NONE },
    }) {
        CLAY_AUTO_ID({ .layout = { .padding = { S(10), S(10), S(6), S(4) } } }) {
            CLAY_TEXT(STR(_("Drives on this computer")), T(FONT_SMALL, C_TEXT_MUTE));
        }
        if (g_driveCount == 0) {
            CLAY_AUTO_ID({ .layout = { .padding = CLAY_PADDING_ALL(S(10)) } }) {
                CLAY_TEXT(STR(_("No drives found")), T(FONT_BODY, C_TEXT_DIM));
            }
        }
        for (int i = 0; i < g_driveCount; i++) {
            const PlatDrive *dr = &g_drives[i];
            bool sel = i == current;
            CLAY(CLAY_IDI("Drive", (uint32_t)i), {
                .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(10), S(10), S(8), S(8) }, .childGap = S(12),
                            .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                .backgroundColor = Clay_Hovered() ? C_HOVER : (sel ? C_PANEL3 : C_TRANSPARENT),
                .cornerRadius = CLAY_CORNER_RADIUS(SF(7)),
            }) {
                if (Clay_Hovered()) {
                    U.cursor = MOUSE_CURSOR_POINTING_HAND;
                    if (U.in->mousePressed) {
                        U.activePane = paneIdx;
                        pane_navigate(p, dr->path);
                        g_drivesOpen = false;
                    }
                }
                Icon(drive_icon(dr->kind), sel ? C_ACCENT : C_TEXT_DIM, SF(22));
                CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(3) },
                               .clip = { .horizontal = true } }) {
                    CLAY_TEXT(STR(dr->label[0] ? dr->label : dr->path), T(FONT_MEDIUM, C_TEXT));
                    char sizeTxt[96] = "";
                    if (dr->total > 0) {
                        char a[32], t[32];
                        fmt_size(dr->avail, a, sizeof(a));
                        fmt_size(dr->total, t, sizeof(t));
                        snprintf(sizeTxt, sizeof(sizeTxt), _("  ·  %s free of %s"), a, t);
                    }
                    CLAY_TEXT(FMT("%s%s%s%s", dr->path, dr->fs[0] ? "  ·  " : "", dr->fs, sizeTxt), T(FONT_SMALL, C_TEXT_MUTE));
                    if (dr->total > 0) {
                        double used = 1.0 - (double)dr->avail / (double)dr->total;
                        ProgressBar(used, used > 0.9 ? C_DANGER : C_ACCENT, SF(4));
                    }
                }
                if (sel) Icon(ICON_CHECK, C_ACCENT, SF(16));
            }
        }
    }
}

static void DrivesChip(int paneIdx) {
    CLAY(CLAY_ID("DrivesButton"), {
        .layout = { .padding = { S(8), S(7), S(4), S(5) }, .childGap = S(5), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = (g_drivesOpen || Clay_Hovered()) ? C_PANEL3 : C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(11)),
    }) {
        if (Clay_Hovered()) {
            U.cursor = MOUSE_CURSOR_POINTING_HAND;
            note_tooltip(_("Choose a drive: disks, USB sticks and network shares"));
            if (U.in->mousePressed) {
                g_drivesOpen = !g_drivesOpen;
                if (g_drivesOpen) { g_driveCount = plat_list_drives(g_drives, (int)ARRAY_COUNT(g_drives)); U.deviceMenuOpen = false; U.ctxOpen = false; }
            }
        }
        Icon(ICON_DRIVE, C_TEXT_DIM, SF(14));
        CLAY_TEXT(STR(_("Drives")), T(FONT_SMALL, C_TEXT_DIM));
        Icon(ICON_CHEVRON_DOWN, C_TEXT_MUTE, SF(12));
        if (g_drivesOpen) DrivesMenu(paneIdx);
    }
}

// ---- Storage picker (phone panel): internal storage, SD cards, USB drives
static IconId volume_icon(int kind) { return kind == VOL_SDCARD ? ICON_SD_CARD : kind == VOL_USB ? ICON_USB_DRIVE : ICON_PHONE; }

// The volume holding `path` (internal storage unless it is on a card / drive).
static int volume_for_path(const PhoneVolume *v, int n, const char *path) {
    for (int i = 1; i < n; i++) if (path_is_inside(path, v[i].path)) return i;
    return 0;
}

static void StorageMenu(const PhoneVolume *vols, int n, int current) {
    Pane *p = P_remote();
    CLAY(CLAY_ID("StorageMenu"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_FIXED(SF(360)) }, .padding = CLAY_PADDING_ALL(S(6)), .childGap = S(2) },
        .backgroundColor = C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(10)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .attachPoints = { CLAY_ATTACH_POINT_LEFT_TOP, CLAY_ATTACH_POINT_LEFT_BOTTOM },
                      .offset = { 0, SF(6) }, .zIndex = 60, .clipTo = CLAY_CLIP_TO_NONE },
    }) {
        CLAY_AUTO_ID({ .layout = { .padding = { S(10), S(10), S(6), S(4) } } }) {
            CLAY_TEXT(STR(_("Storage on the phone")), T(FONT_SMALL, C_TEXT_MUTE));
        }
        for (int i = 0; i < n; i++) {
            const PhoneVolume *v = &vols[i];
            bool sel = i == current;
            CLAY(CLAY_IDI("Volume", (uint32_t)i), {
                .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(10), S(10), S(8), S(8) }, .childGap = S(12),
                            .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                .backgroundColor = Clay_Hovered() ? C_HOVER : (sel ? C_PANEL3 : C_TRANSPARENT),
                .cornerRadius = CLAY_CORNER_RADIUS(SF(7)),
            }) {
                if (Clay_Hovered()) {
                    U.cursor = MOUSE_CURSOR_POINTING_HAND;
                    if (U.in->mousePressed) {
                        U.activePane = PANE_REMOTE;
                        pane_navigate(p, v->path);
                        g_storageOpen = false;
                    }
                }
                Icon(volume_icon(v->kind), sel ? C_ACCENT : C_TEXT_DIM, SF(22));
                CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(3) },
                               .clip = { .horizontal = true } }) {
                    CLAY_TEXT(STR(v->label), T(FONT_MEDIUM, C_TEXT));
                    char sizeTxt[96] = "";
                    if (v->total > 0) {
                        char a[32], t[32];
                        fmt_size(v->avail, a, sizeof(a));
                        fmt_size(v->total, t, sizeof(t));
                        snprintf(sizeTxt, sizeof(sizeTxt), _("  ·  %s free of %s"), a, t);
                    }
                    CLAY_TEXT(FMT("%s%s", v->path, sizeTxt), T(FONT_SMALL, C_TEXT_MUTE));
                    if (v->total > 0) {
                        double used = 1.0 - (double)v->avail / (double)v->total;
                        ProgressBar(used, used > 0.9 ? C_DANGER : C_ACCENT, SF(4));
                    }
                }
                if (sel) Icon(ICON_CHECK, C_ACCENT, SF(16));
            }
        }
        if (n <= 1) {
            CLAY_AUTO_ID({ .layout = { .padding = { S(10), S(10), S(4), S(6) } } }) {
                CLAY_TEXT(STR(_("No SD card or USB drive found")), T(FONT_SMALL, C_TEXT_MUTE));
            }
        }
    }
}

static void StorageChip(void) {
    PhoneVolume vols[PHONE_VOLUMES_MAX];
    int n = U.serial[0] ? core_get_volumes(U.serial, vols, PHONE_VOLUMES_MAX) : 0;
    if (n == 0) {   // not asked yet / no answer: internal storage only
        memset(&vols[0], 0, sizeof(vols[0]));
        str_copy(vols[0].path, sizeof(vols[0].path), "/sdcard");
        str_copy(vols[0].label, sizeof(vols[0].label), _("Internal storage"));
        n = 1;
    }
    Pane *p = P_remote();
    int current = volume_for_path(vols, n, p->path);
    bool atRoot = !strcmp(p->path, vols[current].path) || (current == 0 && !strcmp(p->path, "/storage/emulated/0"));
    CLAY(CLAY_ID("StorageButton"), {
        .layout = { .padding = { S(8), S(7), S(4), S(5) }, .childGap = S(5), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = (g_storageOpen || Clay_Hovered()) ? C_PANEL3 : (atRoot ? g_theme.accentSoft : C_PANEL2),
        .cornerRadius = CLAY_CORNER_RADIUS(SF(11)),
    }) {
        if (Clay_Hovered()) {
            U.cursor = MOUSE_CURSOR_POINTING_HAND;
            note_tooltip(n > 1 ? _("Choose the phone storage: internal storage or SD card") : _("Phone storage"));
            if (U.in->mousePressed && U.deviceReady) {
                g_storageOpen = !g_storageOpen;
                if (g_storageOpen) { core_request_volumes(U.serial); U.deviceMenuOpen = false; U.ctxOpen = false; g_drivesOpen = false; }
            }
        }
        Clay_Color fg = atRoot ? C_ACCENT : C_TEXT_DIM;
        Icon(volume_icon(vols[current].kind), fg, SF(14));
        CLAY_TEXT(STR(vols[current].label), T(FONT_SMALL, fg));
        if (n > 1) {
            CLAY_AUTO_ID({ .layout = { .padding = { S(5), S(5), S(0), S(1) } }, .backgroundColor = C_PANEL3, .cornerRadius = CLAY_CORNER_RADIUS(SF(6)) }) {
                CLAY_TEXT(FMT("%d", n), T(FONT_SMALL, C_TEXT_MUTE));
            }
        }
        Icon(ICON_CHEVRON_DOWN, C_TEXT_MUTE, SF(12));
        if (g_storageOpen) StorageMenu(vols, n, current);
    }
}

static void PlacesRow(int paneIdx) {
    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(12), S(12), 0, S(8) }, .childGap = S(6) },
                   .clip = { .horizontal = true } }) {
        if (paneIdx == PANE_REMOTE) {
            StorageChip();
            PlaceChip(_c("folder", "Download"), "/sdcard/Download", paneIdx);
            PlaceChip("DCIM", "/sdcard/DCIM", paneIdx);
            PlaceChip(_("Pictures"), "/sdcard/Pictures", paneIdx);
            PlaceChip(_("Documents"), "/sdcard/Documents", paneIdx);
            PlaceChip(_("Music"), "/sdcard/Music", paneIdx);
            PlaceChip("tmp", "/data/local/tmp", paneIdx);
        } else {
            static char home[PLAT_PATH_MAX], desk[PLAT_PATH_MAX], down[PLAT_PATH_MAX], docs[PLAT_PATH_MAX], pics[PLAT_PATH_MAX];
            if (!home[0]) {
                str_copy(home, sizeof(home), plat_home_dir());
                path_join_local(desk, sizeof(desk), home, "Desktop");   // real folder names
                path_join_local(down, sizeof(down), home, "Downloads");
                path_join_local(docs, sizeof(docs), home, "Documents");
                path_join_local(pics, sizeof(pics), home, "Pictures");
            }
            static bool exists[4];
            static uint64_t checkedAt;
            if (plat_time_ms() - checkedAt > 5000) {   // folders may appear / disappear
                checkedAt = plat_time_ms();
                exists[0] = plat_exists(desk); exists[1] = plat_exists(down);
                exists[2] = plat_exists(docs); exists[3] = plat_exists(pics);
            }
            DrivesChip(paneIdx);
            PlaceChip(_("Home"), home, paneIdx);
            if (exists[0]) PlaceChip(_("Desktop"), desk, paneIdx);
            if (exists[1]) PlaceChip(_("Downloads"), down, paneIdx);
            if (exists[2]) PlaceChip(_("Documents"), docs, paneIdx);
            if (exists[3]) PlaceChip(_("Pictures"), pics, paneIdx);
#if defined(_WIN32)
            PlaceChip(_("This PC"), "", paneIdx);
#else
            PlaceChip("/", "/", paneIdx);
#endif
        }
    }
}

static void handle_row_press(int paneIdx, int row) {
    Pane *p = &U.panes[paneIdx];
    const UiInput *in = U.in;
    U.activePane = paneIdx;
    U.panes[0].editingPath = U.panes[1].editingPath = false;
    FileItem *it = &p->items[p->vis[row]];

    bool dbl = (p->lastClickRow == row) && (U.time - p->lastClickTime < 0.42);
    p->lastClickTime = U.time;
    p->lastClickRow = row;
    if (dbl && !in->ctrl && !in->shift) {
        p->lastClickTime = 0;
        pane_select_only(p, row);
        act_open_row(paneIdx, row);
        return;
    }
    if (in->ctrl) {
        it->selected = !it->selected;
        p->cursor = row;
        p->anchor = row;
    } else if (in->shift && p->anchor >= 0) {
        pane_select_range(p, p->anchor, row, false);
        p->cursor = row;
    } else if (!it->selected) {
        pane_select_only(p, row);
    } else {
        U.drag.deferSelect = true;   // keep multi-selection for dragging
        p->cursor = row;
    }
    if (it->selected) {
        U.drag.pressed = true;
        U.drag.active = false;
        U.drag.pane = paneIdx;
        U.drag.pressRow = row;
        U.drag.startX = in->mouseX;
        U.drag.startY = in->mouseY;
    }
}

static void FileRow(int paneIdx, int row, bool showDate, float rowH) {
    Pane *p = &U.panes[paneIdx];
    FileItem *it = &p->items[p->vis[row]];
    bool dropTarget = U.drag.active && U.drag.pane != paneIdx && it->isDir;
    CLAY(CLAY_IDI("Row", (uint32_t)(paneIdx * 1000000 + row)), {
        .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(rowH) }, .padding = { S(12), S(12), 0, 0 }, .childGap = S(10),
                    .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = ACOL(it->selected ? (Clay_Hovered() ? C_SEL_HOVER : C_SEL)
                         : ((Clay_Hovered() && (!U.drag.active || dropTarget)) ? (dropTarget ? g_theme.accentSoft : C_HOVER) : ((row & 1) ? g_theme.rowStripe : C_TRANSPARENT))),
        .cornerRadius = CLAY_CORNER_RADIUS(SF(6)),
        .border = { .color = (dropTarget && Clay_Hovered()) ? C_ACCENT : C_TRANSPARENT, .width = CLAY_BORDER_OUTSIDE((uint16_t)((dropTarget && Clay_Hovered()) ? 1 : 0)) },
    }) {
        if (Clay_Hovered()) {
            p->hoverRow = row;
            p->hoverRowSeen = true;
            if (U.in->mousePressed && U.modal == MODAL_NONE) handle_row_press(paneIdx, row);
            if (U.in->rightPressed && U.modal == MODAL_NONE) {
                U.activePane = paneIdx;
                if (!it->selected) pane_select_only(p, row);
                U.ctxOpen = true;
                U.ctxJustOpened = true;
                U.ctxPane = paneIdx;
                U.ctxX = U.in->mouseX;
                U.ctxY = U.in->mouseY;
                U.deviceMenuOpen = false;
            }
        }
        IconId icon;
        Clay_Color col;
        file_icon_for(it->name, it->isDir, &icon, &col);
        Icon(icon, col, SF(18));
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                       .clip = { .horizontal = true } }) {
            CLAY_TEXT(STR(it->name), T(FONT_BODY, it->name[0] == '.' ? C_TEXT_DIM : C_TEXT));
            if (it->isLink) Icon(ICON_LINK, C_TEXT_MUTE, SF(12));
        }
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIXED(SF(78)) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
            if (!it->isDir) {
                char sz[32];
                fmt_size(it->size, sz, sizeof(sz));
                CLAY_TEXT(STR(sz), T(FONT_SMALL, C_TEXT_DIM));
            }
        }
        if (showDate) {
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIXED(SF(118)) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
                char tm[32];
                fmt_time(it->mtime, tm, sizeof(tm));
                CLAY_TEXT(STR(tm), T(FONT_SMALL, C_TEXT_MUTE));
            }
        }
    }
}

static void EmptyState(IconId icon, Clay_Color iconColor, const char *title, const char *body, int action) {
    CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) },
                               .padding = CLAY_PADDING_ALL(S(28)), .childGap = S(10),
                               .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(64)), CLAY_SIZING_FIXED(SF(64)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = C_PANEL2, .cornerRadius = CLAY_CORNER_RADIUS(SF(32)) }) {
            Icon(icon, iconColor, SF(32));
        }
        CLAY_TEXT(STR(title), T(FONT_TITLE, C_TEXT));
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIT(0, SF(380)) } } }) {
            Clay_TextElementConfig tc = TW(FONT_BODY, C_TEXT_DIM);
            tc.textAlignment = CLAY_TEXT_ALIGN_CENTER;
            CLAY_TEXT(STR(body), tc);
        }
        if (action == 1) {
            CLAY_AUTO_ID({ .layout = { .childGap = S(8) } }) {
                char adb[PLAT_PATH_MAX];
                core_get_adb_path(adb, sizeof(adb));
                if (!adb[0] || !plat_exists(adb)) {   // no adb at all: the setup helper downloads one
                    CLAY(CLAY_ID("GetAdb"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                        if (Button(_("Get adb..."), ICON_DOWNLOAD, BTN_PRIMARY, true)) ui_open_setup(UI_SETUP_ADB);
                    }
                }
                if (Button(_("Set adb path..."), ICON_PENCIL, BTN_SECONDARY, true))
                    open_input_modal(INPUT_ADB_PATH, _("Path to adb executable"), _("Full path to adb (adb.exe on Windows) from Android platform-tools."), "", _("Use this adb"));
            }
        }
    }
}

// Picks the next / previous phone (Ctrl+Tab, Ctrl+Shift+Tab, or a device tab click).
static void switch_device(int index) {
    if (index < 0 || index >= U.deviceCount || !strcmp(U.devices[index].serial, U.serial)) return;
    select_device(U.devices[index].serial);
    update_devices();
    set_status(false, _("Showing the files of %s"), device_display_name(&U.devices[index]));
}

static void cycle_device(int dir) {
    if (U.deviceCount < 2) return;
    int cur = 0;
    for (int i = 0; i < U.deviceCount; i++) if (!strcmp(U.devices[i].serial, U.serial)) cur = i;
    switch_device((cur + dir + U.deviceCount) % U.deviceCount);
}

// One tab per phone over the phone pane when more than one is connected. Only the
// selected phone's files are listed below; each phone keeps its own folder.
static void DeviceTabs(void) {
    CLAY(CLAY_ID("DeviceTabs"), {
        .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .padding = { S(8), S(8), S(8), 0 }, .childGap = S(2),
                    .childAlignment = { .y = CLAY_ALIGN_Y_BOTTOM } },
        .border = { .color = C_BORDER, .width = { 0, 0, 0, 1, 0 } },
        .clip = { .horizontal = true },
    }) {
        for (int i = 0; i < U.deviceCount; i++) {
            const AdbDevice *d = &U.devices[i];
            bool sel = !strcmp(d->serial, U.serial);
            const char *name = device_display_name(d);
            bool dup = false;   // two phones of the same model: tell them apart by serial
            for (int j = 0; j < U.deviceCount && !dup; j++) if (j != i && !strcmp(device_display_name(&U.devices[j]), name)) dup = true;
            CLAY(CLAY_IDI("DeviceTab", (uint32_t)i), {
                .layout = { .sizing = { CLAY_SIZING_FIT(0, SF(240)), CLAY_SIZING_FIXED(SF(34)) }, .padding = { S(12), S(12), 0, 0 }, .childGap = S(8),
                            .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                .backgroundColor = ACOL(sel ? C_PANEL2 : (Clay_Hovered() ? C_HOVER : C_TRANSPARENT)),
                .cornerRadius = { SF(8), SF(8), 0, 0 },
                .border = { .color = ACOL_BORDER(sel ? C_ACCENT : C_TRANSPARENT), .width = { 0, 0, 0, 2, 0 } },
                .clip = { .horizontal = true },
            }) {
                if (Clay_Hovered()) {
                    note_tooltip(FMT(_("%s  -  %s  (Ctrl+Tab: next phone)"), d->serial, d->state).chars);
                    U.cursor = MOUSE_CURSOR_POINTING_HAND;
                    if (U.in->mousePressed && !sel) switch_device(i);
                }
                Icon(ICON_PHONE, state_color(d->state), SF(15));
                CLAY_TEXT(STR(name), T(FONT_MEDIUM, sel ? C_TEXT : C_TEXT_DIM));
                if (dup) CLAY_TEXT(STR(d->serial), T(FONT_SMALL, C_TEXT_MUTE));
            }
        }
    }
}

static void FilePane(int paneIdx) {
    Pane *p = &U.panes[paneIdx];
    p->hoverRow = -1;
    p->hoverRowSeen = false;
    bool remote = paneIdx == PANE_REMOTE;
    bool isDropTarget = U.drag.active && U.drag.pane != paneIdx && Clay_PointerOver(pane_id(paneIdx));
    Clay_ElementData paneData = Clay_GetElementData(pane_id(paneIdx));
    bool narrow = paneData.found && paneData.boundingBox.width < SF(540);
    float rowH = roundf(SF(30));   // whole pixels: rows never straddle pixel boundaries

    CLAY(pane_id(paneIdx), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } },
        .backgroundColor = C_PANEL,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(12)),
        .border = { .color = isDropTarget ? C_ACCENT : (U.activePane == paneIdx ? g_theme.borderActive : C_BORDER), .width = CLAY_BORDER_OUTSIDE((uint16_t)(isDropTarget ? 2 : 1)) },
    }) {
        if (Clay_Hovered() && (U.in->mousePressed || U.in->rightPressed)) U.activePane = paneIdx;
        if (Clay_Hovered() && (U.in->backPressed || U.in->forwardPressed) && U.modal == MODAL_NONE && (!remote || U.deviceReady)) {
            U.activePane = paneIdx;
            pane_go(p, U.in->backPressed ? -1 : 1);
        }
        if (remote && U.deviceCount >= 2) DeviceTabs();

        // Header ------------------------------------------------------------
        const AdbDevice *dev = selected_device();
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(50)) }, .padding = { S(14), S(10), 0, 0 }, .childGap = S(4),
                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY_AUTO_ID({ .layout = { .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .sizing = { .width = CLAY_SIZING_GROW(0) } },
                           .clip = { .horizontal = true } }) {
                Icon(remote ? ICON_PHONE : ICON_COMPUTER, remote ? (dev ? state_color(dev->state) : C_TEXT_MUTE) : C_BLUE, SF(20));
                CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = S(1) } }) {
                    if (remote) CLAY_TEXT(dev ? STR(device_display_name(dev)) : STR(_("Phone")), T(FONT_MEDIUM, C_TEXT));
                    else CLAY_TEXT(STR(_("This computer")), T(FONT_MEDIUM, C_TEXT));
                    if (remote && U.deviceReady && U.info.valid) CLAY_TEXT(FMT(_("%s  -  Android %s (API %s)"), U.info.manufacturer, U.info.android, U.info.sdk), T(FONT_SMALL, C_TEXT_MUTE));
                    else if (!remote) CLAY_TEXT(STR(_("Local files")), T(FONT_SMALL, C_TEXT_MUTE));
                    else CLAY_TEXT(STR(_("Not connected")), T(FONT_SMALL, C_TEXT_MUTE));
                }
            }
            bool en = remote ? U.deviceReady : true;
            g_toolPane = paneIdx;
            if (IconButton(ICON_ARROW_LEFT, _("Back (Alt+Left)"), en && pane_can_go(p, -1), false)) pane_go(p, -1);
            if (IconButton(ICON_ARROW_RIGHT, _("Forward (Alt+Right)"), en && pane_can_go(p, 1), false)) pane_go(p, 1);
            if (IconButton(ICON_UP, _("Up one level (Backspace)"), en, false)) act_up(paneIdx);
            if (IconButton(ICON_HOME, remote ? _("Internal storage") : _("Home folder"), en, false)) pane_navigate(p, remote ? remote_home() : plat_home_dir());
            if (IconButton(ICON_REFRESH, _("Refresh (F5)"), en, false)) pane_refresh(p);
            if (IconButton(ICON_FOLDER_PLUS, _("New folder"), en, false)) act_new_folder(paneIdx);
            int selCount = pane_selected_count(p, NULL);
            if (remote) {
                if (IconButton(ICON_PENCIL, _("Rename (F2)"), en && selCount == 1, false)) act_rename_remote();
                if (IconButton(ICON_TRASH, _("Delete (Del)"), en && selCount > 0, false)) act_delete_remote();
            } else {
                if (IconButton(ICON_TRASH, TRASHS(_("Move to the Recycle Bin (Del)  -  Shift+Del deletes permanently"),
                                                  _("Move to the Trash (Del)  -  Shift+Del deletes permanently")),
                               selCount > 0 && !g_localDel && !plat_is_root_path(p->path), false))
                    act_delete_local(U.in->shift);
            }
            g_toolPane = -1;
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(8)), CLAY_SIZING_FIXED(1) } } }) {}
            if (remote) {
                if (Button(narrow ? "" : _("Download"), ICON_DOWNLOAD, BTN_SECONDARY, en && selCount > 0)) act_copy_to_other(PANE_REMOTE);
            } else {
                if (Button(narrow ? "" : _("Upload"), ICON_UPLOAD, BTN_PRIMARY, U.deviceReady && selCount > 0)) act_copy_to_other(PANE_LOCAL);
            }
        }

        if (remote && !U.deviceReady) {
            const AdbDevice *d = selected_device();
            if (!U.serverOk) {
                EmptyState(ICON_WARNING, C_WARN, _("adb is not available"),
                           U.adbErr[0] ? U.adbErr : _("Could not reach the adb server."), 1);
            } else if (d && (!strcmp(d->state, "unauthorized") || !strcmp(d->state, "authorizing"))) {
                EmptyState(ICON_PHONE, C_WARN, _("Waiting for authorization"),
                           _("Unlock your phone and tap \"Allow\" on the USB debugging prompt. Tick \"Always allow from this computer\" to skip this next time."), 0);
            } else if (d) {
                EmptyState(ICON_WARNING, C_DANGER, _("Device not ready"),
                           FMT(_("The device reports state \"%s\". Try reconnecting the cable or restarting adb."), d->state).chars, 0);
            } else {
                EmptyState(ICON_PHONE, C_TEXT_MUTE, _("No phone connected"),
                           _("Connect your Android phone with a USB cable and enable USB debugging (Settings > About phone > tap Build number 7 times, then Developer options > USB debugging)."), 0);
            }
        } else {
            PathBar(paneIdx);
            PlacesRow(paneIdx);

            // Column header
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(26)) }, .padding = { S(18), S(18), 0, 0 }, .childGap = S(10),
                                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = C_PANEL2,
                           .border = { .color = C_BORDER, .width = { 0, 0, 1, 1, 0 } } }) {
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(28), 0, 0, 0 } } }) {
                    CLAY_TEXT(STR(_("Name")), T(FONT_SMALL, C_TEXT_MUTE));
                }
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIXED(SF(78)) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
                    CLAY_TEXT(STR(_("Size")), T(FONT_SMALL, C_TEXT_MUTE));
                }
                if (!narrow) {
                    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIXED(SF(118)) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
                        CLAY_TEXT(STR(_("Modified")), T(FONT_SMALL, C_TEXT_MUTE));
                    }
                }
            }

            // List (virtualised)
            Clay_ScrollContainerData sd = Clay_GetScrollContainerData(pane_list_id(paneIdx));
            float viewH = sd.found ? sd.scrollContainerDimensions.height : SF(600);
            float scrollY = sd.found ? -sd.scrollPosition->y : 0;
            float pad = SF(6);
            int first = (int)floorf((scrollY - pad) / rowH) - 2;
            if (first < 0) first = 0;
            int last = first + (int)ceilf(viewH / rowH) + 5;
            if (last > p->visCount) last = p->visCount;
            CLAY(pane_list_id(paneIdx), {
                .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = { S(6), S(6), S(6), S(6) } },
                .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() },
            }) {
                if (first > 0) CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(first * rowH) } } }) {}
                for (int r = first; r < last; r++) FileRow(paneIdx, r, !narrow, rowH);
                if (last < p->visCount) CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED((p->visCount - last) * rowH) } } }) {}

                if (p->visCount == 0 && p->loaded) {
                    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(120)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
                        CLAY_TEXT(p->error[0] ? STR(p->error) : STR(_("This folder is empty")), T(FONT_BODY, C_TEXT_MUTE));
                    }
                } else if (!p->loaded && p->error[0]) {
                    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(120)) }, .padding = CLAY_PADDING_ALL(S(16)), .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
                        CLAY_TEXT(STR(p->error), TW(FONT_BODY, C_DANGER));
                    }
                }
                // click on empty space clears the selection
                if (Clay_Hovered() && !p->hoverRowSeen && U.modal == MODAL_NONE) {
                    if (U.in->mousePressed && !U.in->ctrl && !U.in->shift) {
                        for (int i = 0; i < p->count; i++) p->items[i].selected = false;
                        U.activePane = paneIdx;
                        p->editingPath = false;
                    }
                    if (U.in->rightPressed) {
                        for (int i = 0; i < p->count; i++) p->items[i].selected = false;
                        U.ctxOpen = true;
                        U.ctxJustOpened = true;
                        U.ctxPane = paneIdx;
                        U.ctxX = U.in->mouseX;
                        U.ctxY = U.in->mouseY;
                    }
                }
            }

            Scrollbar(pane_list_id(paneIdx));

            // Footer
            uint64_t selBytes = 0;
            int selCount = pane_selected_count(p, &selBytes);
            CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(30)) }, .padding = { S(14), S(14), 0, 0 }, .childGap = S(8),
                                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .border = { .color = C_BORDER, .width = { 0, 0, 1, 0, 0 } } }) {
                if (selCount > 0) {
                    char sz[32];
                    fmt_size(selBytes, sz, sizeof(sz));
                    if (selBytes > 0) CLAY_TEXT(FMT(_("%d of %d selected  -  %s"), selCount, p->visCount, sz), T(FONT_SMALL, C_TEXT_DIM));
                    else CLAY_TEXT(FMT(_("%d of %d selected"), selCount, p->visCount), T(FONT_SMALL, C_TEXT_DIM));
                } else {
                    CLAY_TEXT(FMT(_n("%d item", "%d items", p->visCount), p->visCount), T(FONT_SMALL, C_TEXT_MUTE));
                }
                // the hint gives way (clipped) when a translation is longer than the pane is wide
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_CENTER } },
                               .clip = { .horizontal = true } }) {
                    if (remote) CLAY_TEXT(STR(_("Drop files here to upload")), T(FONT_SMALL, C_TEXT_MUTE));
                    else CLAY_TEXT(STR(_("Drag to the phone panel to upload")), T(FONT_SMALL, C_TEXT_MUTE));
                }
            }
        }

        // Drop hint overlay while dragging over this pane
        if (isDropTarget) {
            CLAY_AUTO_ID({ .layout = { .padding = { S(14), S(14), S(8), S(8) }, .childGap = S(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = C_ACCENT, .cornerRadius = CLAY_CORNER_RADIUS(SF(18)),
                           .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .attachPoints = { CLAY_ATTACH_POINT_CENTER_BOTTOM, CLAY_ATTACH_POINT_CENTER_BOTTOM },
                                         .offset = { 0, -SF(44) }, .zIndex = 40, .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH } }) {
                Icon(remote ? ICON_UPLOAD : ICON_DOWNLOAD, C_ACCENT_TXT, SF(16));
                const char *target = p->path;
                if (p->hoverRow >= 0 && p->hoverRow < p->visCount && p->items[p->vis[p->hoverRow]].isDir) target = p->items[p->vis[p->hoverRow]].name;
                CLAY_TEXT(FMT(remote ? _("Upload to %s") : _("Download to %s"), path_basename(target)[0] ? path_basename(target) : target), T(FONT_MEDIUM, C_ACCENT_TXT));
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Layout: transfers panel
// ---------------------------------------------------------------------------
static IconId task_icon(TaskKind k) {
    switch (k) {
    case TASK_PUSH: return ICON_UPLOAD;
    case TASK_PULL: return ICON_DOWNLOAD;
    case TASK_INSTALL: return ICON_PACKAGE;
    case TASK_DRAG_EXPORT: return ICON_EXTERNAL;
    }
    return ICON_FILE;
}

static Clay_Color task_color(const TaskView *t) {
    switch (t->state) {
    case TS_DONE: return C_ACCENT;
    case TS_FAILED: return C_DANGER;
    case TS_CANCELLED: return C_TEXT_MUTE;
    case TS_RUNNING: return C_BLUE;
    default: return C_TEXT_DIM;
    }
}

static const char *task_state_label(TaskState s) {
    switch (s) {
    case TS_QUEUED: return _("Queued");
    case TS_RUNNING: return _("Running");
    case TS_DONE: return _("Done");
    case TS_FAILED: return _("Failed");
    case TS_CANCELLED: return _("Cancelled");
    }
    return "";
}

static void TaskRow(const TaskView *t, bool large) {
    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(12), S(10), S(large ? 12 : 7), S(large ? 12 : 7) }, .childGap = S(12),
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = large ? C_PANEL : (Clay_Hovered() ? C_HOVER : C_TRANSPARENT),
                   .cornerRadius = CLAY_CORNER_RADIUS(SF(8)),
                   .border = { .color = large ? C_BORDER : C_TRANSPARENT, .width = CLAY_BORDER_OUTSIDE((uint16_t)(large ? 1 : 0)) } }) {
        Clay_Color col = task_color(t);
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(large ? 40 : 28)), CLAY_SIZING_FIXED(SF(large ? 40 : 28)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = mix(C_PANEL2, col, 0.14f), .cornerRadius = CLAY_CORNER_RADIUS(SF(large ? 10 : 7)) }) {
            IconId ic = t->state == TS_DONE ? ICON_CHECK : t->state == TS_FAILED ? ICON_WARNING : task_icon(t->kind);
            if (large && t->kind == TASK_INSTALL && t->state != TS_DONE && t->state != TS_FAILED) ic = ICON_ANDROID;
            Icon(ic, col, SF(large ? 22 : 16));
        }
        CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(5) } }) {
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } }, .clip = { .horizontal = true } }) {
                    CLAY_TEXT(STR(t->title), T(FONT_MEDIUM, C_TEXT));
                }
                if (t->state == TS_RUNNING && t->total > 0) {
                    char a[32], b[32], sp[32];
                    fmt_size(t->done, a, sizeof(a));
                    fmt_size(t->total, b, sizeof(b));
                    fmt_speed(t->bytesPerSec, sp, sizeof(sp));
                    if (t->bytesPerSec > 0) CLAY_TEXT(FMT("%s / %s  -  %s", a, b, sp), T(FONT_SMALL, C_TEXT_DIM));
                    else CLAY_TEXT(FMT("%s / %s", a, b), T(FONT_SMALL, C_TEXT_DIM));
                } else {
                    Badge(task_state_label(t->state), col, mix(C_PANEL, col, 0.16f));
                }
            }
            if (t->state == TS_RUNNING || t->state == TS_QUEUED) {
                double frac = t->total ? (double)t->done / (double)t->total : 0;
                ProgressBar(frac, t->kind == TASK_INSTALL ? C_ACCENT : C_BLUE, SF(5));
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } }, .clip = { .horizontal = true } }) {
                    CLAY_TEXT(t->detail[0] ? STR(t->detail) : (t->state == TS_QUEUED ? STR(_("Waiting...")) : STR(_("Starting..."))), T(FONT_SMALL, C_TEXT_MUTE));
                }
            } else if (t->message[0]) {
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
                    CLAY_TEXT(STR(t->message), TW(FONT_SMALL, t->state == TS_FAILED ? g_theme.dangerText : C_TEXT_DIM));
                }
            }
        }
        if (t->state == TS_RUNNING || t->state == TS_QUEUED) {
            if (IconButton(ICON_CLOSE, _("Cancel"), true, false)) core_cancel_task(t->id);
        }
    }
}

// Tasks listed in the bottom panel. Finished drag exports are internal; installs
// have their own list on the Install tab.
static bool task_in_panel(const TaskView *t) {
    if (t->kind == TASK_DRAG_EXPORT && t->state == TS_DONE) return false;
    if (t->kind == TASK_INSTALL && U.tab == TAB_INSTALL) return false;
    return true;
}

static void TransfersPanel(void) {
    int shown = 0, activeShown = 0;
    for (int i = 0; i < U.taskCount; i++) {
        if (!task_in_panel(&U.tasks[i])) continue;
        shown++;
        if (U.tasks[i].state == TS_RUNNING || U.tasks[i].state == TS_QUEUED) activeShown++;
    }
    if (shown == 0) return;
    CLAY(CLAY_ID("Transfers"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(12), S(12), S(4), S(8) } },
        .backgroundColor = C_HEADER,
        .border = { .color = C_BORDER, .width = { 0, 0, 1, 0, 0 } },
    }) {
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(34)) }, .childGap = S(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY_AUTO_ID({ .layout = { .childGap = S(8), .padding = { S(4), S(8), S(4), S(4) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = Clay_Hovered() ? C_HOVER : C_TRANSPARENT, .cornerRadius = CLAY_CORNER_RADIUS(SF(6)) }) {
                if (Clay_Hovered()) { U.cursor = MOUSE_CURSOR_POINTING_HAND; if (U.in->mousePressed) U.transfersCollapsed = !U.transfersCollapsed; }
                Icon(U.transfersCollapsed ? ICON_CHEVRON_RIGHT : ICON_CHEVRON_DOWN, C_TEXT_DIM, SF(14));
                CLAY_TEXT(STR(_("Transfers")), T(FONT_MEDIUM, C_TEXT));
                if (activeShown > 0) Badge(FMT(_n("%d active", "%d active", activeShown), activeShown).chars, C_BLUE, g_theme.blueSoft);
            }
            // overall progress
            if (activeShown > 0) {
                uint64_t d = 0, tt = 0;
                for (int i = 0; i < U.taskCount; i++) if (task_in_panel(&U.tasks[i]) && (U.tasks[i].state == TS_RUNNING || U.tasks[i].state == TS_QUEUED)) { d += U.tasks[i].done; tt += U.tasks[i].total; }
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIXED(SF(180)) } } }) { ProgressBar(tt ? (double)d / (double)tt : 0, C_BLUE, SF(5)); }
            }
            Spacer();
            if (Button(_("Clear finished"), ICON_NONE, BTN_GHOST, activeShown < shown)) core_clear_finished();
        }
        if (!U.transfersCollapsed) {
            float listH = fminf((float)shown * SF(50), SF(190));
            CLAY(CLAY_ID("TransferList"), {
                .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(listH) }, .childGap = S(2) },
                .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() },
            }) {
                // newest first
                for (int i = U.taskCount - 1; i >= 0; i--) {
                    if (task_in_panel(&U.tasks[i])) TaskRow(&U.tasks[i], false);
                }
            }
            Scrollbar(CLAY_ID("TransferList"));
        }
    }
}

// ---------------------------------------------------------------------------
// Layout: install page
// ---------------------------------------------------------------------------
static void InstallPage(void) {
    const AdbDevice *dev = selected_device();
    CLAY(CLAY_ID("InstallPage"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(16)), .childGap = S(16) },
    }) {
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(16) } }) {
            // Drop zone
            float pulse = anim_on() ? 0.5f + 0.5f * sinf((float)U.time * 2.2f) : 0.0f;
            CLAY(CLAY_ID("InstallDrop"), {
                .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(SF(300)) }, .padding = CLAY_PADDING_ALL(S(24)),
                            .childGap = S(12), .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                .backgroundColor = Clay_Hovered() ? g_theme.dropHover : C_PANEL,
                .cornerRadius = CLAY_CORNER_RADIUS(SF(16)),
                .border = { .color = mix(C_ACCENT_DK, C_ACCENT, U.deviceReady ? pulse * 0.6f : 0.0f), .width = CLAY_BORDER_OUTSIDE(2) },
            }) {
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(84)), CLAY_SIZING_FIXED(SF(84)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                               .backgroundColor = g_theme.accentSoft, .cornerRadius = CLAY_CORNER_RADIUS(SF(42)) }) {
                    Icon(ICON_ANDROID, C_ACCENT, SF(46));
                }
                CLAY_TEXT(STR(_("Drop APK / XAPK files here")), T(FONT_HUGE, C_TEXT));
                if (dev && U.deviceReady) CLAY_TEXT(FMT(_("They will be installed on %s"), device_display_name(dev)), T(FONT_BODY, C_TEXT_DIM));
                else CLAY_TEXT(STR(_("Connect a phone with USB debugging enabled to install")), T(FONT_BODY, C_WARN));
                CLAY_TEXT(STR(_("Supports .apk, .xapk (with OBB data), .apks and unencrypted .apkm bundles")), T(FONT_SMALL, C_TEXT_MUTE));
                CLAY_AUTO_ID({ .layout = { .padding = { 0, 0, S(6), 0 }, .childGap = S(8) } }) {
                    if (Button(_("Install from path..."), ICON_PENCIL, BTN_SECONDARY, U.deviceReady))
                        open_input_modal(INPUT_INSTALL_PATH, _("Install from path"), _("Paste the full path of an .apk / .xapk / .apks file on this computer."), "", _("Install"));
                    if (Button(_("Browse in Files tab"), ICON_FILES, BTN_GHOST, true)) set_tab(TAB_FILES);
                }
            }
            // Options card
            CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_FIXED(SF(330)), CLAY_SIZING_FIT(SF(300)) }, .padding = CLAY_PADDING_ALL(S(14)), .childGap = S(4) },
                           .backgroundColor = C_PANEL, .cornerRadius = CLAY_CORNER_RADIUS(SF(16)),
                           .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) } }) {
                CLAY_AUTO_ID({ .layout = { .padding = { S(8), S(8), S(2), S(8) } } }) { CLAY_TEXT(STR(_("Install options")), T(FONT_TITLE, C_TEXT)); }
                if (Checkbox(U.installFlags & INSTALL_REPLACE, _("Replace existing app (-r)"), _("Update an installed app, keeping its data"))) U.installFlags ^= INSTALL_REPLACE;
                if (Checkbox(U.installFlags & INSTALL_DOWNGRADE, _("Allow downgrade (-d)"), _("Install an older version over a newer one"))) U.installFlags ^= INSTALL_DOWNGRADE;
                if (Checkbox(U.installFlags & INSTALL_GRANT, _("Grant all permissions (-g)"), _("Grant every runtime permission on install"))) U.installFlags ^= INSTALL_GRANT;
                if (Checkbox(U.installFlags & INSTALL_TEST, _("Allow test packages (-t)"), NULL)) U.installFlags ^= INSTALL_TEST;
                VSpacer();
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(10)), .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                               .backgroundColor = C_PANEL2, .cornerRadius = CLAY_CORNER_RADIUS(SF(10)) }) {
                    Icon(ICON_PHONE, dev ? state_color(dev->state) : C_TEXT_MUTE, SF(20));
                    CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = S(2) } }) {
                        CLAY_TEXT(STR(_("Target device")), T(FONT_SMALL, C_TEXT_MUTE));
                        CLAY_TEXT(dev ? STR(device_display_name(dev)) : STR(_("None")), T(FONT_MEDIUM, C_TEXT));
                        if (dev && U.info.valid) CLAY_TEXT(FMT(_("Android %s  -  %s"), U.info.android, U.info.abi), T(FONT_SMALL, C_TEXT_MUTE));
                    }
                }
            }
        }

        // Install queue
        int installs = 0;
        for (int i = 0; i < U.taskCount; i++) if (U.tasks[i].kind == TASK_INSTALL) installs++;
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY_TEXT(STR(_("Installations")), T(FONT_TITLE, C_TEXT));
            if (installs) Badge(FMT("%d", installs).chars, C_TEXT_DIM, C_PANEL3);
            Spacer();
            int finishedInstalls = 0;
            for (int i = 0; i < U.taskCount; i++) if (U.tasks[i].kind == TASK_INSTALL && U.tasks[i].state >= TS_DONE) finishedInstalls++;
            if (finishedInstalls && Button(_("Clear finished"), ICON_NONE, BTN_GHOST, true)) core_clear_finished();
        }
        CLAY(CLAY_ID("InstallList"), {
            .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childGap = S(8) },
            .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() },
        }) {
            if (installs == 0) {
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(70)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                               .backgroundColor = C_PANEL, .cornerRadius = CLAY_CORNER_RADIUS(SF(10)) }) {
                    CLAY_TEXT(STR(_("Nothing installed yet. Dropped packages will show up here.")), T(FONT_BODY, C_TEXT_MUTE));
                }
            }
            for (int i = U.taskCount - 1; i >= 0; i--) if (U.tasks[i].kind == TASK_INSTALL) TaskRow(&U.tasks[i], true);
        }
        Scrollbar(CLAY_ID("InstallList"));
    }
}

// ---------------------------------------------------------------------------
// Layout: apps page
// ---------------------------------------------------------------------------
static bool MenuItem(IconId icon, const char *label, const char *shortcut, bool enabled, bool danger);
static void MenuSeparator(void);
static int app_vis_cmp(const void *a, const void *b) {
    return applist_cmp(&U.apps[*(const int *)a], &U.apps[*(const int *)b]);
}

// Filters (system apps, search) and sorts the list for display.
static void apps_rebuild_visible(void) {
    U.appVisDirty = false;
    str_copy(U.appSearchShown, sizeof(U.appSearchShown), U.appSearch.buf);
    free(U.appVis);
    U.appVis = U.appCount > 0 ? (int *)malloc(sizeof(int) * (size_t)U.appCount) : NULL;
    U.appVisCount = 0;
    char q[256];
    str_copy(q, sizeof(q), U.appSearch.buf);
    str_trim(q);
    for (int i = 0; i < U.appCount && U.appVis; i++) {
        const AppEntry *e = &U.apps[i];
        if (e->system && !g_settings.appsShowSystem) continue;
        if (!applist_matches(e, q)) continue;
        U.appVis[U.appVisCount++] = i;
    }
    if (U.appVisCount > 1) qsort(U.appVis, (size_t)U.appVisCount, sizeof(int), app_vis_cmp);
}

static int app_selected_row(void) {
    if (!U.appSel[0]) return -1;
    for (int r = 0; r < U.appVisCount; r++) if (!strcmp(U.apps[U.appVis[r]].pkg, U.appSel)) return r;
    return -1;
}

static const AppEntry *app_selected(void) {
    int r = app_selected_row();
    return r >= 0 ? &U.apps[U.appVis[r]] : NULL;
}

// Loads the list when the Apps tab shows another phone than last time, picks up
// new snapshots and the results of app actions.
static void apps_poll(void) {
    if (U.tab == TAB_APPS && U.deviceReady && strcmp(U.appsReqSerial, U.serial) != 0) {
        str_copy(U.appsReqSerial, sizeof(U.appsReqSerial), U.serial);
        U.appSel[0] = 0;
        apps_refresh(U.serial);
    }
    AppEntry *items = NULL;
    int count = 0;
    if (apps_snapshot(&U.appsGen, &items, &count, &U.appsSt)) {
        free(U.apps);
        U.apps = items;
        U.appCount = count;
        U.appVisDirty = true;
    }
    if (U.appVisDirty || strcmp(U.appSearchShown, U.appSearch.buf) != 0) apps_rebuild_visible();
    AppsResult r;
    while (apps_take_result(&r)) {
        set_status(!r.ok, "%s", r.message);
        if (r.refresh && U.appsReqSerial[0]) apps_refresh(U.appsReqSerial);
    }
}

static void act_app(AppAction action) {
    const AppEntry *e = app_selected();
    if (!e || !require_device()) return;
    const char *name = applist_display_name(e);
    char msg[1024];
    switch (action) {
    case APP_UNINSTALL:
    case APP_UNINSTALL_SYSTEM:
        str_copy(U.confirmPkg, sizeof(U.confirmPkg), e->pkg);
        str_copy(U.confirmPkgName, sizeof(U.confirmPkgName), name);
        if (e->system) {
            snprintf(msg, sizeof(msg), _("Remove the system app \"%s\" (%s) for the phone's user? It stays in the phone's system files and comes back after a factory reset. Removing system apps can break other apps or features."), name, e->pkg);
            open_confirm_modal(CONFIRM_UNINSTALL_SYSTEM_APP, _("Uninstall system app"), msg, _("Uninstall"), NULL, 0);
        } else {
            snprintf(msg, sizeof(msg), _("Uninstall \"%s\" (%s) from the phone? Its data is deleted too."), name, e->pkg);
            open_confirm_modal(CONFIRM_UNINSTALL_APP, _("Uninstall app"), msg, _("Uninstall"), NULL, 0);
        }
        return;
    case APP_DISABLE:
        str_copy(U.confirmPkg, sizeof(U.confirmPkg), e->pkg);
        str_copy(U.confirmPkgName, sizeof(U.confirmPkgName), name);
        snprintf(msg, sizeof(msg), _("Disable \"%s\" (%s)? It disappears from the phone and cannot run until it is enabled again."), name, e->pkg);
        open_confirm_modal(CONFIRM_DISABLE_APP, _("Disable app"), msg, _("Disable"), NULL, 0);
        return;
    default:
        break;
    }
    apps_action(U.serial, e->pkg, name, action, P_local()->path);
    if (action == APP_SAVE_APK) set_status(false, _("Looking for the APK files of %s..."), name);
}

static void app_copy_package(void) {
    const AppEntry *e = app_selected();
    if (!e) return;
    SetClipboardText(e->pkg);
    set_status(false, _("Copied %s"), e->pkg);
}

// Round badge with the first letter of the app's name, in a colour picked from its package.
static void AppAvatar(const AppEntry *e, float size) {
    const Clay_Color palette[] = { g_theme.fileImage, g_theme.fileVideo, g_theme.fileAudio, g_theme.fileApk, g_theme.fileArchive,
                                   g_theme.fileDoc, g_theme.fileText, g_theme.blue, g_theme.accent, g_theme.warn };
    uint32_t h = 2166136261u;
    for (const char *p = e->pkg; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    Clay_Color c = palette[h % ARRAY_COUNT(palette)];
    Clay_Color bg = c;
    bg.a = g_theme.dark ? 46 : 38;
    const char *name = applist_display_name(e);
    int n = 1;
    unsigned char b0 = (unsigned char)name[0];
    if (b0 >= 0xF0) n = 4; else if (b0 >= 0xE0) n = 3; else if (b0 >= 0xC0) n = 2;
    char letter[8] = { 0 };
    for (int i = 0; i < n && name[i]; i++) letter[i] = name[i];
    if (n == 1 && letter[0] >= 'a' && letter[0] <= 'z') letter[0] = (char)(letter[0] - 'a' + 'A');
    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = bg, .cornerRadius = CLAY_CORNER_RADIUS(size * 0.3f) }) {
        if (e->label[0]) CLAY_TEXT(STR(letter), T(FONT_TITLE, c));
        else Icon(ICON_ANDROID, c, size * 0.55f);   // no name: a package without a screen
    }
}

static void open_app_ctx(void) {
    U.appCtxOpen = true;
    U.appCtxJustOpened = true;
    U.appCtxX = U.in->mouseX;
    U.appCtxY = U.in->mouseY;
    U.deviceMenuOpen = false;
}

static void AppRow(int row, float rowH, bool narrow) {
    const AppEntry *e = &U.apps[U.appVis[row]];
    bool sel = !strcmp(e->pkg, U.appSel);
    Clay_ElementId actsId = CLAY_IDI("AppActs", (uint32_t)row);
    CLAY(CLAY_IDI("AppRow", (uint32_t)row), {
        .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(rowH) }, .padding = { S(10), S(10), 0, 0 }, .childGap = S(12),
                    .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = ACOL(sel ? (Clay_Hovered() ? C_SEL_HOVER : C_SEL) : (Clay_Hovered() ? C_HOVER : ((row & 1) ? g_theme.rowStripe : C_TRANSPARENT))),
        .cornerRadius = CLAY_CORNER_RADIUS(SF(8)),
    }) {
        bool hot = Clay_Hovered();
        if (hot && U.modal == MODAL_NONE && !U.appCtxOpen) {
            if (U.in->mousePressed && !Clay_PointerOver(actsId)) {
                bool dbl = U.appLastClickRow == row && sel && U.time - U.appLastClick < 0.42;
                str_copy(U.appSel, sizeof(U.appSel), e->pkg);
                U.appLastClick = dbl ? 0 : U.time;
                U.appLastClickRow = row;
                if (dbl) act_app(APP_OPEN);
            }
            if (U.in->rightPressed) {
                str_copy(U.appSel, sizeof(U.appSel), e->pkg);
                open_app_ctx();
            }
        }
        AppAvatar(e, SF(34));
        CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(2) },
                       .clip = { .horizontal = true } }) {
            CLAY_TEXT(STR(applist_display_name(e)), T(FONT_MEDIUM, e->disabled ? C_TEXT_DIM : C_TEXT));
            if (e->label[0]) CLAY_TEXT(STR(e->pkg), T(FONT_SMALL, C_TEXT_MUTE));
        }
        if (e->disabled) Badge(_c("app", "Disabled"), C_WARN, C_PANEL3);
        if (e->system) Badge(_c("app", "System"), C_TEXT_DIM, C_PANEL3);
        // quick actions on the selected / hovered row
        CLAY(actsId, { .layout = { .childGap = S(2), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            if ((sel || hot) && !narrow) {
                bool selectFirst = false;
                g_toolPane = 1000 + row;   // stable ids "Tool" (1000 + row) * 100 + icon for scripted tests
                AppAction a = (AppAction)-1;
                if (IconButton(ICON_PLAY, _("Open on the phone (Enter)"), !e->disabled, false)) a = APP_OPEN;
                if (IconButton(ICON_NAV_RECENTS, _("Force stop"), true, false)) a = APP_STOP;
                if (IconButton(ICON_DOWNLOAD, _("Save the APK to the computer panel's folder"), true, false)) a = APP_SAVE_APK;
                if (IconButton(ICON_TRASH, e->system ? _("Uninstall for the phone's user (Del)") : _("Uninstall (Del)"), true, false)) a = e->system ? APP_UNINSTALL_SYSTEM : APP_UNINSTALL;
                g_toolPane = -1;
                if ((int)a >= 0) { str_copy(U.appSel, sizeof(U.appSel), e->pkg); selectFirst = true; }
                if (selectFirst) act_app(a);
            }
        }
    }
}

// Small inline check box (a label next to it, as wide as needed).
static bool InlineCheck(Clay_ElementId id, bool value, const char *label) {
    bool clicked = false;
    CLAY(id, { .layout = { .sizing = { .height = CLAY_SIZING_FIXED(SF(36)) }, .padding = { S(10), S(12), 0, 0 }, .childGap = S(9),
                           .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ACOL(Clay_Hovered() ? C_HOVER : C_TRANSPARENT),
               .cornerRadius = CLAY_CORNER_RADIUS(SF(8)) }) {
        if (Clay_Hovered()) { U.cursor = MOUSE_CURSOR_POINTING_HAND; if (U.in->mousePressed) clicked = true; }
        CheckBoxSquare(value);
        CLAY_TEXT(STR(label), T(FONT_BODY, C_TEXT));
    }
    return clicked;
}

static void AppsPage(void) {
    const AppEntry *selApp = app_selected();
    CLAY(CLAY_ID("AppsPage"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(16)), .childGap = S(12) },
    }) {
        // toolbar: search, system apps, refresh
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY(CLAY_ID("AppSearch"), { .layout = { .sizing = { .width = CLAY_SIZING_FIT(SF(200), SF(360)) }, .childGap = S(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                Icon(ICON_SEARCH, C_TEXT_DIM, SF(18));
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIXED(SF(300)) } } }) {
                    g_tfPlaceholder = _("Search apps");
                    tf_render(&U.appSearch, U.modal == MODAL_NONE && !U.appCtxOpen, SF(36));
                    g_tfPlaceholder = NULL;
                }
            }
            if (InlineCheck(CLAY_ID("ShowSystemApps"), g_settings.appsShowSystem, _("Show system apps"))) {
                g_settings.appsShowSystem = !g_settings.appsShowSystem;
                U.appVisDirty = true;
                settings_touch();
            }
            Spacer();
            if (U.appsSt.labelsLoading) {
                Spinner(SF(16), C_TEXT_DIM);
                CLAY_TEXT(STR(_("Reading app names...")), T(FONT_SMALL, C_TEXT_MUTE));
            }
            if (Button(_("Refresh"), ICON_REFRESH, BTN_SECONDARY, U.deviceReady && !U.appsSt.loading) && U.deviceReady) {
                str_copy(U.appsReqSerial, sizeof(U.appsReqSerial), U.serial);
                apps_refresh(U.serial);
            }
        }

        CLAY(CLAY_ID("AppsCard"), {
            .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } },
            .backgroundColor = C_PANEL,
            .cornerRadius = CLAY_CORNER_RADIUS(SF(12)),
            .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        }) {
            bool listed = U.appsSt.loaded && !strcmp(U.appsSt.serial, U.serial);
            if (!U.deviceReady) {
                EmptyState(ICON_PHONE, C_TEXT_MUTE, _("No phone connected"), _("Connect a phone with USB debugging enabled to see its apps."), 0);
            } else if (!listed && U.appsSt.error[0] && !U.appsSt.loading) {
                EmptyState(ICON_WARNING, C_DANGER, _("Could not read the app list"), U.appsSt.error, 0);
            } else if (!listed) {
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childGap = S(10),
                                           .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
                    Spinner(SF(20), C_ACCENT);
                    CLAY_TEXT(STR(_("Reading the app list...")), T(FONT_BODY, C_TEXT_DIM));
                }
            } else {
                Clay_ElementData card = Clay_GetElementData(CLAY_ID("AppsCard"));
                bool narrow = card.found && card.boundingBox.width < SF(520);
                float rowH = roundf(SF(52));
                Clay_ScrollContainerData sd = Clay_GetScrollContainerData(CLAY_ID("AppsList"));
                float viewH = sd.found ? sd.scrollContainerDimensions.height : SF(600);
                float scrollY = sd.found ? -sd.scrollPosition->y : 0;
                float pad = SF(6);
                int first = (int)floorf((scrollY - pad) / rowH) - 2;
                if (first < 0) first = 0;
                int last = first + (int)ceilf(viewH / rowH) + 5;
                if (last > U.appVisCount) last = U.appVisCount;
                CLAY(CLAY_ID("AppsList"), {
                    .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(6)) },
                    .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() },
                }) {
                    if (first > 0) CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(first * rowH) } } }) {}
                    for (int r = first; r < last; r++) AppRow(r, rowH, narrow);
                    if (last < U.appVisCount) CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED((U.appVisCount - last) * rowH) } } }) {}
                    if (U.appVisCount == 0) {
                        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(120)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
                            if (U.appSearch.buf[0]) CLAY_TEXT(FMT(_("No app matches \"%s\""), U.appSearch.buf), T(FONT_BODY, C_TEXT_MUTE));
                            else CLAY_TEXT(STR(_("No apps to show")), T(FONT_BODY, C_TEXT_MUTE));
                        }
                    }
                }
                Scrollbar(CLAY_ID("AppsList"));
                if (U.appScrollToSel) {
                    U.appScrollToSel = false;
                    int r = app_selected_row();
                    if (r >= 0 && sd.found) {
                        float top = pad + r * rowH, bottom = top + rowH, scroll = scrollY;
                        if (top < scroll) scroll = top - pad;
                        else if (bottom > scroll + viewH) scroll = bottom - viewH + pad;
                        sd.scrollPosition->y = -fmaxf(0, scroll);
                    }
                }
                // footer
                int total = 0;
                for (int i = 0; i < U.appCount; i++) if (!U.apps[i].system || g_settings.appsShowSystem) total++;
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(30)) }, .padding = { S(14), S(14), 0, 0 }, .childGap = S(8),
                                           .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                               .border = { .color = C_BORDER, .width = { 0, 0, 1, 0, 0 } } }) {
                    if (U.appVisCount != total) CLAY_TEXT(FMT(_n("%d of %d app", "%d of %d apps", total), U.appVisCount, total), T(FONT_SMALL, C_TEXT_DIM));
                    else CLAY_TEXT(FMT(_n("%d app", "%d apps", total), total), T(FONT_SMALL, C_TEXT_MUTE));
                    if (U.appsSt.loading) Spinner(SF(14), C_TEXT_DIM);
                    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_CENTER } },
                                   .clip = { .horizontal = true } }) {
                        if (selApp && selApp->apk[0]) CLAY_TEXT(STR(selApp->apk), T(FONT_SMALL, C_TEXT_MUTE));
                        else CLAY_TEXT(STR(_("Double-click opens an app - right-click for more")), T(FONT_SMALL, C_TEXT_MUTE));
                    }
                }
            }
        }
    }
}

static void AppContextMenu(void) {
    if (!U.appCtxOpen) return;
    const AppEntry *e = app_selected();
    if (!e || U.tab != TAB_APPS) { U.appCtxOpen = false; return; }
    CLAY(CLAY_ID("AppCtxBackdrop"), {
        .layout = { .sizing = { CLAY_SIZING_FIXED(U.in->windowW), CLAY_SIZING_FIXED(U.in->windowH) } },
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 80 },
    }) {
        if (Clay_Hovered() && (U.in->mousePressed || U.in->rightPressed) && !U.appCtxJustOpened && !Clay_PointerOver(CLAY_ID("AppCtxMenu"))) U.appCtxOpen = false;
    }
    Clay_ElementData md = Clay_GetElementData(CLAY_ID("AppCtxMenu"));
    float mw = md.found ? md.boundingBox.width : SF(260), mh = md.found ? md.boundingBox.height : SF(300);
    float x = U.appCtxX, y = U.appCtxY;
    if (x + mw > U.in->windowW - 4) x = U.in->windowW - mw - 4;
    if (y + mh > U.in->windowH - 4) y = U.in->windowH - mh - 4;
    if (x < 4) x = 4;
    if (y < 4) y = 4;
    CLAY(CLAY_ID("AppCtxMenu"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_FIXED(SF(270)) }, .padding = CLAY_PADDING_ALL(S(5)), .childGap = S(1) },
        .backgroundColor = C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(10)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .offset = { x, y }, .zIndex = 81 },
    }) {
        bool en = U.deviceReady;
        int act = -1;
        CLAY_AUTO_ID({ .layout = { .padding = { S(10), S(10), S(6), S(6) }, .sizing = { .width = CLAY_SIZING_GROW(0) } }, .clip = { .horizontal = true } }) {
            CLAY_TEXT(STR(applist_display_name(e)), T(FONT_MEDIUM, C_TEXT_DIM));
        }
        MenuSeparator();
        if (MenuItem(ICON_PLAY, _("Open on the phone"), _c("key", "Enter"), en && !e->disabled, false)) act = APP_OPEN;
        if (MenuItem(ICON_NAV_RECENTS, _("Force stop"), NULL, en, false)) act = APP_STOP;
        if (MenuItem(ICON_INFO, _("App info on the phone"), NULL, en, false)) act = APP_INFO;
        if (MenuItem(ICON_DOWNLOAD, _("Save APK to computer"), NULL, en, false)) act = APP_SAVE_APK;
        if (MenuItem(ICON_FILES, _("Copy package name"), NULL, true, false)) { app_copy_package(); U.appCtxOpen = false; }
        MenuSeparator();
        if (e->disabled) { if (MenuItem(ICON_POWER, _("Enable"), NULL, en, false)) act = APP_ENABLE; }
        else if (MenuItem(ICON_POWER, _("Disable"), NULL, en, false)) act = APP_DISABLE;
        if (MenuItem(ICON_TRASH, e->system ? _("Uninstall for the phone's user") : _("Uninstall"), _("Del"), en, true))
            act = e->system ? APP_UNINSTALL_SYSTEM : APP_UNINSTALL;
        if (act >= 0) { U.appCtxOpen = false; act_app((AppAction)act); }
    }
    U.appCtxJustOpened = false;
}

// Keys on the Apps tab: typing searches, arrows pick an app, Enter opens it.
static void apps_keyboard(const UiInput *in) {
    if (U.appCtxOpen) { if (in->kEscape) U.appCtxOpen = false; return; }
    if (in->kF5 && U.deviceReady) { str_copy(U.appsReqSerial, sizeof(U.appsReqSerial), U.serial); apps_refresh(U.serial); return; }
    if (in->kEscape) { tf_set(&U.appSearch, ""); return; }
    if (in->kEnter) { act_app(APP_OPEN); return; }
    if (in->kDelete && U.appSearch.cursor >= (int)strlen(U.appSearch.buf) && !U.appSearch.selAll) {   // nothing for Delete to erase
        const AppEntry *e = app_selected();
        if (e) act_app(e->system ? APP_UNINSTALL_SYSTEM : APP_UNINSTALL);
        return;
    }
    if (in->ctrl && in->kC && app_selected()) { app_copy_package(); return; }
    int move = 0;
    if (in->kUp) move = -1;
    if (in->kDown) move = 1;
    if (in->kPageUp) move = -10;
    if (in->kPageDown) move = 10;
    if (move && U.appVisCount > 0) {
        int r = app_selected_row();
        r = r < 0 ? (move > 0 ? 0 : U.appVisCount - 1) : r + move;
        if (r < 0) r = 0;
        if (r >= U.appVisCount) r = U.appVisCount - 1;
        str_copy(U.appSel, sizeof(U.appSel), U.apps[U.appVis[r]].pkg);
        U.appScrollToSel = true;
        return;
    }
    tf_handle(&U.appSearch, in);
}

// ---------------------------------------------------------------------------
// Layout: overlays
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Layout: settings page
// ---------------------------------------------------------------------------
static void apply_zoom(float z) {
    if (z < 0.7f) z = 0.7f;
    if (z > 2.0f) z = 2.0f;
    U.zoom = roundf(z * 10.0f) / 10.0f;
    U.pendingScale = U.dpi * U.zoom;
    U.zoomChanged = true;
}

// Segmented control. Segments get ids "Seg" (group * 10 + index) for scripted tests.
// Returns the clicked index or -1.
static int Segmented(uint32_t group, const char *const *labels, const IconId *icons, int count, int current) {
    int clicked = -1;
    CLAY_AUTO_ID({ .layout = { .childGap = S(3), .padding = CLAY_PADDING_ALL(S(3)), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = C_PANEL2, .cornerRadius = CLAY_CORNER_RADIUS(SF(10)),
                   .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) } }) {
        for (int i = 0; i < count; i++) {
            bool active = i == current;
            CLAY(CLAY_IDI("Seg", group * 10 + (uint32_t)i), {
                .layout = { .sizing = { .height = CLAY_SIZING_FIXED(SF(30)) }, .padding = { S(12), S(13), 0, 0 }, .childGap = S(7),
                            .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                .backgroundColor = ACOL(active ? (g_theme.dark ? C_PANEL3 : C_PANEL) : (Clay_Hovered() ? C_HOVER : C_TRANSPARENT)),
                .cornerRadius = CLAY_CORNER_RADIUS(SF(7)),
                .border = { .color = ACOL_BORDER(active ? C_BORDER : C_TRANSPARENT), .width = CLAY_BORDER_OUTSIDE(1) },
            }) {
                if (Clay_Hovered()) {
                    U.cursor = MOUSE_CURSOR_POINTING_HAND;
                    if (U.in->mousePressed && !active) clicked = i;
                }
                if (icons) Icon(icons[i], active ? C_ACCENT : C_TEXT_DIM, SF(16));
                CLAY_TEXT(STR(labels[i]), T(FONT_MEDIUM, active ? C_TEXT : C_TEXT_DIM));
            }
        }
    }
    return clicked;
}

static void SettingsCardTitle(IconId icon, const char *title) {
    CLAY_AUTO_ID({ .layout = { .childGap = S(10), .padding = { S(8), 0, 0, S(6) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(30)), CLAY_SIZING_FIXED(SF(30)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = g_theme.accentSoft, .cornerRadius = CLAY_CORNER_RADIUS(SF(8)) }) {
            Icon(icon, C_ACCENT, SF(17));
        }
        CLAY_TEXT(STR(title), T(FONT_TITLE, C_TEXT));
    }
}

// Left half of a settings row: title + description.
static void SettingLabel(const char *title, const char *desc) {
    CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = S(3), .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
        CLAY_TEXT(STR(title), T(FONT_MEDIUM, C_TEXT));
        if (desc && desc[0]) CLAY_TEXT(STR(desc), TW(FONT_SMALL, C_TEXT_MUTE));
    }
}

#define SETTINGS_CARD(name) \
    CLAY(CLAY_ID(name), { .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, \
                                      .padding = CLAY_PADDING_ALL(S(16)), .childGap = S(6) }, \
                          .backgroundColor = C_PANEL, .cornerRadius = CLAY_CORNER_RADIUS(SF(14)), \
                          .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) } })

#define SETTING_ROW \
    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(8), S(8), S(9), S(9) }, .childGap = S(16), \
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } })

// Miniature window drawn in palette p: header strip, a panel with text lines and
// file-type dots, an accent button.
static void ThemePreview(const Theme *p, Clay_CornerRadius radius) {
    CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } },
                   .backgroundColor = p->bg, .cornerRadius = radius }) {
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(13)) }, .padding = { S(7), S(7), 0, 0 }, .childGap = S(4),
                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = p->header, .cornerRadius = { radius.topLeft, radius.topRight, 0, 0 } }) {
            for (int i = 0; i < 3; i++)
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(4)), CLAY_SIZING_FIXED(SF(4)) } }, .backgroundColor = p->textMute,
                               .cornerRadius = CLAY_CORNER_RADIUS(SF(2)) }) {}
        }
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(6)) } }) {
            CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) },
                                       .padding = { S(7), S(7), S(6), S(6) }, .childGap = S(5) },
                           .backgroundColor = p->panel, .cornerRadius = CLAY_CORNER_RADIUS(SF(4)),
                           .border = { .color = p->border, .width = CLAY_BORDER_OUTSIDE(1) } }) {
                const Clay_Color dots[] = { p->folder, p->fileImage, p->fileVideo, p->fileApk, p->fileDoc };
                CLAY_AUTO_ID({ .layout = { .childGap = S(4), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                    for (int i = 0; i < 5; i++)
                        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(i ? 7 : 10)), CLAY_SIZING_FIXED(SF(7)) } }, .backgroundColor = dots[i],
                                       .cornerRadius = CLAY_CORNER_RADIUS(SF(2)) }) {}
                }
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_PERCENT(0.78f), CLAY_SIZING_FIXED(SF(4)) } }, .backgroundColor = p->text,
                               .cornerRadius = CLAY_CORNER_RADIUS(SF(2)) }) {}
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_PERCENT(0.52f), CLAY_SIZING_FIXED(SF(4)) } }, .backgroundColor = p->textMute,
                               .cornerRadius = CLAY_CORNER_RADIUS(SF(2)) }) {}
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
                    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(24)), CLAY_SIZING_FIXED(SF(8)) } }, .backgroundColor = p->accent,
                                   .cornerRadius = CLAY_CORNER_RADIUS(SF(3)) }) {}
                }
            }
        }
    }
}

// Theme picker: cards with a preview of every palette, in rows of three. Card ids
// are "Seg" 10 + mode, like the segmented control they replace.
// Theme cards get ids idName (idBase + mode) for scripted tests.
static void ThemeGallery(const char *idName, uint32_t idBase) {
    const int perRow = 3;
    Clay_String idStr = { .isStaticallyAllocated = true, .length = (int32_t)strlen(idName), .chars = idName };
    CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(10) } }) {
        for (int row = 0; row * perRow < THEME_MODE_COUNT; row++) {
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(10) } }) {
                for (int m = row * perRow; m < row * perRow + perRow && m < THEME_MODE_COUNT; m++) {
                    bool active = g_settings.theme == m;
                    CLAY(CLAY_SIDI(idStr, idBase + (uint32_t)m), {
                        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(5)),
                                    .childGap = S(6) },
                        .backgroundColor = ACOL(active ? g_theme.accentSoft : (Clay_Hovered() ? C_HOVER : C_PANEL2)),
                        .cornerRadius = CLAY_CORNER_RADIUS(SF(11)),
                        .border = { .color = ACOL_BORDER(active ? C_ACCENT : (Clay_Hovered() ? g_theme.borderActive : C_BORDER)),
                                    .width = CLAY_BORDER_OUTSIDE((uint16_t)(active ? 2 : 1)) },
                    }) {
                        if (Clay_Hovered()) {
                            U.cursor = MOUSE_CURSOR_POINTING_HAND;
                            if (U.in->mousePressed && !active) set_theme_mode((ThemeMode)m, U.in->mouseX, U.in->mouseY);
                        }
                        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(74)) } } }) {
                            Clay_CornerRadius r = CLAY_CORNER_RADIUS(SF(7));
                            if (m == THEME_SYSTEM) {   // half light, half dark
                                Clay_CornerRadius left = { r.topLeft, 0, r.bottomLeft, 0 }, right = { 0, r.topRight, 0, r.bottomRight };
                                ThemePreview(theme_palette(THEME_LIGHT), left);
                                ThemePreview(theme_palette(THEME_DARK), right);
                            } else {
                                ThemePreview(theme_palette((ThemeMode)m), r);
                            }
                        }
                        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(4), S(4), 0, S(2) }, .childGap = S(6),
                                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                            CLAY_TEXT(STR(theme_mode_name((ThemeMode)m)), T(FONT_MEDIUM, active ? C_TEXT : C_TEXT_DIM));
                            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {}
                            if (active) Icon(ICON_CHECK, C_ACCENT, SF(15));
                        }
                    }
                }
            }
        }
    }
}

// Switches the interface language: choice 0 = follow the system, else language index + 1.
static void set_language(int choice) {
    int idx = choice == 0 ? i18n_system() : choice - 1;
    const I18nLang *l = i18n_lang(idx);
    if (!l || !i18n_set(idx)) {
        set_status(true, _("The %s translation could not be loaded"), l ? l->english : "?");
        return;
    }
    str_copy(g_settings.language, sizeof(g_settings.language), choice == 0 ? "" : l->code);
    settings_touch();
}

// Language picker: a card per language with its own name and the English one. Card
// ids are idName 0 (system language) and idName index + 1 ("Lang" in Settings).
static void LanguageGallery(const char *idName, int perRow) {
    Clay_String idStr = { .isStaticallyAllocated = true, .length = (int32_t)strlen(idName), .chars = idName };
    const int count = i18n_count() + 1;
    // the saved choice, unless --lang / ADBUDDY_LANG picked another language
    int active = i18n_current() + 1;
    if (!g_settings.language[0] && i18n_current() == i18n_system()) active = 0;
    CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(6) } }) {
        for (int row = 0; row * perRow < count; row++) {
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(6) } }) {
                for (int k = row * perRow; k < row * perRow + perRow; k++) {
                    if (k >= count) {   // keep the columns aligned on the last row
                        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {}
                        continue;
                    }
                    bool on = k == active;
                    const I18nLang *l = i18n_lang(k == 0 ? i18n_system() : k - 1);
                    const char *title = k == 0 ? _("System language") : l->native;
                    const char *sub = k == 0 ? (l ? l->native : "English") : l->english;
                    CLAY(CLAY_SIDI(idStr, (uint32_t)k), {
                        .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(10), S(8), S(7), S(7) }, .childGap = S(6),
                                    .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                        .backgroundColor = ACOL(on ? g_theme.accentSoft : (Clay_Hovered() ? C_HOVER : C_PANEL2)),
                        .cornerRadius = CLAY_CORNER_RADIUS(SF(9)),
                        .border = { .color = ACOL_BORDER(on ? C_ACCENT : C_BORDER), .width = CLAY_BORDER_OUTSIDE((uint16_t)(on ? 2 : 1)) },
                        .clip = { .horizontal = true },
                    }) {
                        if (Clay_Hovered()) {
                            U.cursor = MOUSE_CURSOR_POINTING_HAND;
                            if (U.in->mousePressed && !on) set_language(k);
                        }
                        CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(1) } }) {
                            CLAY_TEXT(STR(title), T(FONT_MEDIUM, on ? C_TEXT : C_TEXT_DIM));
                            CLAY_TEXT(STR(sub), T(FONT_SMALL, C_TEXT_MUTE));
                        }
                        if (on) Icon(ICON_CHECK, C_ACCENT, SF(14));
                    }
                }
            }
        }
    }
}

static void SettingsPage(void) {
    Clay_ElementData content = Clay_GetElementData(CLAY_ID("Content"));
    float colW = fminf(SF(780), (content.found ? content.boundingBox.width : U.in->windowW) - SF(32));
    CLAY(CLAY_ID("SettingsPage"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = { S(16), S(16), S(18), S(24) },
                    .childAlignment = { .x = CLAY_ALIGN_X_CENTER } },
        .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() },
    }) {
        CLAY(CLAY_ID("SettingsColumn"), { .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_FIXED(colW) }, .childGap = S(14) } }) {
            CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = S(4), .padding = { S(4), 0, 0, S(4) } } }) {
                CLAY_TEXT(STR(_("Settings")), T(FONT_HUGE, C_TEXT));
                CLAY_TEXT(FMT(_("Saved automatically to %s"), settings_path()), T(FONT_SMALL, C_TEXT_MUTE));
            }

            // ---- Appearance
            SETTINGS_CARD("SetAppearance") {
                SettingsCardTitle(ICON_SUN, _("Appearance"));
                CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) },
                                           .padding = { S(8), S(8), S(9), S(9) }, .childGap = S(12) } }) {
                    int sys = theme_system();
                    const char *desc = sys < 0 ? _("Your system theme could not be detected, so System uses the light theme")
                                               : (sys ? _("System is currently using a dark theme") : _("System is currently using a light theme"));
                    SettingLabel(_("Theme"), desc);
                    ThemeGallery("Seg", 10);
                }
                CLAY(CLAY_ID("AnimationsSetting"), { .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
                    if (Checkbox(g_settings.animations, _("Animations"),
                                 _("Tab switching, selection and hover effects, smooth scrolling, spinners and the theme transition")))
                    {
                        g_settings.animations = !g_settings.animations;
                        settings_touch();
                    }
                }
                if (g_settings.animations) {
                    SETTING_ROW {
                        SettingLabel(_("Theme transition"), _("Animation played when the theme changes"));
                        const char *labels[] = { _("Reveal"), _("Fade"), _("Off") };
                        int c = Segmented(2, labels, NULL, 3, g_settings.themeFx);
                        if (c >= 0) { g_settings.themeFx = c; settings_touch(); }
                    }
                }
                SETTING_ROW {
                    SettingLabel(_("Interface size"), _("Ctrl + and Ctrl - also work anywhere, Ctrl 0 resets"));
                    CLAY_AUTO_ID({ .layout = { .childGap = S(4), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                        if (IconButton(ICON_MINUS, _("Smaller"), U.zoom > 0.71f, false)) apply_zoom(U.zoom - 0.1f);
                        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIXED(SF(54)) }, .childAlignment = { .x = CLAY_ALIGN_X_CENTER } } }) {
                            CLAY_TEXT(FMT("%d%%", (int)lroundf(U.zoom * 100)), T(FONT_MEDIUM, C_TEXT));
                        }
                        if (IconButton(ICON_PLUS, _("Larger"), U.zoom < 1.99f, false)) apply_zoom(U.zoom + 0.1f);
                        if (Button(_("Reset"), ICON_NONE, BTN_GHOST, fabsf(U.zoom - 1.0f) > 0.01f)) apply_zoom(1.0f);
                    }
                }
            }

            // ---- Language
            SETTINGS_CARD("SetLanguage") {
                SettingsCardTitle(ICON_GLOBE, _("Language"));
                CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) },
                                           .padding = { S(8), S(8), S(9), S(9) }, .childGap = S(12) } }) {
                    SettingLabel(_("Interface language"), _("Translations may be incomplete; missing text is shown in English."));
                    LanguageGallery("Lang", 4);
                }
            }

            // ---- Files & media
            SETTINGS_CARD("SetFiles") {
                SettingsCardTitle(ICON_FILES, _("Files & media"));
                if (Checkbox(U.showHidden, _("Show hidden files"), _("Files and folders whose name starts with a dot (Ctrl+H)"))) {
                    U.showHidden = !U.showHidden;
                    pane_rebuild_visible(P_local());
                    pane_rebuild_visible(P_remote());
                }
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(8), S(8), S(6), S(4) }, .childGap = S(10),
                                           .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                    Icon(ICON_EXTERNAL, C_TEXT_DIM, SF(16));
                    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
                        CLAY_TEXT(STR(_("Double-click opens files with your system's default apps (photos, videos, PDF, text, ...). Phone files are copied to a temporary folder first.")),
                                  TW(FONT_SMALL, C_TEXT_DIM));
                    }
                }
            }

            // ---- Phone screen
            SETTINGS_CARD("SetMirror") {
                SettingsCardTitle(ICON_MIRROR, _("Phone screen"));
                SETTING_ROW {
                    SettingLabel(_("Show the phone screen"), _("Where the Screen button opens it. A separate window can be attached back at any time."));
                    const char *labels[] = { _("In this window"), _("Separate window") };
                    static const IconId icons[] = { ICON_DOCK, ICON_POPOUT };
                    int c = Segmented(4, labels, icons, 2, g_settings.mirrorAttach == MIRROR_ATTACH_SEPARATE ? 1 : 0);
                    if (c >= 0) { g_settings.mirrorAttach = c; settings_touch(); }
                }
                SETTING_ROW {
                    SettingLabel(_("Quality"), _("Resolution and bit rate. Low is smoother over slow USB cables. Used the next time the screen opens."));
                    const char *labels[] = { _("Low"), _("Balanced"), _("High") };
                    int c = Segmented(5, labels, NULL, 3, g_settings.mirrorQuality);
                    if (c >= 0) { g_settings.mirrorQuality = c; settings_touch(); }
                }
                if (Checkbox(g_settings.mirrorScreenOff, _("Turn the phone's display off while mirroring"),
                             _("Saves the phone's battery; the screen still shows here. It turns back on when mirroring stops."))) {
                    g_settings.mirrorScreenOff = !g_settings.mirrorScreenOff;
                    settings_touch();
                }
                char why[256] = "";
                bool srv = mirror_supported(why, sizeof(why));
                char dwhy[256] = "";
                bool dec = srv && h264dec_available(dwhy, sizeof(dwhy));
                CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(8), S(8), S(6), S(4) }, .childGap = S(10),
                                           .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                    Icon(dec ? ICON_CHECK : ICON_WARNING, dec ? C_ACCENT : C_WARN, SF(16));
                    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
                        if (!srv) CLAY_TEXT(FMT(_("Screen mirroring is unavailable: %s"), why), TW(FONT_SMALL, C_WARN));
                        else if (dec) CLAY_TEXT(FMT(_("Video is decoded with %s. Uses scrcpy %s on the phone (Android 5.0 or newer)."), h264dec_backend(), mirror_server_version()), TW(FONT_SMALL, C_TEXT_DIM));
                        else CLAY_TEXT(FMT(_("No H.264 decoder (%s): the screen is updated from screenshots a few times per second. "
                                           "Reinstall ADBuddy (the decoder comes with it) for smooth video."), dwhy), TW(FONT_SMALL, C_WARN));
                    }
                }
            }

            // ---- Install defaults
            SETTINGS_CARD("SetInstall") {
                SettingsCardTitle(ICON_PACKAGE, _("Install defaults"));
                if (Checkbox(U.installFlags & INSTALL_REPLACE, _("Replace existing app (-r)"), _("Update an installed app, keeping its data"))) U.installFlags ^= INSTALL_REPLACE;
                if (Checkbox(U.installFlags & INSTALL_DOWNGRADE, _("Allow downgrade (-d)"), _("Install an older version over a newer one"))) U.installFlags ^= INSTALL_DOWNGRADE;
                if (Checkbox(U.installFlags & INSTALL_GRANT, _("Grant all permissions (-g)"), _("Grant every runtime permission on install"))) U.installFlags ^= INSTALL_GRANT;
                if (Checkbox(U.installFlags & INSTALL_TEST, _("Allow test packages (-t)"), NULL)) U.installFlags ^= INSTALL_TEST;
            }

            // ---- adb
            SETTINGS_CARD("SetAdb") {
                SettingsCardTitle(ICON_ANDROID, "adb");
                SETTING_ROW {
                    char adb[PLAT_PATH_MAX];
                    core_get_adb_path(adb, sizeof(adb));
                    CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = S(3), .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
                        CLAY_TEXT(g_settings.adbPath[0] ? STR(_("Custom adb executable")) : STR(_("adb executable (auto-detected)")), T(FONT_MEDIUM, C_TEXT));
                        CLAY_TEXT(adb[0] ? STR(adb) : STR(_("Not found - install Android platform-tools or choose the file")), TW(FONT_SMALL, adb[0] ? C_TEXT_MUTE : C_WARN));
                    }
                    if (!adb[0] && Button(_("Get adb..."), ICON_DOWNLOAD, BTN_PRIMARY, true)) ui_open_setup(UI_SETUP_ADB);
                    if (Button(_("Change..."), ICON_PENCIL, BTN_SECONDARY, true))
                        open_input_modal(INPUT_ADB_PATH, _("Path to adb executable"), _("Full path to adb (adb.exe on Windows) from Android platform-tools."), adb, _("Use this adb"));
                    if (g_settings.adbPath[0] && Button(_("Auto-detect"), ICON_REFRESH, BTN_GHOST, true)) {
                        g_settings.adbPath[0] = 0;
                        core_set_adb_path("");
                        settings_touch();
                        set_status(false, _("adb will be detected automatically"));
                    }
                }
            }

            // ---- About
            SETTINGS_CARD("SetAbout") {
                SettingsCardTitle(ICON_INFO, _("About"));
                SETTING_ROW {
                    SettingLabel(FMT(_("ADBuddy %s"), ADBUDDY_VERSION).chars, _("Android file manager and APK installer - Linux and Windows"));
                    CLAY(CLAY_ID("RunSetup"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                        if (Button(_("Setup helper"), ICON_INFO, BTN_GHOST, true)) ui_open_setup(UI_SETUP_LANGUAGE);
                    }
                    if (Button(_("Open settings folder"), ICON_EXTERNAL, BTN_GHOST, true)) plat_open_path(plat_config_dir());
                }
            }
        }
    }
}

static bool MenuItem(IconId icon, const char *label, const char *shortcut, bool enabled, bool danger) {
    bool clicked = false;
    Clay_Color fg = !enabled ? C_TEXT_MUTE : (danger ? C_DANGER : C_TEXT);
    // "MenuItem n": the n-th item drawn this frame (scripted tests)
    CLAY(CLAY_IDI("MenuItem", g_menuItemSeq++), { .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(10), S(12), S(7), S(7) }, .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ACOL((enabled && Clay_Hovered()) ? (danger ? g_theme.dangerSoft : C_PANEL3) : C_TRANSPARENT),
                   .cornerRadius = CLAY_CORNER_RADIUS(SF(6)) }) {
        if (enabled && Clay_Hovered()) { U.cursor = MOUSE_CURSOR_POINTING_HAND; if (U.in->mousePressed) clicked = true; }
        Icon(icon, danger && enabled ? C_DANGER : (enabled ? C_TEXT_DIM : C_TEXT_MUTE), SF(16));
        CLAY_TEXT(STR(label), T(FONT_BODY, fg));
        Spacer();
        if (shortcut) CLAY_TEXT(STR(shortcut), T(FONT_SMALL, C_TEXT_MUTE));
    }
    return clicked;
}

static void MenuSeparator(void) {
    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1) } }, .backgroundColor = C_BORDER }) {}
}

static void ContextMenu(void) {
    if (!U.ctxOpen) return;
    Pane *p = &U.panes[U.ctxPane];
    bool remote = U.ctxPane == PANE_REMOTE;
    int selCount = pane_selected_count(p, NULL);
    int single = -1;
    if (selCount == 1) for (int v = 0; v < p->visCount; v++) if (p->items[p->vis[v]].selected) { single = v; break; }
    bool singleDir = single >= 0 && p->items[p->vis[single]].isDir;
    bool singlePkg = false;
    if (single >= 0 && !singleDir) singlePkg = install_is_package_file(p->items[p->vis[single]].name);

    // backdrop to catch outside clicks
    CLAY(CLAY_ID("CtxBackdrop"), {
        .layout = { .sizing = { CLAY_SIZING_FIXED(U.in->windowW), CLAY_SIZING_FIXED(U.in->windowH) } },
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 80 },
    }) {
        if (Clay_Hovered() && (U.in->mousePressed || U.in->rightPressed) && !U.ctxJustOpened && !Clay_PointerOver(CLAY_ID("CtxMenu"))) U.ctxOpen = false;
    }
    Clay_ElementData md = Clay_GetElementData(CLAY_ID("CtxMenu"));
    float mw = md.found ? md.boundingBox.width : SF(240), mh = md.found ? md.boundingBox.height : SF(300);
    float x = U.ctxX, y = U.ctxY;
    if (x + mw > U.in->windowW - 4) x = U.in->windowW - mw - 4;
    if (y + mh > U.in->windowH - 4) y = U.in->windowH - mh - 4;
    if (x < 4) x = 4;
    if (y < 4) y = 4;

    CLAY(CLAY_ID("CtxMenu"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_FIXED(SF(250)) }, .padding = CLAY_PADDING_ALL(S(5)), .childGap = S(1) },
        .backgroundColor = C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(10)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .offset = { x, y }, .zIndex = 81 },
    }) {
        bool close = false;
        bool en = !remote || U.deviceReady;
        if (single >= 0) {
            if (MenuItem(singleDir ? ICON_FOLDER : ICON_EXTERNAL, singleDir ? _("Open") : (!remote && singlePkg ? _("Install on phone") : _("Open with default app")), _c("key", "Enter"), en, false)) {
                act_open_row(U.ctxPane, single);
                close = true;
            }
        }
        if (selCount > 0) {
            if (remote) {
                if (MenuItem(ICON_DOWNLOAD, FMT(_("Download to computer (%d)"), selCount).chars, NULL, en, false)) { act_copy_to_other(PANE_REMOTE); close = true; }
            } else {
                if (MenuItem(ICON_UPLOAD, FMT(_("Upload to phone (%d)"), selCount).chars, NULL, U.deviceReady, false)) { act_copy_to_other(PANE_LOCAL); close = true; }
                bool anyPkg = false;
                for (int v = 0; v < p->visCount; v++) if (p->items[p->vis[v]].selected && install_is_package_file(p->items[p->vis[v]].name)) anyPkg = true;
                if (anyPkg && MenuItem(ICON_PACKAGE, _("Install on phone"), NULL, U.deviceReady, false)) {
                    int n = 0;
                    char **paths = pane_selected_paths(p, &n);
                    act_install_paths(paths, n);
                    free_path_list(paths, n);
                    close = true;
                }
            }
            if (single >= 0 && MenuItem(ICON_FILES, _("Copy path"), NULL, true, false)) {
                char full[PLAT_PATH_MAX];
                pane_full_path(p, p->vis[single], full, sizeof(full));
                SetClipboardText(full);
                set_status(false, _("Copied %s"), full);
                close = true;
            }
            if (remote) {
                if (MenuItem(ICON_PENCIL, _("Rename"), "F2", en && selCount == 1, false)) { act_rename_remote(); close = true; }
            }
            MenuSeparator();
        }
        if (MenuItem(ICON_FOLDER_PLUS, _("New folder"), NULL, en, false)) { act_new_folder(U.ctxPane); close = true; }
        if (MenuItem(ICON_REFRESH, _("Refresh"), "F5", en, false)) { pane_refresh(p); close = true; }
        if (!remote && MenuItem(ICON_EXTERNAL, _("Open in file manager"), NULL, p->path[0] != 0, false)) { plat_open_path(p->path); close = true; }
        if (MenuItem(ICON_EYE, U.showHidden ? _("Hide hidden files") : _("Show hidden files"), _("Ctrl+H"), true, false)) {
            U.showHidden = !U.showHidden;
            pane_rebuild_visible(P_local());
            pane_rebuild_visible(P_remote());
            close = true;
        }
        if (remote && selCount > 0) {
            MenuSeparator();
            if (MenuItem(ICON_TRASH, selCount == 1 ? _("Delete") : _("Delete selected"), _("Del"), en, true)) { act_delete_remote(); close = true; }
        }
        if (!remote && selCount > 0 && !plat_is_root_path(p->path)) {
            MenuSeparator();
            if (MenuItem(ICON_TRASH, TRASHS(_("Move to Recycle Bin"), _("Move to Trash")), _("Del"), !g_localDel, false)) { act_delete_local(false); close = true; }
            if (MenuItem(ICON_TRASH, _("Delete permanently"), _("Shift+Del"), !g_localDel, true)) { act_delete_local(true); close = true; }
        }
        if (close) U.ctxOpen = false;
    }
}

// One side of the comparison in the name-clash dialog.
static void ConflictFileRow(const char *label, bool isDir, uint64_t size, int64_t mtime, bool newer) {
    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        IconId ic; Clay_Color col;
        file_icon_for(U.conflict.conflictName, isDir, &ic, &col);
        Icon(ic, col, SF(20));
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_FIXED(SF(118)) } } }) {
            CLAY_TEXT(STR(label), T(FONT_MEDIUM, C_TEXT));
        }
        char sz[32], tm[64];
        fmt_size(size, sz, sizeof(sz));
        fmt_time(mtime, tm, sizeof(tm));
        CLAY_TEXT(isDir ? FMT(_("Folder  -  modified %s"), tm) : FMT(_("%s  -  modified %s"), sz, tm), T(FONT_BODY, C_TEXT_DIM));
        if (newer) {
            CLAY_AUTO_ID({ .layout = { .padding = { S(6), S(6), S(2), S(2) } }, .backgroundColor = g_theme.accentSoft, .cornerRadius = CLAY_CORNER_RADIUS(SF(5)) }) {
                CLAY_TEXT(STR(_("newer")), T(FONT_SMALL, C_ACCENT));
            }
        }
    }
}

// Wraps a button in a named box so scripted tests can find it ("Conflict" 0..4).
#define CONFLICT_BTN(i) CLAY(CLAY_IDI("Conflict", (i)), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } })

// "photo.jpg already exists": replace, rename (typed), auto-rename or skip.
static void ConflictModal(void) {
    const TaskView *c = &U.conflict;
    bool upload = c->kind == TASK_PUSH;
    bool typeClash = c->conflictSrcDir != c->conflictDstDir;
    bool merge = c->conflictSrcDir && c->conflictDstDir;
    ConflictChoice pick = CONFLICT_ASK;
    CLAY(CLAY_ID("ModalBackdrop"), {
        .layout = { .sizing = { CLAY_SIZING_FIXED(U.in->windowW), CLAY_SIZING_FIXED(U.in->windowH) } },
        .backgroundColor = g_theme.scrim,
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 90 },
    }) {}
    CLAY(CLAY_ID("ModalCard"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_FIXED(fminf(SF(580), U.in->windowW - SF(24))) },
                    .padding = CLAY_PADDING_ALL(S(20)), .childGap = S(14) },
        .backgroundColor = C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(14)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .attachPoints = { CLAY_ATTACH_POINT_CENTER_CENTER, CLAY_ATTACH_POINT_CENTER_CENTER }, .zIndex = 91 },
    }) {
        CLAY_AUTO_ID({ .layout = { .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
            Icon(ICON_WARNING, C_WARN, SF(22));
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } }, .clip = { .horizontal = true } }) {
                CLAY_TEXT(FMT(_("\"%s\" already exists"), c->conflictName), T(FONT_TITLE, C_TEXT));
            }
        }
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
            const char *why = upload ? (c->conflictDstDir ? _("The phone folder %s already has a folder with this name.")
                                                          : _("The phone folder %s already has a file with this name."))
                                     : (c->conflictDstDir ? _("The computer folder %s already has a folder with this name.")
                                                          : _("The computer folder %s already has a file with this name."));
            CLAY_TEXT(FMT(why, c->conflictDir), TW(FONT_BODY, C_TEXT_DIM));
        }
        CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(12)),
                                   .childGap = S(10) },
                       .backgroundColor = C_PANEL, .cornerRadius = CLAY_CORNER_RADIUS(SF(10)),
                       .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) } }) {
            bool srcNewer = !c->conflictSrcDir && !c->conflictDstDir && c->conflictSrcMtime > c->conflictDstMtime + 1;
            bool dstNewer = !c->conflictSrcDir && !c->conflictDstDir && c->conflictDstMtime > c->conflictSrcMtime + 1;
            ConflictFileRow(upload ? _("From computer") : _("From phone"), c->conflictSrcDir, c->conflictSrcSize, c->conflictSrcMtime, srcNewer);
            ConflictFileRow(_("Already there"), c->conflictDstDir, c->conflictDstSize, c->conflictDstMtime, dstNewer);
        }
        // rename: the field starts with a free name, so Enter keeps both
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) { g_tfLayer = 91; tf_render(&U.modalField, true, SF(34)); g_tfLayer = 0; }
            CONFLICT_BTN(1) { if (Button(_("Rename"), ICON_PENCIL, BTN_SECONDARY, U.modalField.buf[0] != 0)) pick = CONFLICT_RENAME; }
        }
        if (c->conflictLeft > 0) CLAY(CLAY_ID("ConflictAll"), { .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
            if (Checkbox(U.conflictAll, FMT(_n("Do the same for the other %d item", "Do the same for the other %d items", c->conflictLeft), c->conflictLeft).chars,
                         _("Replace, auto-rename or skip every other name that is taken in this transfer")))
                U.conflictAll = !U.conflictAll;
        }
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(8), .padding = { 0, 0, S(4), 0 } } }) {
            CONFLICT_BTN(0) { if (Button(_("Cancel transfer"), ICON_NONE, BTN_GHOST, true)) { core_cancel_task(c->id); U.modal = MODAL_NONE; } }
            Spacer();
            CONFLICT_BTN(4) { if (Button(_("Skip"), ICON_NONE, BTN_SECONDARY, true)) pick = CONFLICT_SKIP; }
            CONFLICT_BTN(3) { if (Button(_("Auto-rename"), ICON_NONE, BTN_SECONDARY, c->conflictSuggest[0] != 0)) pick = CONFLICT_AUTO_RENAME; }
            CONFLICT_BTN(2) { if (Button(merge ? _("Merge") : _("Replace"), ICON_NONE, BTN_PRIMARY, !typeClash)) pick = CONFLICT_REPLACE; }
        }
        if (c->conflictSuggest[0]) {
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
                CLAY_TEXT(typeClash ? FMT(_("A file and a folder can't replace each other. Auto-rename saves it as \"%s\"."), c->conflictSuggest)
                                    : merge ? FMT(_("Merge copies into the existing folder and replaces files with the same name. Auto-rename: \"%s\"."), c->conflictSuggest)
                                            : FMT(_("Auto-rename saves it as \"%s\"."), c->conflictSuggest),
                          TW(FONT_SMALL, C_TEXT_MUTE));
            }
        }
    }
    if (pick != CONFLICT_ASK && !U.modalJustOpened) answer_conflict(pick);
}

// ---------------------------------------------------------------------------
// First-launch setup helper: language, theme, and adb (downloaded from Google
// when missing; on Linux also the package-manager commands). It opens on every
// start until Done is pressed (settings: setup_done=1); Settings and the "adb is
// not available" panel can open it again.
// ---------------------------------------------------------------------------
enum { SETUP_LANGUAGE = UI_SETUP_LANGUAGE, SETUP_THEME = UI_SETUP_THEME, SETUP_ADB = UI_SETUP_ADB, SETUP_STEPS = UI_SETUP_STEPS };
static void sync_settings(void);
#define SETUP_STEP_DUR 0.24
#define SETUP_OPEN_DUR 0.30

static struct {
    int    step, stepPrev;
    double openedAt, stepAt;
    int    copied;          // distro whose command went to the clipboard last (-1: none)
    double copiedAt;
    bool   applied;         // the downloaded adb was handed to the core
} SU;

static void setup_recheck(void) {
    char adb[PLAT_PATH_MAX];
    core_get_adb_path(adb, sizeof(adb));
    adbsetup_check(adb);
}

void ui_open_setup(int step) {
    if (step < 0 || step >= SETUP_STEPS) step = 0;
    memset(&SU, 0, sizeof(SU));
    SU.step = SU.stepPrev = step;
    SU.openedAt = U.time;
    SU.stepAt = -100;
    SU.copied = -1;
    U.modal = MODAL_SETUP;
    U.modalJustOpened = true;
    U.ctxOpen = false;
    U.deviceMenuOpen = false;
    if (!adbsetup_busy()) setup_recheck();
}

static void setup_go(int step) {
    if (step == SU.step || step < 0 || step >= SETUP_STEPS) return;
    SU.stepPrev = SU.step;
    SU.step = step;
    SU.stepAt = U.time;
    anim_keep(U.time + SETUP_STEP_DUR);
    Clay_ScrollContainerData sd = Clay_GetScrollContainerData(CLAY_ID("SetupBody"));
    if (sd.found && sd.scrollPosition) sd.scrollPosition->y = 0;
    if (step == SETUP_ADB) {
        AdbSetupStatus st;
        adbsetup_get(&st);
        if (st.state == ADBSETUP_IDLE || st.state == ADBSETUP_MISSING) setup_recheck();
    }
}

static bool setup_downloading(const AdbSetupStatus *st) {
    return st->state == ADBSETUP_DOWNLOADING || st->state == ADBSETUP_INSTALLING;
}

static void setup_finish(void) {
    AdbSetupStatus st;
    adbsetup_get(&st);
    if (setup_downloading(&st)) return;
    g_settings.setupDone = true;
    U.modal = MODAL_NONE;
    sync_settings();
    if (settings_save()) U.settingsDirty = false;
    else set_status(true, _("Could not save settings to %s"), settings_path());
    if (st.state == ADBSETUP_FOUND || st.state == ADBSETUP_INSTALLED) set_status(false, "%s", _("All set - connect your phone with a USB cable"));
}

// Every frame: hands a freshly downloaded adb to the device thread (also after the
// helper was closed while the download finished).
static void setup_poll(void) {
    AdbSetupStatus st;
    adbsetup_get(&st);
    if (st.state != ADBSETUP_INSTALLED || SU.applied) return;
    SU.applied = true;
    core_set_adb_path(st.adbPath);
    if (g_settings.adbPath[0]) {   // auto-detection finds the downloaded copy first
        g_settings.adbPath[0] = 0;
        settings_touch();
    }
    set_status(false, _("adb %s is installed and ready"), st.version);
}

static void SetupStepper(void) {
    const char *names[SETUP_STEPS] = { _("Language"), _("Theme"), "adb" };
    CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(22), S(22), 0, S(14) }, .childGap = S(8),
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        for (int i = 0; i < SETUP_STEPS; i++) {
            bool cur = i == SU.step, done = i < SU.step;
            if (i > 0) {
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(2)) } },
                               .backgroundColor = ACOL(i <= SU.step ? C_ACCENT : C_BORDER), .cornerRadius = CLAY_CORNER_RADIUS(SF(1)) }) {}
            }
            CLAY(CLAY_IDI("SetupStep", (uint32_t)i), {
                .layout = { .childGap = S(8), .padding = { S(4), S(10), S(4), S(4) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                .backgroundColor = ACOL(!cur && Clay_Hovered() ? C_HOVER : C_TRANSPARENT),
                .cornerRadius = CLAY_CORNER_RADIUS(SF(16)),
            }) {
                if (!cur && Clay_Hovered()) {
                    U.cursor = MOUSE_CURSOR_POINTING_HAND;
                    if (U.in->mousePressed) setup_go(i);
                }
                CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(24)), CLAY_SIZING_FIXED(SF(24)) },
                                           .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                               .backgroundColor = ACOL(cur || done ? C_ACCENT : C_PANEL3), .cornerRadius = CLAY_CORNER_RADIUS(SF(12)) }) {
                    if (done) Icon(ICON_CHECK, C_ACCENT_TXT, SF(14));
                    else CLAY_TEXT(FMT("%d", i + 1), T(FONT_MEDIUM, cur ? C_ACCENT_TXT : C_TEXT_DIM));
                }
                CLAY_TEXT(STR(names[i]), T(FONT_MEDIUM, cur ? C_TEXT : C_TEXT_DIM));
            }
        }
    }
}

static void SetupHeading(const char *title, const char *desc) {
    CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(4),
                               .padding = { 0, 0, 0, S(4) } } }) {
        CLAY_TEXT(STR(title), T(FONT_TITLE, C_TEXT));
        if (desc && desc[0]) CLAY_TEXT(STR(desc), TW(FONT_BODY, C_TEXT_DIM));
    }
}

// Rounded square with an icon, the leading part of the setup cards.
static void SetupIconTile(IconId icon, Clay_Color fg, Clay_Color bg, float size) {
    CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = bg, .cornerRadius = CLAY_CORNER_RADIUS(size * 0.28f) }) {
        Icon(icon, fg, roundf(size * 0.55f));
    }
}

#if !defined(_WIN32)   // the package-manager commands are for Linux
// Terminal colours: the command boxes look like a dark console in every theme.
static const Clay_Color kTermBg     = { 24, 26, 37, 255 };
static const Clay_Color kTermBgHot  = { 32, 35, 50, 255 };
static const Clay_Color kTermBorder = { 52, 57, 80, 255 };
static const Clay_Color kTermPrompt = { 108, 117, 148, 255 };
static const Clay_Color kTermText   = { 205, 214, 244, 255 };
static const Clay_Color kTermSudo   = { 243, 139, 168, 255 };
static const Clay_Color kTermProg   = { 137, 180, 250, 255 };
static const Clay_Color kTermVerb   = { 249, 226, 175, 255 };
static const Clay_Color kTermFlag   = { 250, 179, 135, 255 };
static const Clay_Color kTermArg    = { 166, 227, 161, 255 };

// Read-only shell command with syntax colours; a click copies it to the clipboard.
static void CommandBox(uint32_t idx, const char *cmd) {
    bool copiedNow = SU.copied == (int)idx && U.time - SU.copiedAt < 2.0;
    CLAY(CLAY_IDI("SetupCmd", idx), {
        .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(38)) }, .padding = { S(14), S(10), 0, 0 }, .childGap = S(10),
                    .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = ACOL(Clay_Hovered() ? kTermBgHot : kTermBg),
        .cornerRadius = CLAY_CORNER_RADIUS(SF(8)),
        .border = { .color = ACOL_BORDER(copiedNow ? kTermArg : (Clay_Hovered() ? kTermProg : kTermBorder)), .width = CLAY_BORDER_OUTSIDE(1) },
        .clip = { .horizontal = true },
    }) {
        bool hot = Clay_Hovered();
        if (hot) {
            U.cursor = MOUSE_CURSOR_POINTING_HAND;
            note_tooltip(_("Click to copy"));
            if (U.in->mousePressed) {
                SetClipboardText(cmd);
                SU.copied = (int)idx;
                SU.copiedAt = U.time;
                set_status(false, _("Copied \"%s\" - paste it into a terminal"), cmd);
            }
        }
        // "$ sudo apt install adb": prompt, sudo, program, sub-command, options, packages
        struct { const char *s; int n; Clay_Color c; } tok[12];
        int nt = 0, word = 0;
        tok[nt].s = "$"; tok[nt].n = 1; tok[nt++].c = kTermPrompt;
        for (const char *p = cmd; *p && nt < 12; ) {
            while (*p == ' ') p++;
            int n = (int)strcspn(p, " ");
            if (!n) break;
            Clay_Color c;
            if (nt == 1 && ((n == 4 && !strncmp(p, "sudo", 4)) || (n == 4 && !strncmp(p, "doas", 4)))) c = kTermSudo;
            else if (p[0] == '-') c = kTermFlag;
            else if (word++ == 0) c = kTermProg;
            else if (word == 2 && ((n == 7 && !strncmp(p, "install", 7)) || (n == 3 && !strncmp(p, "add", 3)))) c = kTermVerb;
            else c = kTermArg;
            tok[nt].s = p; tok[nt].n = n; tok[nt++].c = c;
            p += n;
        }
        CLAY_AUTO_ID({ .layout = { .childGap = S(7), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            // the layout is drawn mirrored in right-to-left languages; commands still read left to right
            bool rtl = i18n_rtl();
            for (int k = 0; k < nt; k++) {
                int i = rtl ? nt - 1 - k : k;
                CLAY_TEXT(STRN(tok[i].s, tok[i].n), T(FONT_MEDIUM, tok[i].c));
            }
        }
        Spacer();
        if (copiedNow) {
            CLAY_AUTO_ID({ .layout = { .childGap = S(5), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                Icon(ICON_CHECK, kTermArg, SF(14));
                CLAY_TEXT(STR(_("Copied")), T(FONT_SMALL, kTermArg));
            }
        } else {
            Icon(ICON_COPY, hot ? kTermText : kTermPrompt, SF(16));
        }
    }
}

#endif

static void SetupAdbStatus(const AdbSetupStatus *st) {
    IconId icon = ICON_ANDROID;
    Clay_Color fg = C_TEXT_DIM, tint = C_PANEL3;
    const char *title = "";
    Clay_String sub = STR("");
    bool spin = false, progress = false;
    char a[32], b[32];
    switch (st->state) {
    case ADBSETUP_IDLE:
    case ADBSETUP_CHECKING:
        spin = true; fg = C_ACCENT; tint = g_theme.accentSoft;
        title = _("Looking for adb...");
        break;
    case ADBSETUP_FOUND:
    case ADBSETUP_INSTALLED:
        icon = ICON_CHECK; fg = C_ACCENT; tint = g_theme.accentSoft;
        title = st->state == ADBSETUP_FOUND ? _("adb is ready") : _("adb was downloaded and is ready");
        sub = FMT(_("Version %s - %s"), st->version, st->adbPath);
        break;
    case ADBSETUP_MISSING:
        icon = ICON_WARNING; fg = C_WARN; tint = mix(C_PANEL2, C_WARN, 0.16f);
        title = _("adb was not found");
        sub = STR(st->error[0] ? st->error : _("Without adb ADBuddy cannot reach your phone. Get it below - it only takes a minute."));
        break;
    case ADBSETUP_DOWNLOADING:
        spin = true; fg = C_ACCENT; tint = g_theme.accentSoft; progress = true;
        title = _("Downloading platform-tools from Google...");
        fmt_size(st->done, a, sizeof(a));
        fmt_size(st->total, b, sizeof(b));
        sub = st->total ? FMT(_("%s of %s"), a, b) : FMT(_("%s downloaded"), a);
        break;
    case ADBSETUP_INSTALLING:
        spin = true; fg = C_ACCENT; tint = g_theme.accentSoft; progress = true;
        title = _("Installing...");
        sub = STR(_("Checking, unpacking and testing the download"));
        break;
    case ADBSETUP_FAILED:
        icon = ICON_WARNING; fg = C_DANGER; tint = g_theme.dangerSoft;
        title = _("The download failed");
        sub = STR(st->error);
        break;
    }
    CLAY(CLAY_ID("SetupAdbStatus"), {
        .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(14)), .childGap = S(14),
                    .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = C_PANEL2, .cornerRadius = CLAY_CORNER_RADIUS(SF(12)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
    }) {
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(42)), CLAY_SIZING_FIXED(SF(42)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = tint, .cornerRadius = CLAY_CORNER_RADIUS(SF(21)) }) {
            if (spin) Spinner(SF(22), fg);
            else Icon(icon, fg, SF(22));
        }
        CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(5) } }) {
            CLAY_TEXT(STR(title), T(FONT_MEDIUM, C_TEXT));
            if (progress) {
                double frac = st->state == ADBSETUP_INSTALLING ? 1.0 : (st->total ? (double)st->done / (double)st->total : 0.0);
                ProgressBar(frac, C_ACCENT, SF(6));
            }
            if (sub.length) CLAY_TEXT(sub, TW(FONT_SMALL, C_TEXT_DIM));
        }
        if (st->state == ADBSETUP_DOWNLOADING || st->state == ADBSETUP_INSTALLING) {
            CLAY(CLAY_ID("SetupCancel"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                if (Button(_("Cancel"), ICON_NONE, BTN_SECONDARY, true)) adbsetup_cancel();
            }
        } else if (st->state == ADBSETUP_FAILED && adbsetup_can_download()) {
            CLAY(CLAY_ID("SetupRetry"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                if (Button(_("Try again"), ICON_REFRESH, BTN_PRIMARY, true)) { SU.applied = false; adbsetup_download(); }
            }
        } else if (st->state == ADBSETUP_MISSING || st->state == ADBSETUP_FAILED) {
            CLAY(CLAY_ID("SetupRecheck"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                if (Button(_("Check again"), ICON_REFRESH, BTN_SECONDARY, true)) setup_recheck();
            }
        }
    }
}

// "Download adb from Google": the official platform-tools into ADBuddy's folder.
static void SetupDownloadCard(void) {
    CLAY(CLAY_ID("SetupGetCard"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(14)), .childGap = S(10) },
        .backgroundColor = C_PANEL2, .cornerRadius = CLAY_CORNER_RADIUS(SF(12)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
    }) {
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(14), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            SetupIconTile(ICON_DOWNLOAD, C_ACCENT, g_theme.accentSoft, SF(42));
            CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(4) } }) {
                CLAY_TEXT(STR(_("Download adb from Google")), T(FONT_MEDIUM, C_TEXT));
                CLAY_TEXT(FMT(_("Gets the official Android SDK Platform-Tools from dl.google.com and keeps them in %s. Nothing is installed system-wide."),
                              adbsetup_install_dir()), TW(FONT_SMALL, C_TEXT_DIM));
            }
            CLAY(CLAY_ID("SetupDownload"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                if (Button(_("Download"), ICON_DOWNLOAD, BTN_PRIMARY, true)) { SU.applied = false; adbsetup_download(); }
            }
        }
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(6), .padding = { S(56), 0, 0, 0 },
                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
                CLAY_TEXT(STR(_("By downloading you accept the license terms of the Android SDK Platform-Tools.")), TW(FONT_SMALL, C_TEXT_MUTE));
            }
            if (Button(_("License terms"), ICON_EXTERNAL, BTN_GHOST, true)) plat_open_path(ADBSETUP_TERMS_URL);
        }
    }
}

#if !defined(_WIN32)
// Linux: the adb package of each common distribution, this computer's first.
static void SetupDistroCard(bool canDownload, float width) {
    bool stacked = width < SF(560);
    int mine = adbsetup_system_distro();
    CLAY(CLAY_ID("SetupDistros"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = CLAY_PADDING_ALL(S(14)), .childGap = S(10) },
        .backgroundColor = C_PANEL2, .cornerRadius = CLAY_CORNER_RADIUS(SF(12)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
    }) {
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(14), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER },
                                   .padding = { 0, 0, 0, S(4) } } }) {
            SetupIconTile(ICON_TERMINAL, g_theme.blue, g_theme.blueSoft, SF(42));
            CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(4) } }) {
                CLAY_TEXT(STR(canDownload ? _("Or install adb with your package manager") : _("Install adb with your package manager")), T(FONT_MEDIUM, C_TEXT));
                CLAY_TEXT(STR(_("Run the command for your system in a terminal (click it to copy), then press Check again.")), TW(FONT_SMALL, C_TEXT_DIM));
            }
        }
        for (int k = -1; k < DISTRO_COUNT; k++) {
            int d = k < 0 ? mine : k;
            if (d < 0 || (k >= 0 && d == mine)) continue;
            const DistroInfo *di = adbsetup_distro(d);
            bool own = d == mine;
            CLAY(CLAY_IDI("SetupDistro", (uint32_t)d), {
                .layout = { .layoutDirection = stacked ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT, .sizing = { .width = CLAY_SIZING_GROW(0) },
                            .childGap = S(stacked ? 5 : 12), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
            }) {
                CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = stacked ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(SF(176)) },
                                           .childGap = S(1) }, .clip = { .horizontal = true } }) {
                    CLAY_TEXT(STR(di->name), T(FONT_MEDIUM, own ? C_TEXT : C_TEXT_DIM));
                    if (own) CLAY_TEXT(STR(_("This computer")), T(FONT_SMALL, C_ACCENT));
                }
                CommandBox((uint32_t)d, di->command);
            }
        }
    }
}
#endif

static void SetupModal(void) {
    float W = fminf(SF(760), U.in->windowW - SF(24));
    float H = fminf(SF(660), U.in->windowH - SF(24));
    float appear = ease_out_cubic(anim_progress(SU.openedAt, SETUP_OPEN_DUR));
    AdbSetupStatus st;
    adbsetup_get(&st);
    bool busy = setup_downloading(&st);
    bool last = SU.step == SETUP_STEPS - 1;
    Clay_Color scrim = g_theme.scrim;
    scrim.a *= appear;
    CLAY(CLAY_ID("ModalBackdrop"), {
        .layout = { .sizing = { CLAY_SIZING_FIXED(U.in->windowW), CLAY_SIZING_FIXED(U.in->windowH) } },
        .backgroundColor = scrim,
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 90 },
    }) {}
    CLAY(CLAY_ID("SetupCard"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H) } },
        .backgroundColor = C_PANEL,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(16)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .attachPoints = { CLAY_ATTACH_POINT_CENTER_CENTER, CLAY_ATTACH_POINT_CENTER_CENTER },
                      .offset = { 0, roundf((1 - appear) * SF(18)) }, .zIndex = 91 },
    }) {   // no clip here: Clay only shrinks the scrolling page to fit when the card doesn't clip
        // welcome
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(22), S(22), S(20), S(16) }, .childGap = S(14),
                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            SetupIconTile(ICON_ANDROID, C_ACCENT_TXT, C_ACCENT, SF(46));
            CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(4) } }) {
                CLAY_TEXT(STR(_("Welcome to ADBuddy")), T(FONT_HUGE, C_TEXT));
                CLAY_TEXT(STR(_("Three quick steps and you are ready. Everything can be changed later in Settings.")), TW(FONT_BODY, C_TEXT_DIM));
            }
        }
        SetupStepper();
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1) } }, .backgroundColor = C_BORDER }) {}

        // the step: slides in from the side of the step it came from
        float t = ease_out_cubic(anim_progress(SU.stepAt, SETUP_STEP_DUR));
        float slide = t < 1 ? roundf((1 - t) * SF(28) * (SU.step > SU.stepPrev ? 1.0f : -1.0f)) : 0;
        Clay_Color veil = C_PANEL;
        veil.a *= 1 - t;
        CLAY(CLAY_ID("SetupViewport"), { .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } },
                                         .clip = { .horizontal = slide != 0, .childOffset = { slide, 0 } } }) {
            CLAY(CLAY_ID("SetupBody"), {
                .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) },
                            .padding = { S(22), S(22), S(18), S(18) }, .childGap = S(14) },
                .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() },
            }) {
                if (SU.step == SETUP_LANGUAGE) {
                    SetupHeading(_("Choose your language"), _("ADBuddy follows the language of your system unless you pick another one."));
                    LanguageGallery("SetupLang", W > SF(640) ? 4 : (W > SF(460) ? 3 : 2));
                } else if (SU.step == SETUP_THEME) {
                    int sys = theme_system();
                    SetupHeading(_("Pick a theme"), sys < 0 ? _("Your system theme could not be detected, so System uses the light theme")
                                                           : (sys ? _("System is currently using a dark theme") : _("System is currently using a light theme")));
                    ThemeGallery("SetupTheme", 0);
                } else {
                    SetupHeading(_("Get adb"), _("ADBuddy talks to your phone through adb, the Android Debug Bridge from Google's Android SDK Platform-Tools."));
                    SetupAdbStatus(&st);
                    bool ready = st.state == ADBSETUP_FOUND || st.state == ADBSETUP_INSTALLED;
                    bool can = adbsetup_can_download();
                    if (!ready && !busy && st.state != ADBSETUP_CHECKING && st.state != ADBSETUP_IDLE) {
                        if (can && st.state != ADBSETUP_FAILED) SetupDownloadCard();
#if !defined(_WIN32)
                        SetupDistroCard(can, W - SF(44));
#endif
                    }
                    if (ready) {
                        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(4), S(4), S(2), 0 }, .childGap = S(10) } }) {
                            Icon(ICON_PHONE, C_TEXT_DIM, SF(18));
                            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
                                CLAY_TEXT(STR(_("Connect your Android phone with a USB cable and enable USB debugging (Settings > About phone > tap Build number 7 times, then Developer options > USB debugging).")),
                                          TW(FONT_SMALL, C_TEXT_DIM));
                            }
                        }
                    }
                }
            }
        }
        Clay_ElementData vp = Clay_GetElementData(CLAY_ID("SetupViewport"));
        if (veil.a > 1 && vp.found) {
            CLAY(CLAY_ID("SetupFade"), {
                .layout = { .sizing = { CLAY_SIZING_FIXED(vp.boundingBox.width), CLAY_SIZING_FIXED(vp.boundingBox.height) } },
                .backgroundColor = veil,
                .floating = { .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = CLAY_ID("SetupViewport").id, .zIndex = 92,
                              .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
            }) {}
        }

        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1) } }, .backgroundColor = C_BORDER }) {}
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .padding = { S(18), S(18), S(12), S(14) }, .childGap = S(10),
                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            bool rtl = i18n_rtl();   // arrows point the way the mirrored layout goes
            if (SU.step > 0) {
                CLAY(CLAY_ID("SetupBack"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                    if (Button(_("Back"), rtl ? ICON_ARROW_RIGHT : ICON_ARROW_LEFT, BTN_GHOST, true)) setup_go(SU.step - 1);
                }
            }
            CLAY_TEXT(FMT(_("Step %d of %d"), SU.step + 1, SETUP_STEPS), T(FONT_SMALL, C_TEXT_MUTE));
            Spacer();
            if (last) {
                if (busy) CLAY_TEXT(STR(_("Wait for the download to finish or cancel it")), T(FONT_SMALL, C_TEXT_MUTE));
                CLAY(CLAY_ID("SetupDone"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                    if (Button(_c("button", "Done"), ICON_CHECK, BTN_PRIMARY, !busy)) setup_finish();
                }
            } else {
                CLAY(CLAY_ID("SetupNext"), { .layout = { .sizing = { .height = CLAY_SIZING_FIT(0) } } }) {
                    if (Button(_("Next"), rtl ? ICON_ARROW_LEFT : ICON_ARROW_RIGHT, BTN_PRIMARY, true)) setup_go(SU.step + 1);
                }
            }
        }
    }
}

static void Modal(void) {
    if (U.modal == MODAL_CONFLICT) { ConflictModal(); return; }
    if (U.modal == MODAL_SETUP) { SetupModal(); return; }
    if (U.modal == MODAL_NONE) return;
    CLAY(CLAY_ID("ModalBackdrop"), {
        .layout = { .sizing = { CLAY_SIZING_FIXED(U.in->windowW), CLAY_SIZING_FIXED(U.in->windowH) } },
        .backgroundColor = g_theme.scrim,
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 90 },
    }) {}
    bool okClicked = false, cancelClicked = false;
    CLAY(CLAY_ID("ModalCard"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { .width = CLAY_SIZING_FIXED(SF(460)) }, .padding = CLAY_PADDING_ALL(S(20)), .childGap = S(14) },
        .backgroundColor = C_PANEL2,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(14)),
        .border = { .color = C_BORDER, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .attachPoints = { CLAY_ATTACH_POINT_CENTER_CENTER, CLAY_ATTACH_POINT_CENTER_CENTER }, .zIndex = 91 },
    }) {
        CLAY_AUTO_ID({ .layout = { .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            if (U.modal == MODAL_CONFIRM) Icon(ICON_WARNING, C_DANGER, SF(22));
            CLAY_TEXT(STR(U.modalTitle), T(FONT_TITLE, C_TEXT));
        }
        if (U.modalMessage[0]) {
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } } }) {
                CLAY_TEXT(STR(U.modalMessage), TW(FONT_BODY, C_TEXT_DIM));
            }
        }
        if (U.modal == MODAL_INPUT) { g_tfLayer = 91; tf_render(&U.modalField, true, SF(36)); g_tfLayer = 0; }
        CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childGap = S(8), .padding = { 0, 0, S(4), 0 } } }) {
            Spacer();
            if (Button(_("Cancel"), ICON_NONE, BTN_SECONDARY, true)) cancelClicked = true;
            if (Button(U.modalOk, ICON_NONE, U.modal == MODAL_CONFIRM ? BTN_DANGER : BTN_PRIMARY, true)) okClicked = true;
        }
    }
    if (okClicked) submit_modal();
    else if (cancelClicked) close_modal();
}

static void DragGhost(void) {
    if (!U.drag.active) return;
    Pane *src = &U.panes[U.drag.pane];
    const char *label = NULL;
    int n = pane_selected_count(src, NULL);
    for (int v = 0; v < src->visCount && n == 1; v++) if (src->items[src->vis[v]].selected) label = src->items[src->vis[v]].name;
    bool outside = U.in->mouseX < 0 || U.in->mouseY < 0 || U.in->mouseX >= U.in->windowW || U.in->mouseY >= U.in->windowH;
    TaskView exp;
    bool exporting = U.drag.exportTaskId > 0 && core_get_task(U.drag.exportTaskId, &exp);
    float gx = fminf(fmaxf(U.in->mouseX + SF(16), 0), U.in->windowW - SF(260));
    float gy = fminf(fmaxf(U.in->mouseY + SF(12), 0), U.in->windowH - SF(60));
    CLAY(CLAY_ID("DragGhost"), {
        .layout = { .padding = { S(12), S(14), S(8), S(8) }, .childGap = S(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = g_theme.ghost,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(10)),
        .border = { .color = C_ACCENT, .width = CLAY_BORDER_OUTSIDE(1) },
        .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .offset = { gx, gy }, .zIndex = 100, .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
    }) {
        IconId ic;
        Clay_Color col;
        if (label) {
            bool isDir = false;
            for (int v = 0; v < src->visCount; v++) if (src->items[src->vis[v]].selected) isDir = src->items[src->vis[v]].isDir;
            file_icon_for(label, isDir, &ic, &col);
        } else { ic = ICON_FILES; col = C_TEXT; }
        Icon(ic, col, SF(20));
        CLAY_AUTO_ID({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = S(2) } }) {
            CLAY_TEXT(label ? STR(label) : FMT(_n("%d item", "%d items", n), n), T(FONT_MEDIUM, C_TEXT));
            if (outside && U.drag.pane == PANE_REMOTE) {
                if (exporting && exp.state != TS_DONE) {
                    double f = exp.total ? (double)exp.done / (double)exp.total : 0;
                    CLAY_TEXT(FMT(_("Preparing for drop... %d%%"), (int)(f * 100)), T(FONT_SMALL, C_WARN));
                } else {
                    CLAY_TEXT(STR(_("Release to copy here")), T(FONT_SMALL, C_ACCENT));
                }
            } else if (outside) {
                CLAY_TEXT(STR(_("Drag to another app")), T(FONT_SMALL, C_ACCENT));
            } else if (Clay_PointerOver(pane_id(1 - U.drag.pane))) {
                CLAY_TEXT(U.drag.pane == PANE_LOCAL ? STR(_("Release to upload to the phone")) : STR(_("Release to download to this computer")), T(FONT_SMALL, C_ACCENT));
            } else {
                CLAY_TEXT(U.drag.pane == PANE_LOCAL ? STR(_("Drop on the phone to upload")) : STR(_("Drop on the computer or outside the window")), T(FONT_SMALL, C_TEXT_DIM));
            }
        }
    }
}

static void Tooltip(void) {
    if (!U.tipSeen || U.tipId == 0 || U.time - U.tipStart < 0.5 || U.drag.active || U.ctxOpen || U.modal != MODAL_NONE) return;
    CLAY(CLAY_ID("Tooltip"), {
        .layout = { .padding = { S(8), S(8), S(4), S(5) } },
        .backgroundColor = g_theme.tipBg,
        .cornerRadius = CLAY_CORNER_RADIUS(SF(6)),
        .floating = { .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = U.tipId,
                      .attachPoints = { CLAY_ATTACH_POINT_CENTER_TOP, CLAY_ATTACH_POINT_CENTER_BOTTOM }, .offset = { 0, SF(6) },
                      .zIndex = 120, .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
    }) {
        CLAY_TEXT(STR(U.tipText), T(FONT_SMALL, g_theme.tipText));
    }
}

static void StatusBar(void) {
    CLAY(CLAY_ID("StatusBar"), {
        .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SF(28)) }, .padding = { S(14), S(14), 0, 0 }, .childGap = S(10),
                    .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
        .backgroundColor = C_HEADER,
        .border = { .color = C_BORDER, .width = { 0, 0, 1, 0, 0 } },
    }) {
        bool fresh = U.time - U.statusTime < 8.0;
        if (U.status[0]) {
            if (U.statusError) Icon(ICON_WARNING, C_DANGER, SF(14));
            CLAY_AUTO_ID({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) } }, .clip = { .horizontal = true } }) {
                CLAY_TEXT(STR(U.status), T(FONT_SMALL, U.statusError ? (fresh ? g_theme.dangerText : C_TEXT_MUTE) : (fresh ? C_TEXT_DIM : C_TEXT_MUTE)));
            }
        } else {
            Spacer();
        }
        CLAY_AUTO_ID({ .layout = { .sizing = { CLAY_SIZING_FIXED(SF(8)), CLAY_SIZING_FIXED(SF(8)) } },
                       .backgroundColor = U.serverOk ? C_ACCENT : C_DANGER, .cornerRadius = CLAY_CORNER_RADIUS(SF(4)) }) {}
        CLAY_TEXT(U.serverOk ? FMT(_n("adb connected  -  %d device", "adb connected  -  %d devices", U.deviceCount), U.deviceCount) : STR(_("adb offline")),
                  T(FONT_SMALL, C_TEXT_MUTE));
    }
}

// ---------------------------------------------------------------------------
// Input handling outside of layout
// ---------------------------------------------------------------------------
static void ensure_cursor_visible(Pane *p, int paneIdx) {
    Clay_ScrollContainerData sd = Clay_GetScrollContainerData(pane_list_id(paneIdx));
    if (!sd.found || p->cursor < 0) return;
    float rowH = roundf(SF(30)), pad = SF(6);
    float top = pad + p->cursor * rowH, bottom = top + rowH;
    float view = sd.scrollContainerDimensions.height;
    float scroll = -sd.scrollPosition->y;
    if (top < scroll) scroll = top - pad;
    else if (bottom > scroll + view) scroll = bottom - view + pad;
    if (scroll < 0) scroll = 0;
    sd.scrollPosition->y = -scroll;
}

static void handle_keyboard(void) {
    const UiInput *in = U.in;
    if (in->ctrl && (in->kPlus || in->kMinus || in->k0)) {
        float z = U.zoom;
        if (in->kPlus) z += 0.1f;
        if (in->kMinus) z -= 0.1f;
        if (in->k0) z = 1.0f;
        apply_zoom(z);
        return;
    }
    if (U.modal == MODAL_SETUP) {
        // Enter: next step (Done on the last one); Escape: one step back
        if (in->kEnter && !U.modalJustOpened) {
            if (SU.step < SETUP_STEPS - 1) setup_go(SU.step + 1);
            else setup_finish();
        } else if (in->kEscape && SU.step > 0) setup_go(SU.step - 1);
        U.modalJustOpened = false;
        return;
    }
    if (U.modal != MODAL_NONE) {
        if ((U.modal == MODAL_INPUT || U.modal == MODAL_CONFLICT) && !U.modalJustOpened) tf_handle(&U.modalField, in);
        if (U.modal == MODAL_CONFLICT) {
            if (in->kEnter && !U.modalJustOpened) answer_conflict(CONFLICT_RENAME);
            else if (in->kEscape) answer_conflict(CONFLICT_SKIP);
        }
        else if (in->kEnter && !U.modalJustOpened) submit_modal();
        else if (in->kEscape) close_modal();
        U.modalJustOpened = false;
        return;
    }
    if (g_drivesOpen && in->kEscape) { g_drivesOpen = false; return; }
    if (g_storageOpen && in->kEscape) { g_storageOpen = false; return; }
    if (mirror_ui_keys(in)) return;
    if (U.ctxOpen && in->kEscape) { U.ctxOpen = false; return; }
    if (U.deviceMenuOpen && in->kEscape) { U.deviceMenuOpen = false; return; }
    if (in->kEscape && U.drag.pressed) { U.drag.pressed = U.drag.active = false; return; }

    // path editing
    for (int i = 0; i < 2; i++) {
        Pane *p = &U.panes[i];
        if (!p->editingPath) continue;
        tf_handle(&p->pathField, in);
        if (in->kEnter) {
            char path[PLAT_PATH_MAX];
            str_copy(path, sizeof(path), p->pathField.buf);
            str_trim(path);
            if (i == PANE_REMOTE && path[0] != '/') { set_status(true, _("Phone paths must start with /")); }
            else pane_navigate(p, path);
            p->editingPath = false;
        } else if (in->kEscape) {
            p->editingPath = false;
        }
        return;
    }

    if (in->ctrl && in->k1) set_tab(TAB_FILES);
    if (in->ctrl && in->k2) set_tab(TAB_INSTALL);
    if (in->ctrl && in->k3) set_tab(TAB_APPS);
    if (in->ctrl && in->k4) set_tab(TAB_SETTINGS);
    if (in->ctrl && in->kH) {
        U.showHidden = !U.showHidden;
        pane_rebuild_visible(P_local());
        pane_rebuild_visible(P_remote());
        set_status(false, U.showHidden ? _("Showing hidden files") : _("Hiding hidden files"));
    }
    if (U.tab == TAB_APPS) { apps_keyboard(in); return; }
    if (in->kF5) { pane_refresh(P_local()); pane_refresh(P_remote()); }
    if (U.tab != TAB_FILES) return;
    if (in->ctrl && in->kTab) { cycle_device(in->shift ? -1 : 1); return; }

    int pi = U.activePane;
    Pane *p = &U.panes[pi];
    if (pi == PANE_REMOTE && !U.deviceReady) return;
    if (in->kTab) { U.activePane = 1 - U.activePane; return; }
    if (in->ctrl && in->kA) { for (int v = 0; v < p->visCount; v++) p->items[p->vis[v]].selected = true; return; }
    if (in->ctrl && in->kL) {
        p->editingPath = true;
        tf_set_selected(&p->pathField, p->path);
        return;
    }
    if (in->kBackspace || (in->alt && in->kUp)) { act_up(pi); return; }
    if (in->alt && (in->kLeft || in->kRight)) { pane_go(p, in->kLeft ? -1 : 1); return; }
    if (in->kDelete && pi == PANE_REMOTE) { act_delete_remote(); return; }
    if (in->kDelete && pi == PANE_LOCAL) { act_delete_local(in->shift); return; }
    if (in->kF2 && pi == PANE_REMOTE) { act_rename_remote(); return; }
    if (in->kEnter && p->cursor >= 0 && p->cursor < p->visCount) {
        if (pane_selected_count(p, NULL) > 1 && !p->items[p->vis[p->cursor]].isDir) act_copy_to_other(pi);
        else act_open_row(pi, p->cursor);
        return;
    }
    int move = 0;
    if (in->kUp) move = -1;
    if (in->kDown) move = 1;
    if (in->kPageUp) move = -10;
    if (in->kPageDown) move = 10;
    if (in->kHome && !in->alt) move = -1000000;
    if (in->kEnd) move = 1000000;
    if (move && p->visCount > 0) {
        int c = p->cursor < 0 ? (move > 0 ? -1 : p->visCount) : p->cursor;
        c += move;
        if (c < 0) c = 0;
        if (c >= p->visCount) c = p->visCount - 1;
        if (in->shift) {
            if (p->anchor < 0) p->anchor = c;
            pane_select_range(p, p->anchor, c, false);
            p->cursor = c;
        } else {
            pane_select_only(p, c);
        }
        p->scrollToCursor = true;
    }
}

static void handle_dropped_files(void) {
    const UiInput *in = U.in;
    if (in->droppedCount <= 0) return;
    // ignore our own temp exports dropped back onto the window
    char **paths = (char **)calloc((size_t)in->droppedCount, sizeof(char *));
    int n = 0;
    for (int i = 0; i < in->droppedCount; i++) {
        if (path_is_inside(in->dropped[i], plat_app_temp_dir())) continue;
        paths[n++] = in->dropped[i];
    }
    if (n == 0) { free(paths); return; }
    if (M.m && Clay_PointerOver(CLAY_ID("MirrorPanel")) && !strcmp(M.serial, U.serial)) {
        // onto the phone screen: install packages, copy anything else to Download
        bool allPkgs = true;
        for (int i = 0; i < n; i++) if (!install_is_package_file(paths[i])) allPkgs = false;
        if (allPkgs) act_install_paths(paths, n);
        else act_upload_paths(paths, n, "/sdcard/Download");
        free(paths);
        return;
    }
    if (U.tab == TAB_INSTALL) {
        act_install_paths(paths, n);
    } else {
        Pane *r = P_remote();
        char dest[PLAT_PATH_MAX];
        str_copy(dest, sizeof(dest), r->path);
        if (Clay_PointerOver(pane_id(PANE_REMOTE)) && r->hoverRow >= 0 && r->hoverRow < r->visCount && r->items[r->vis[r->hoverRow]].isDir)
            path_join_remote(dest, sizeof(dest), r->path, r->items[r->vis[r->hoverRow]].name);
        bool allPkgs = true;
        for (int i = 0; i < n; i++) if (!install_is_package_file(paths[i])) allPkgs = false;
        if (Clay_PointerOver(pane_id(PANE_LOCAL))) {
            // dropping onto the computer pane: just navigate there
            bool isDir = false;
            if (plat_stat(paths[0], &isDir, NULL, NULL)) {
                char target[PLAT_PATH_MAX];
                if (isDir) str_copy(target, sizeof(target), paths[0]);
                else if (!path_parent_local(target, sizeof(target), paths[0])) str_copy(target, sizeof(target), paths[0]);
                pane_navigate(P_local(), target);
                set_status(false, _("Showing %s - drop on the phone panel to upload"), target);
            }
        } else {
            act_upload_paths(paths, n, dest);
            if (allPkgs && U.deviceReady) set_status(false, _("Uploading to %s  (tip: use the Install APK tab to install packages)"), dest);
        }
    }
    free(paths);
}

static void finish_internal_drop(void) {
    DragState *d = &U.drag;
    int target = -1;
    if (Clay_PointerOver(pane_id(PANE_LOCAL))) target = PANE_LOCAL;
    else if (Clay_PointerOver(pane_id(PANE_REMOTE))) target = PANE_REMOTE;
    if (target < 0 || target == d->pane) return;
    Pane *src = &U.panes[d->pane];
    Pane *dst = &U.panes[target];
    int n = 0;
    char **paths = pane_selected_paths(src, &n);
    char dest[PLAT_PATH_MAX];
    str_copy(dest, sizeof(dest), dst->path);
    if (dst->hoverRow >= 0 && dst->hoverRow < dst->visCount && dst->items[dst->vis[dst->hoverRow]].isDir) {
        if (target == PANE_REMOTE) path_join_remote(dest, sizeof(dest), dst->path, dst->items[dst->vis[dst->hoverRow]].name);
        else path_join_local(dest, sizeof(dest), dst->path, dst->items[dst->vis[dst->hoverRow]].name);
    }
    if (target == PANE_REMOTE) act_upload_paths(paths, n, dest);
    else act_download_paths(paths, n, dest);
    free_path_list(paths, n);
}

static void drag_reset(void) {
    DragState *d = &U.drag;
    if (d->exportTaskId > 0) {
        TaskView tv;
        if (core_get_task(d->exportTaskId, &tv) && (tv.state == TS_RUNNING || tv.state == TS_QUEUED)) core_cancel_task(d->exportTaskId);
    }
    free_path_list(d->osPaths, d->osCount);
    memset(d, 0, sizeof(*d));
}

static void update_drag(void) {
    DragState *d = &U.drag;
    const UiInput *in = U.in;
    if (!d->pressed) return;
    if (d->startOsDrag) return;   // waiting for ui_after_frame

    if (!d->active && in->mouseDown) {
        float dx = in->mouseX - d->startX, dy = in->mouseY - d->startY;
        if (dx * dx + dy * dy > SF(6) * SF(6)) {
            d->active = true;
            d->deferSelect = false;
            U.ctxOpen = false;
        }
    }
    if (in->mouseReleased || !in->mouseDown) {
        if (d->active) finish_internal_drop();
        else if (d->deferSelect) pane_select_only(&U.panes[d->pane], d->pressRow);
        drag_reset();
        return;
    }
    if (!d->active) return;

    bool outside = in->mouseX < 0 || in->mouseY < 0 || in->mouseX >= in->windowW || in->mouseY >= in->windowH;
    if (!outside) return;
    Pane *src = &U.panes[d->pane];
    if (d->pane == PANE_LOCAL) {
        if (!src->path[0]) return;
        d->osPaths = pane_selected_paths(src, &d->osCount);
        d->osIsTemp = false;
        d->startOsDrag = d->osCount > 0;
        return;
    }
    // remote -> export to temp first
    if (!U.deviceReady) return;
    if (d->exportTaskId == 0) {
        int n = 0;
        char **paths = pane_selected_paths(src, &n);
        if (n > 0) d->exportTaskId = core_add_drag_export(U.serial, (const char *const *)paths, n);
        free_path_list(paths, n);
        return;
    }
    TaskView tv;
    if (!core_get_task(d->exportTaskId, &tv)) return;
    if (tv.state == TS_DONE) {
        if (core_take_export_paths(d->exportTaskId, &d->osPaths, &d->osCount)) {
            d->osIsTemp = true;
            d->startOsDrag = d->osCount > 0;
        }
    } else if (tv.state == TS_FAILED || tv.state == TS_CANCELLED) {
        set_status(true, _("Could not prepare files for dragging: %s"), tv.message);
        drag_reset();
    }
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------
static void process_deferred(void) {
    for (int i = 0; i < 2; i++) {
        Pane *p = &U.panes[i];
        if (p->navRequested) {
            p->navRequested = false;
            p->refreshRequested = false;
            if (i == PANE_LOCAL) pane_load_local(p, p->navPath, false);
            else pane_load_remote(p, p->navPath, false);
        } else if (p->refreshRequested) {
            p->refreshRequested = false;
            if (i == PANE_LOCAL) pane_load_local(p, p->path, true);
            else pane_load_remote(p, p->path, true);
        }
        if (i == PANE_REMOTE) pane_poll_remote(p);
        if (p->scrollToTop) {
            Clay_ScrollContainerData sd = Clay_GetScrollContainerData(pane_list_id(i));
            if (sd.found) { sd.scrollPosition->y = 0; p->scrollToTop = false; }
        }
        if (p->scrollToCursor) { ensure_cursor_visible(p, i); p->scrollToCursor = false; }
    }
    apps_poll();
    QuickResult qr;
    while (core_take_quick_result(&qr)) {
        set_status(!qr.ok, "%s", qr.message);
        if (qr.refresh) pane_refresh(P_remote());
    }
    uint32_t fc = core_finished_counter();
    if (fc != U.finishedCounter) {
        U.finishedCounter = fc;
        pane_refresh(P_local());
        pane_refresh(P_remote());
        // report the most recently finished task
        for (int i = U.taskCount - 1; i >= 0; i--) {
            TaskView *t = &U.tasks[i];
            if (t->kind == TASK_DRAG_EXPORT) continue;
            TaskView now;
            if (core_get_task(t->id, &now) && now.state >= TS_DONE && t->state < TS_DONE) {
                set_status(now.state == TS_FAILED, "%s: %s", now.title, now.message);
                break;
            }
        }
    }
}

static void handle_clay_error(Clay_ErrorData e) {
    fprintf(stderr, "[clay] %.*s\n", e.errorText.length, e.errorText.chars);
}

// Copies settings that live in the UI state into g_settings (marks them for saving).
static void sync_settings(void) {
    if (fabsf(g_settings.zoom - U.zoom) > 0.001f || g_settings.showHidden != U.showHidden || g_settings.installFlags != U.installFlags) {
        g_settings.zoom = U.zoom;
        g_settings.showHidden = U.showHidden;
        g_settings.installFlags = U.installFlags;
        settings_touch();
    }
}

static Clay_Arena g_clayArena;

void ui_init(float scale) {
    memset(&U, 0, sizeof(U));
    opened_files_cleanup();
    g_arena = (char *)malloc(ARENA_SIZE);
    U.dpi = scale > 0.5f ? scale : 1.0f;
    U.zoom = g_settings.zoom >= 0.7f && g_settings.zoom <= 2.0f ? g_settings.zoom : 1.0f;
    U.scale = U.dpi * U.zoom;
    U.pendingScale = U.scale;
    U.installFlags = g_settings.installFlags;
    U.showHidden = g_settings.showHidden;
    U.activePane = PANE_LOCAL;
    U.tabSwitchAt = -100;
    U.appLastClickRow = -1;
    apps_init();

    // Sized from measurement: the busiest screen in the e2e run (mirror panel + dialog +
    // two virtualised file lists) needs ~410 elements and ~380 cached words, so 4096 /
    // 8192 is ~10x headroom while the arena drops from 11 MB to under 3 MB.
    Clay_SetMaxElementCount(4096);
    Clay_SetMaxMeasureTextCacheWordCount(8192);
    uint32_t mem = Clay_MinMemorySize();
    g_clayArena = Clay_CreateArenaWithCapacityAndMemory(mem, malloc(mem));
    Clay_Initialize(g_clayArena, (Clay_Dimensions){ 1200, 760 }, (Clay_ErrorHandler){ handle_clay_error, NULL });
    Clay_SetMeasureTextFunction(renderer_measure_text, NULL);
    renderer_load_fonts(U.scale);

    for (int i = 0; i < 2; i++) {
        U.panes[i].kind = i;
        U.panes[i].cursor = -1;
        U.panes[i].anchor = -1;
        U.panes[i].lastClickRow = -1;
    }
    pane_navigate(P_local(), plat_home_dir());
    str_copy(P_remote()->path, sizeof(P_remote()->path), remote_home());
    set_status(false, _("Welcome to ADBuddy - looking for devices..."));
}

void ui_set_dpi_scale(float dpi) {
    if (dpi < 0.5f || dpi > 4.0f || fabsf(dpi - U.dpi) < 0.01f) return;
    U.dpi = dpi;
    U.pendingScale = U.dpi * U.zoom;
}

float ui_dpi_scale(void) { return U.dpi; }

void ui_shutdown(void) {
    // let a running delete finish rather than stop halfway through a folder
    while (g_localDel) { local_delete_poll(); if (g_localDel) plat_sleep_ms(20); }
    mirror_ui_stop();
    mirror_ui_close_child();
    sync_settings();
    if (U.settingsDirty) settings_save();
    apps_shutdown();
    adbsetup_shutdown();
    free(U.apps);
    free(U.appVis);
    pane_free_items(P_local());
    pane_free_items(P_remote());
    free(P_local()->vis);
    free(P_remote()->vis);
    drag_reset();
    close_modal();
    renderer_unload_fonts();
    free(g_arena);
}

Clay_RenderCommandArray ui_frame(const UiInput *in) {
    U.in = in;
    U.time = in->time;
    U.cursor = MOUSE_CURSOR_DEFAULT;
    U.tipSeen = false;
    g_frameNo++;
    g_menuItemSeq = 0;
    g_arenaUsed = 0;
    g_iconSeq = 0;

    if (U.pendingScale != U.scale) {
        U.scale = U.pendingScale;
        renderer_load_fonts(U.scale);
        Clay_ResetMeasureTextCache();
        if (U.zoomChanged) set_status(false, _("Zoom %d%%"), (int)lroundf(U.zoom * 100));
        U.zoomChanged = false;
    }

    // background state
    uint64_t now = plat_time_ms();
    if (now - U.lastDevicePoll > 250) { U.lastDevicePoll = now; update_devices(); }
    process_deferred();   // uses last frame's task snapshot to detect finished tasks
    U.taskCount = core_snapshot_tasks(U.tasks, CORE_MAX_TASKS);
    U.activeTasks = 0;
    for (int i = 0; i < U.taskCount; i++) if (U.tasks[i].state == TS_RUNNING || U.tasks[i].state == TS_QUEUED) U.activeTasks++;
    update_conflicts();
    setup_poll();

    // Clay input
    Clay_SetLayoutDimensions((Clay_Dimensions){ in->windowW, in->windowH });
    Clay_SetPointerState((Clay_Vector2){ in->mouseX, in->mouseY }, in->mouseDown);
    Clay_UpdateScrollContainers(false, (Clay_Vector2){ 0, 0 }, in->dt);   // wheel: see smooth_scroll_update
    smooth_scroll_update(in, U.modal == MODAL_NONE && !U.ctxOpen && !U.deviceMenuOpen && !g_drivesOpen && !g_storageOpen && !mirror_pointer_over_screen());

    handle_keyboard();
    open_update();
    mirror_ui_update();
    local_delete_poll();
    mirror_ui_mouse(in);
    handle_dropped_files();

    // Close menus when clicking elsewhere (before layout so the click isn't eaten)
    if (U.deviceMenuOpen && in->mousePressed && !Clay_PointerOver(CLAY_ID("DeviceMenu")) && !Clay_PointerOver(CLAY_ID("DeviceButton"))) U.deviceMenuOpen = false;
    if (g_drivesOpen && in->mousePressed && !Clay_PointerOver(CLAY_ID("DrivesMenu")) && !Clay_PointerOver(CLAY_ID("DrivesButton"))) g_drivesOpen = false;
    if (g_storageOpen && in->mousePressed && !Clay_PointerOver(CLAY_ID("StorageMenu")) && !Clay_PointerOver(CLAY_ID("StorageButton"))) g_storageOpen = false;
    if (g_storageOpen && !U.deviceReady) g_storageOpen = false;

    Clay_BeginLayout();
    if (M.windowOnly) {
        // separate phone window: only the phone (and the status line)
        CLAY(CLAY_ID("Root"), {
            .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } },
            .backgroundColor = C_BG,
        }) {
            MirrorPanel(true);
            StatusBar();
        }
    } else
    CLAY(CLAY_ID("Root"), {
        .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } },
        .backgroundColor = C_BG,
    }) {
        Header();
        CLAY(CLAY_ID("Main"), { .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {
            // switching tabs: the new page slides in from the side of its tab and fades in
            float tabT = anim_progress(U.tabSwitchAt, ANIM_TAB_DUR);
            float tabK = ease_out_cubic(tabT);
            float slide = tabK < 1 ? roundf((1 - tabK) * SF(32) * (U.tab > U.tabPrev ? 1.0f : -1.0f)) : 0;
            CLAY(CLAY_ID("Content"), { .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } },
                                       .clip = { .horizontal = slide != 0, .childOffset = { slide, 0 } } }) {
                if (U.tab == TAB_FILES) {
                    CLAY(CLAY_ID("FilesBody"), {
                        .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = { S(12), M.m ? 0 : S(12), S(12), S(12) }, .childGap = S(12) },
                    }) {
                        FilePane(PANE_LOCAL);
                        FilePane(PANE_REMOTE);
                    }
                } else if (U.tab == TAB_INSTALL) {
                    InstallPage();
                } else if (U.tab == TAB_APPS) {
                    AppsPage();
                } else {
                    SettingsPage();
                }
            }
            if (tabT < 1) {
                Clay_ElementData cd = Clay_GetElementData(CLAY_ID("Content"));
                float fade = 1 - ease_out_cubic(fminf(1, tabT * 1.4f));   // gone a little before the slide ends
                Clay_Color veil = C_BG;
                veil.a *= fade;
                if (cd.found && veil.a > 1) {
                    CLAY(CLAY_ID("TabFade"), {
                        .layout = { .sizing = { CLAY_SIZING_FIXED(cd.boundingBox.width), CLAY_SIZING_FIXED(cd.boundingBox.height) } },
                        .backgroundColor = veil,
                        .floating = { .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = CLAY_ID("Content").id, .zIndex = 35,
                                      .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
                    }) {}
                }
            }
            if (M.m) MirrorDock();
        }
        TransfersPanel();
        StatusBar();
    }
    ContextMenu();
    AppContextMenu();
    Modal();
    DragGhost();
    Tooltip();
    U.ctxJustOpened = false;

    // drag & drop state machine (uses hover info gathered during layout)
    if (U.modal == MODAL_NONE) update_drag();

    // theme: follow the chosen mode (and the OS theme in System mode)
    ThemeMode want = theme_resolve((ThemeMode)g_settings.theme);
    if (want != theme_current() && !U.themeReq) {
        U.themeReq = true;
        U.themeReqMode = want;
        Clay_ElementData tb = Clay_GetElementData(CLAY_ID("ThemeToggle"));
        if (U.themeOriginSet) { U.themeReqX = U.themeOriginX; U.themeReqY = U.themeOriginY; }
        else if (tb.found) { U.themeReqX = tb.boundingBox.x + tb.boundingBox.width * 0.5f; U.themeReqY = tb.boundingBox.y + tb.boundingBox.height * 0.5f; }
        else { U.themeReqX = in->windowW * 0.5f; U.themeReqY = in->windowH * 0.5f; }
    }
    U.themeOriginSet = false;

    sync_settings();
    if (U.settingsDirty && U.time - U.settingsChangedAt > 0.4) {
        if (!settings_save()) set_status(true, _("Could not save settings to %s"), settings_path());
        U.settingsDirty = false;
    }
    if (U.drag.active) U.cursor = MOUSE_CURSOR_POINTING_HAND;

    return Clay_EndLayout(in->dt);
}

void ui_after_frame(void) {
    DragState *d = &U.drag;
    if (!d->startOsDrag) return;
    int count = d->osCount;
    DragOutResult r = dragout_files((const char *const *)d->osPaths, d->osCount);
    switch (r) {
    case DRAGOUT_DROPPED:
        set_status(false, _n("Copied %d item to the drop target", "Copied %d items to the drop target", count), count);
        break;
    case DRAGOUT_CANCELLED:
        set_status(false, _("Drag cancelled"));
        break;
    case DRAGOUT_UNSUPPORTED:
        set_status(true, _("Dragging out of the window is not supported on this display server - use the computer panel instead"));
        break;
    default:
        set_status(true, _("Drag and drop failed"));
        break;
    }
    // don't delete exported temp files immediately: the target may still be copying them
    free_path_list(d->osPaths, d->osCount);
    d->osPaths = NULL;
    d->osCount = 0;
    d->exportTaskId = 0;
    memset(d, 0, sizeof(*d));
}

int ui_cursor(void) { return U.cursor; }

bool ui_take_theme_request(int *mode, float *x, float *y) {
    if (!U.themeReq) return false;
    U.themeReq = false;
    *mode = U.themeReqMode;
    *x = U.themeReqX;
    *y = U.themeReqY;
    return true;
}

bool ui_debug_find(const char *name, uint32_t index, float *x, float *y) {
    Clay_String s = { .isStaticallyAllocated = false, .length = (int32_t)strlen(name), .chars = name };
    Clay_ElementData d = Clay_GetElementData(Clay_GetElementIdWithIndex(s, index));
    if (!d.found && index == 0) d = Clay_GetElementData(Clay_GetElementId(s));   // plain CLAY_ID elements
    if (!d.found) return false;
    *x = d.boundingBox.x + d.boundingBox.width * 0.5f;
    *y = d.boundingBox.y + d.boundingBox.height * 0.5f;
    return true;
}

void ui_set_mirror_window(const char *serial) {
    M.windowOnly = true;
    select_device(serial);
    mirror_ui_start(serial);
}

bool ui_should_quit(int *exitCode) {
    if (!M.quit) return false;
    if (exitCode) *exitCode = M.exitCode;
    return true;
}

bool ui_is_busy(void) {
    return M.m != NULL || M.shot != NULL || g_localDel != NULL || U.activeTasks > 0 || U.drag.pressed || U.modal != MODAL_NONE || P_remote()->loading || (U.tab == TAB_INSTALL && anim_on()) || g_openingCount > 0 || U.themeReq || smooth_scrolling() ||
           anim_running() || (U.tab == TAB_APPS && (U.appsSt.loading || U.appsSt.labelsLoading));
}
