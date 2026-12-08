// ADBuddy - Clay render command executor for raylib (UTF-8 aware) + vector icons
#include "raylib.h"
#include "renderer.h"
#include "assets_embedded.h"
#include "iconraster.h"
#include "rlgl.h"   // rlDrawRenderBatchActive: flush before reusing the icon atlas
#include "textlayout.h"
#include "fontfind.h"
#include "i18n.h"
#include "external/stb_truetype.h"   // declarations only; compiled in stbtt_impl.c

#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

static Font  g_fonts[FONT_COUNT];
static int   g_fontSizes[FONT_COUNT];
static bool  g_fontsLoaded;
// Exact (fractional) glyph advances in font pixels, indexed like font.glyphs.
// raylib truncates advanceX to whole pixels, which makes small UI text ~10%
// too narrow and squeezes spaces to almost nothing.
static float *g_advances[FONT_COUNT];
// Baseline (from the top of the line box) and em size in pixels of each UI font:
// Arabic glyphs are drawn on the Latin baseline at the same em size.
static float g_fontAscentPx[FONT_COUNT];
static float g_fontEmPx[FONT_COUNT];

// ---------------------------------------------------------------------------
// Minimal TrueType metrics reader (hhea + hmtx + cmap format 4/12)
// ---------------------------------------------------------------------------
typedef struct TtfMetrics {
    const unsigned char *d; size_t len;
    uint32_t hmtx, cmapSub; int cmapFormat;
    int ascent, descent, numHMetrics, unitsPerEm;
} TtfMetrics;

static uint16_t ttf_u16(const TtfMetrics *m, size_t o) { return o + 2 <= m->len ? (uint16_t)(m->d[o] << 8 | m->d[o + 1]) : 0; }
static uint32_t ttf_u32(const TtfMetrics *m, size_t o) { return o + 4 <= m->len ? ((uint32_t)ttf_u16(m, o) << 16) | ttf_u16(m, o + 2) : 0; }

static bool ttf_open(TtfMetrics *m, const unsigned char *d, size_t len) {
    memset(m, 0, sizeof(*m)); m->d = d; m->len = len;
    uint32_t hhea = 0, cmap = 0, head = 0;
    int n = ttf_u16(m, 4);
    for (int i = 0; i < n; i++) {
        size_t rec = 12 + (size_t)i * 16;
        uint32_t tag = ttf_u32(m, rec), off = ttf_u32(m, rec + 8);
        if (tag == 0x68686561u) hhea = off;        // 'hhea'
        else if (tag == 0x686D7478u) m->hmtx = off; // 'hmtx'
        else if (tag == 0x636D6170u) cmap = off;    // 'cmap'
        else if (tag == 0x68656164u) head = off;    // 'head'
    }
    if (!hhea || !m->hmtx || !cmap || !head) return false;
    m->unitsPerEm = ttf_u16(m, head + 18);
    m->ascent = (int16_t)ttf_u16(m, hhea + 4);
    m->descent = (int16_t)ttf_u16(m, hhea + 6);
    m->numHMetrics = ttf_u16(m, hhea + 34);
    int subs = ttf_u16(m, cmap + 2);
    for (int i = 0; i < subs; i++) {
        size_t rec = cmap + 4 + (size_t)i * 8;
        int plat = ttf_u16(m, rec), enc = ttf_u16(m, rec + 2);
        uint32_t off = cmap + ttf_u32(m, rec + 4);
        int fmt = ttf_u16(m, off);
        bool unicode = plat == 0 || (plat == 3 && (enc == 1 || enc == 10));
        if (!unicode || (fmt != 4 && fmt != 12)) continue;
        if (!m->cmapSub || fmt == 12) { m->cmapSub = off; m->cmapFormat = fmt; }
    }
    return m->cmapSub && m->numHMetrics > 0 && m->ascent - m->descent > 0 && m->unitsPerEm > 0;
}

static int ttf_glyph(const TtfMetrics *m, int cp) {
    uint32_t t = m->cmapSub;
    if (m->cmapFormat == 12) {
        uint32_t groups = ttf_u32(m, t + 12);
        for (uint32_t g = 0; g < groups; g++) {
            size_t o = t + 16 + (size_t)g * 12;
            uint32_t a = ttf_u32(m, o), b = ttf_u32(m, o + 4);
            if ((uint32_t)cp >= a && (uint32_t)cp <= b) return (int)(ttf_u32(m, o + 8) + ((uint32_t)cp - a));
        }
        return 0;
    }
    if (cp > 0xFFFF) return 0;
    int segs = ttf_u16(m, t + 6) / 2;
    size_t ends = t + 14, starts = ends + (size_t)segs * 2 + 2, deltas = starts + (size_t)segs * 2, ranges = deltas + (size_t)segs * 2;
    for (int i = 0; i < segs; i++) {
        int end = ttf_u16(m, ends + (size_t)i * 2), start = ttf_u16(m, starts + (size_t)i * 2);
        if (cp > end) continue;
        if (cp < start) return 0;
        int delta = (int16_t)ttf_u16(m, deltas + (size_t)i * 2);
        size_t ro = ranges + (size_t)i * 2;
        int rangeOffset = ttf_u16(m, ro);
        if (!rangeOffset) return (cp + delta) & 0xFFFF;
        int g = ttf_u16(m, ro + (size_t)rangeOffset + (size_t)(cp - start) * 2);
        return g ? (g + delta) & 0xFFFF : 0;
    }
    return 0;
}

static int ttf_advance_units(const TtfMetrics *m, int glyph) {
    if (glyph >= m->numHMetrics) glyph = m->numHMetrics - 1;
    return ttf_u16(m, m->hmtx + (size_t)glyph * 4);
}

static float glyph_advance(int fontIdx, const Font *font, int gi) {
    if (g_advances[fontIdx]) return g_advances[fontIdx][gi];
    return font->glyphs[gi].advanceX ? (float)font->glyphs[gi].advanceX : font->recs[gi].width + (float)font->glyphs[gi].offsetX;
}

// UI font sizes as em sizes in pixels at 100% scale (the "font-size" a browser or
// Windows would use). raylib/stb_truetype instead size fonts by line height
// (ascent - descent), which for Roboto is 1.32 em, so these are converted below.
static const float kFontEmPx[FONT_COUNT] = { 13.0f, 11.5f, 13.0f, 16.0f, 22.0f };

// Coverage -> alpha curve applied to the glyph atlas. stb_truetype produces linear,
// unhinted coverage; blended in sRGB, light text on our dark background loses its
// anti-aliased edges and looks thin and soft. Lifting partial coverage restores the
// stem weight and makes small text read crisper. Fully covered/empty pixels keep
// their value.
#define FONT_COVERAGE_GAMMA 1.45f

// Glyph bitmaps are packed into rows ("shelves"), tallest first, in an atlas whose
// height is trimmed to what is used. raylib's GenImageFontAtlas rounds to a power of
// two from a rough area estimate with 4 px of padding, which left most of each atlas
// empty: 6 MB of textures at 100% scale and 14 MB at 200%, versus ~1.3 / ~4.5 MB here.
// One pixel of padding is enough because text is drawn 1:1 on whole pixels with point
// sampling (see draw_text_line), so neighbouring glyphs can never bleed in.
#define FONT_GLYPH_PADDING 1

static const GlyphInfo *g_sortGlyphs;
static int cmp_glyph_index(const void *a, const void *b) {
    const GlyphInfo *ga = &g_sortGlyphs[*(const int *)a], *gb = &g_sortGlyphs[*(const int *)b];
    if (ga->image.height != gb->image.height) return gb->image.height - ga->image.height;
    return *(const int *)a - *(const int *)b;   // stable
}

static Image pack_font_atlas(const GlyphInfo *glyphs, int count, int pad, Rectangle **outRecs) {
    Image atlas = { 0 };
    Rectangle *recs = (Rectangle *)MemAlloc((unsigned int)(sizeof(Rectangle) * (size_t)(count > 0 ? count : 1)));
    int *order = (int *)malloc(sizeof(int) * (size_t)(count > 0 ? count : 1));
    *outRecs = recs;
    if (!recs || !order) { free(order); return atlas; }
    long area = 0;
    int widest = 0;
    for (int i = 0; i < count; i++) {
        order[i] = i;
        area += (long)(glyphs[i].image.width + 2 * pad) * (glyphs[i].image.height + 2 * pad);
        if (glyphs[i].image.width + 2 * pad > widest) widest = glyphs[i].image.width + 2 * pad;
    }
    g_sortGlyphs = glyphs;
    qsort(order, (size_t)count, sizeof(int), cmp_glyph_index);
    // a roughly square atlas, width a multiple of 64 (shelf packing wastes ~10%)
    int width = ((int)ceilf(sqrtf((float)area * 1.12f)) + 63) / 64 * 64;
    if (width < widest) width = (widest + 63) / 64 * 64;
    int x = 0, y = 0, shelfH = 0;
    for (int k = 0; k < count; k++) {
        const GlyphInfo *g = &glyphs[order[k]];
        int w = g->image.width + 2 * pad, h = g->image.height + 2 * pad;
        if (x + w > width) { x = 0; y += shelfH; shelfH = 0; }
        recs[order[k]] = (Rectangle){ (float)(x + pad), (float)(y + pad), (float)g->image.width, (float)g->image.height };
        x += w;
        if (h > shelfH) shelfH = h;
    }
    int height = (y + shelfH + 3) / 4 * 4;
    free(order);
    // white + coverage-as-alpha, like raylib's atlas after its GRAY_ALPHA conversion
    unsigned char *px = (unsigned char *)MemAlloc((unsigned int)((size_t)width * (size_t)(height > 0 ? height : 1) * 2));
    if (!px) return atlas;
    for (size_t i = 0, n = (size_t)width * (size_t)height; i < n; i++) px[i * 2] = 255;
    unsigned char lut[256];   // see FONT_COVERAGE_GAMMA
    for (int v = 0; v < 256; v++) lut[v] = (unsigned char)lroundf(powf((float)v / 255.0f, 1.0f / FONT_COVERAGE_GAMMA) * 255.0f);
    for (int i = 0; i < count; i++) {
        const Image *im = &glyphs[i].image;
        if (!im->data || im->format != PIXELFORMAT_UNCOMPRESSED_GRAYSCALE) continue;
        const unsigned char *src = (const unsigned char *)im->data;
        int ox = (int)recs[i].x, oy = (int)recs[i].y;
        for (int row = 0; row < im->height; row++)
            for (int col = 0; col < im->width; col++)
                px[((size_t)(oy + row) * (size_t)width + (size_t)(ox + col)) * 2 + 1] = lut[src[row * im->width + col]];
    }
    atlas.data = px;
    atlas.width = width;
    atlas.height = height;
    atlas.mipmaps = 1;
    atlas.format = PIXELFORMAT_UNCOMPRESSED_GRAY_ALPHA;
    return atlas;
}

static Font load_font_sharp(const unsigned char *data, int len, int size, const int *cps, int cpCount) {
    Font font = { 0 };
    font.baseSize = size;
    font.glyphs = LoadFontData(data, len, size, cps, cpCount, FONT_DEFAULT, &font.glyphCount);
    if (!font.glyphs) return font;
    font.glyphPadding = FONT_GLYPH_PADDING;
    Image atlas = pack_font_atlas(font.glyphs, font.glyphCount, font.glyphPadding, &font.recs);
    if (atlas.data) font.texture = LoadTextureFromImage(atlas);
    // Drawing only needs the GPU atlas plus recs/offsets/advances. LoadFontFromMemory
    // would keep a CPU copy of every glyph bitmap (5 fonts x ~950 glyphs) that nothing
    // here reads, so free them instead. UnloadFont copes with the empty images.
    for (int i = 0; i < font.glyphCount; i++) {
        UnloadImage(font.glyphs[i].image);
        font.glyphs[i].image = (Image){ 0 };
    }
    UnloadImage(atlas);
    return font;
}

// Codepoints baked into the font atlases (the ranges textlayout draws with the Latin
// font): Latin, Latin-1, Latin Extended A/B/Additional, Greek, Cyrillic, punctuation.
static int *build_codepoints(int *count) {
    const uint32_t (*ranges)[2];
    int nr = tl_latin_ranges(&ranges);
    int n = 0;
    for (int i = 0; i < nr; i++) n += (int)(ranges[i][1] - ranges[i][0] + 1);
    int *cps = (int *)malloc(sizeof(int) * (size_t)n);
    if (!cps) { *count = 0; return NULL; }
    int k = 0;
    for (int i = 0; i < nr; i++)
        for (uint32_t c = ranges[i][0]; c <= ranges[i][1]; c++) cps[k++] = (int)c;
    *count = n;
    return cps;
}

static void icon_atlas_release(void);
static float g_iconScale = 1.0f;
static float g_mirrorW;   // > 0: draw everything mirrored in a window this wide (right-to-left languages)

static bool icon_is_directional(IconId icon) {
    return icon == ICON_ARROW_LEFT || icon == ICON_ARROW_RIGHT || icon == ICON_CHEVRON_LEFT || icon == ICON_CHEVRON_RIGHT;
}

// ---------------------------------------------------------------------------
// Other scripts (Arabic, Hebrew, Indic, Thai, CJK, system fallback fonts): shaped by
// HarfBuzz (textlayout.c), rasterized by glyph index with stb_truetype into an atlas
// filled on demand (nothing is allocated until the first such text is drawn). Each
// glyph is cached at 4 horizontal sub-pixel positions so joined letters line up
// exactly; drawn 1:1 with point sampling like the Latin text.
// ---------------------------------------------------------------------------
#define AR_SUBPIXELS   4
#define AR_CACHE_SLOTS 4096   // power of two
typedef struct ArSlot { uint64_t key; Rectangle src; int16_t x0, y0; } ArSlot;
typedef struct FaceSrc { stbtt_fontinfo info[2]; bool ready; FontFile file; } FaceSrc;
static FaceSrc    g_face[TL_MAX_FACES + 1];   // [0] = Latin (unused here)
static int        g_bundledFaces;              // faces from the embedded fonts
static char       g_textLang[16] = "en";
static uint8_t    g_noFont[0x40000 / 128 / 8]; // 128-codepoint blocks no system font has
static ArSlot    *g_arSlots;
static int        g_arUsed;
static Texture2D  g_arAtlas;
static int        g_arSide, g_arShelfX, g_arShelfY, g_arShelfH;
static unsigned char *g_arBmp, *g_arPx;
static int        g_arBmpCap;
static double     g_arLastUse;                 // g_frameTime of the last glyph drawn from the atlas
static double     g_frameTime;                 // GetTime() at the start of renderer_draw
// System fonts and the glyph atlas are given back after this long without drawing
// anything with them (e.g. CJK fonts loaded only for the language list in Settings).
#define TEXT_IDLE_SECONDS 20.0

static void arabic_cache_clear(void);

static bool face_info(stbtt_fontinfo *info, const unsigned char *data, int index) {
    if (!data) return false;
    int off = stbtt_GetFontOffsetForIndex(data, index < 0 ? 0 : index);
    return off >= 0 && stbtt_InitFont(info, data, off) != 0;
}

// Registers a font with textlayout (shaping) and here (rasterizing).
static int add_face(const unsigned char *reg, int regLen, int regIndex, const unsigned char *med, int medLen, bool lastResort) {
    stbtt_fontinfo r, m;
    if (!face_info(&r, reg, regIndex)) return 0;
    bool haveMed = med && face_info(&m, med, 0);
    int f = tl_add_face(reg, regLen, regIndex, haveMed ? med : NULL, haveMed ? medLen : 0, 0, lastResort);
    if (f <= 0) return 0;
    memset(&g_face[f], 0, sizeof(g_face[f]));
    g_face[f].info[0] = r;
    g_face[f].info[1] = haveMed ? m : r;
    g_face[f].ready = true;
    return f;
}

static bool skip_loaded(void *user, const char *path, int index) {
    (void)user;
    for (int f = 1; f <= tl_face_count(); f++)
        if (g_face[f].file.data && g_face[f].file.index == index && !strcmp(g_face[f].file.path, path)) return true;
    return false;
}

// textlayout asks for a font for a character none of the loaded faces has.
static int system_font_for(void *user, uint32_t cp) {
    (void)user;
    if (cp < 0x40000) {
        uint32_t block = cp >> 7;
        if (g_noFont[block >> 3] & (1u << (block & 7))) return 0;
    }
    if (tl_face_count() >= TL_MAX_FACES) return 0;
    FontFile ff;
    memset(&ff, 0, sizeof(ff));
    int f = 0;
    if (fontfind_for_char(cp, g_textLang, skip_loaded, NULL, &ff)) {
        f = add_face(ff.data, ff.len, ff.index, NULL, 0, false);
        if (f) {
            g_face[f].file = ff;
            TraceLog(LOG_INFO, "FONT: using %s (%d) for U+%04X", ff.path, ff.index, (unsigned)cp);
        } else fontfind_release(&ff);
    }
    if (!f && cp < 0x40000) {
        uint32_t block = cp >> 7;
        g_noFont[block >> 3] |= (uint8_t)(1u << (block & 7));
    }
    return f;
}

static void drop_system_faces(void) {
    for (int f = g_bundledFaces + 1; f <= tl_face_count(); f++) {
        fontfind_release(&g_face[f].file);
        memset(&g_face[f], 0, sizeof(g_face[f]));
    }
    tl_truncate_faces(g_bundledFaces);
    memset(g_noFont, 0, sizeof(g_noFont));
    rlDrawRenderBatchActive();
    arabic_cache_clear();
}

void renderer_set_text_language(const char *lang) {
    const char *l = lang && lang[0] ? lang : "en";
    if (!strcmp(l, g_textLang)) return;
    snprintf(g_textLang, sizeof(g_textLang), "%s", l);
    tl_set_language(g_textLang);
    if (g_bundledFaces) drop_system_faces();   // Han characters may want another regional font
}

static bool roboto_has(void *user, uint32_t cp) {
    return stbtt_FindGlyphIndex((const stbtt_fontinfo *)user, (int)cp) != 0;
}

static void faces_init(void) {
    static bool done;
    if (done) return;
    done = true;
    static stbtt_fontinfo roboto;
    if (face_info(&roboto, font_roboto_regular, 0)) tl_set_latin_coverage(roboto_has, &roboto);
    add_face(font_arabic_regular, (int)font_arabic_regular_len, 0, font_arabic_medium, (int)font_arabic_medium_len, false);
    add_face(font_hebrew_regular, (int)font_hebrew_regular_len, 0, font_hebrew_medium, (int)font_hebrew_medium_len, false);
    add_face(font_devanagari_regular, (int)font_devanagari_regular_len, 0, NULL, 0, false);
    add_face(font_bengali_regular, (int)font_bengali_regular_len, 0, NULL, 0, false);
    add_face(font_tamil_regular, (int)font_tamil_regular_len, 0, font_tamil_medium, (int)font_tamil_medium_len, false);
    add_face(font_thai_regular, (int)font_thai_regular_len, 0, font_thai_medium, (int)font_thai_medium_len, false);
#ifdef ADBUDDY_BUNDLE_CJK
    // Only the CJK characters of the translations: a system font, when there is one,
    // draws all CJK text (including file names) in one consistent style.
    add_face(font_cjk_subset, (int)font_cjk_subset_len, 0, NULL, 0, true);
#endif
    g_bundledFaces = tl_face_count();
    tl_set_language(g_textLang);
    tl_set_fallback(system_font_for, NULL);
}

static void arabic_cache_clear(void) {
    if (g_arSlots) memset(g_arSlots, 0, sizeof(ArSlot) * AR_CACHE_SLOTS);
    g_arUsed = 0;
    g_arShelfX = g_arShelfY = g_arShelfH = 0;
}

static void arabic_atlas_release(void) {
    if (g_arAtlas.id) UnloadTexture(g_arAtlas);
    memset(&g_arAtlas, 0, sizeof(g_arAtlas));
    arabic_cache_clear();
    free(g_arSlots);
    free(g_arBmp);
    free(g_arPx);
    g_arSlots = NULL;
    g_arBmp = g_arPx = NULL;
    g_arBmpCap = 0;
}

// Once a second: unloads system fonts that drew nothing for TEXT_IDLE_SECONDS (the
// bundled ones are part of the executable and stay), and the glyph atlas when no
// non-Latin text was drawn for that long. Both come back on demand.
static void release_idle_text_memory(double now) {
    static double lastCheck;
    if (now - lastCheck < 1.0) return;
    lastCheck = now;
    bool removed = false;
    for (int f = tl_face_count(); f > g_bundledFaces; f--) {
        if (now - tl_face_last_used(f) < TEXT_IDLE_SECONDS) continue;
        int count = tl_face_count();
        TraceLog(LOG_INFO, "FONT: unloading %s (unused)", g_face[f].file.path);
        fontfind_release(&g_face[f].file);
        memmove(&g_face[f], &g_face[f + 1], sizeof(g_face[0]) * (size_t)(count - f));
        memset(&g_face[count], 0, sizeof(g_face[0]));
        tl_remove_face(f);   // later faces move down one index
        removed = true;
    }
    if (removed) {
        rlDrawRenderBatchActive();
        arabic_cache_clear();   // keyed by face index
    }
    if ((g_arAtlas.id || g_arSlots) && now - g_arLastUse >= TEXT_IDLE_SECONDS) {
        rlDrawRenderBatchActive();
        arabic_atlas_release();
    }
}

static bool arabic_atlas_ensure(void) {
    if (g_arAtlas.id) return true;
    if (!g_arSlots) g_arSlots = (ArSlot *)calloc(AR_CACHE_SLOTS, sizeof(ArSlot));
    if (!g_arSlots) return false;
    int side = g_iconScale > 1.4f ? 1024 : 512;
    unsigned char *blank = (unsigned char *)calloc((size_t)side * (size_t)side, 2);
    if (!blank) return false;
    Image im = { blank, side, side, 1, PIXELFORMAT_UNCOMPRESSED_GRAY_ALPHA };
    g_arAtlas = LoadTextureFromImage(im);
    free(blank);
    if (!g_arAtlas.id) return false;
    SetTextureFilter(g_arAtlas, TEXTURE_FILTER_POINT);
    g_arSide = side;
    arabic_cache_clear();
    return true;
}

static bool arabic_atlas_alloc(int w, int h, int *ox, int *oy) {
    w += 1; h += 1;   // 1 px gap
    if (g_arShelfX + w > g_arSide) { g_arShelfX = 0; g_arShelfY += g_arShelfH; g_arShelfH = 0; }
    if (g_arShelfY + h > g_arSide || w > g_arSide) return false;
    *ox = g_arShelfX;
    *oy = g_arShelfY;
    g_arShelfX += w;
    if (h > g_arShelfH) g_arShelfH = h;
    return true;
}

// The cached bitmap of a glyph at em size emPx and sub-pixel offset sub (0..3).
static const ArSlot *arabic_glyph(int face, bool medium, int glyph, float emPx, int sub) {
    if (face < 1 || face > TL_MAX_FACES || !g_face[face].ready || !arabic_atlas_ensure()) return NULL;
    g_arLastUse = g_frameTime;
    uint64_t key = (uint64_t)(glyph & 0x1FFFF) | ((uint64_t)medium << 17) | ((uint64_t)sub << 18) |
                   ((uint64_t)face << 20) | ((uint64_t)lroundf(emPx * 8.0f) << 26) | (1ull << 63);
    uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) & (AR_CACHE_SLOTS - 1);
    for (int probe = 0; probe < AR_CACHE_SLOTS; probe++) {
        ArSlot *s = &g_arSlots[(h + (uint32_t)probe) & (AR_CACHE_SLOTS - 1)];
        if (s->key == key) return s;
        if (s->key == 0) break;
    }
    const stbtt_fontinfo *info = &g_face[face].info[medium ? 1 : 0];
    float sc = stbtt_ScaleForMappingEmToPixels(info, emPx);
    float shift = (float)sub / (float)AR_SUBPIXELS;
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBoxSubpixel(info, glyph, sc, sc, shift, 0, &x0, &y0, &x1, &y1);
    int w = x1 - x0, ht = y1 - y0;
    if (w < 0) w = 0;
    if (ht < 0) ht = 0;
    bool has = w > 0 && ht > 0;
    int ox = 0, oy = 0;
    bool full = g_arUsed > AR_CACHE_SLOTS * 3 / 4 || (has && !arabic_atlas_alloc(w, ht, &ox, &oy));
    if (full) {
        rlDrawRenderBatchActive();   // glyphs queued this frame must sample the old contents
        arabic_cache_clear();
        if (has && !arabic_atlas_alloc(w, ht, &ox, &oy)) return NULL;
    }
    Rectangle src = { 0, 0, 0, 0 };
    if (has) {
        size_t need = (size_t)w * (size_t)ht;
        if ((size_t)g_arBmpCap < need) {
            unsigned char *b = (unsigned char *)realloc(g_arBmp, need);
            unsigned char *p = (unsigned char *)realloc(g_arPx, need * 2);
            if (b) g_arBmp = b;
            if (p) g_arPx = p;
            if (!b || !p) return NULL;
            g_arBmpCap = (int)need;
        }
        stbtt_MakeGlyphBitmapSubpixel(info, g_arBmp, w, ht, w, sc, sc, shift, 0, glyph);
        static unsigned char lut[256];   // same coverage curve as the Latin atlas (FONT_COVERAGE_GAMMA)
        if (!lut[255]) for (int v = 0; v < 256; v++) lut[v] = (unsigned char)lroundf(powf((float)v / 255.0f, 1.0f / FONT_COVERAGE_GAMMA) * 255.0f);
        for (size_t i = 0; i < need; i++) { g_arPx[i * 2] = 255; g_arPx[i * 2 + 1] = lut[g_arBmp[i]]; }
        src = (Rectangle){ (float)ox, (float)oy, (float)w, (float)ht };
        UpdateTextureRec(g_arAtlas, src, g_arPx);
    }
    for (int probe = 0; probe < AR_CACHE_SLOTS; probe++) {
        ArSlot *s = &g_arSlots[(h + (uint32_t)probe) & (AR_CACHE_SLOTS - 1)];
        if (s->key != 0) continue;
        s->key = key;
        s->src = src;
        s->x0 = (int16_t)x0;
        s->y0 = (int16_t)y0;
        g_arUsed++;
        return s;
    }
    return NULL;
}

void renderer_load_fonts(float scale) {
    renderer_unload_fonts();
    icon_atlas_release();   // sized for the scale; refilled on demand
    g_iconScale = scale;
    int cpCount = 0;
    int *cps = build_codepoints(&cpCount);
    for (int i = 0; i < FONT_COUNT; i++) {
        bool medium = (i == FONT_MEDIUM || i == FONT_TITLE || i == FONT_HUGE);
        const unsigned char *data = medium ? font_roboto_medium : font_roboto_regular;
        int len = medium ? (int)font_roboto_medium_len : (int)font_roboto_regular_len;
        TtfMetrics tm;
        bool haveMetrics = ttf_open(&tm, data, (size_t)len);
        float lineToEm = haveMetrics ? (float)(tm.ascent - tm.descent) / (float)tm.unitsPerEm : 1.32f;
        int size = (int)lroundf(kFontEmPx[i] * lineToEm * scale);
        if (size < 9) size = 9;
        g_fontSizes[i] = size;
        g_fonts[i] = load_font_sharp(data, len, size, cps, cpCount);
        if (g_fonts[i].texture.id == 0) g_fonts[i] = GetFontDefault();
        // Text is always drawn at its rasterized size on whole pixels (see draw_text_line),
        // so point sampling maps atlas texels 1:1 to screen pixels with no filtering blur.
        SetTextureFilter(g_fonts[i].texture, TEXTURE_FILTER_POINT);
        if (g_fonts[i].texture.id != GetFontDefault().texture.id && haveMetrics) {
            // same scale stb_truetype (and so raylib) rasterizes with: pixel height / (ascent - descent)
            float px = (float)g_fonts[i].baseSize / (float)(tm.ascent - tm.descent);
            g_fontAscentPx[i] = (float)tm.ascent * px;
            g_fontEmPx[i] = (float)tm.unitsPerEm * px;
            g_advances[i] = (float *)malloc(sizeof(float) * (size_t)g_fonts[i].glyphCount);
            for (int g = 0; g < g_fonts[i].glyphCount; g++) {
                int glyph = ttf_glyph(&tm, g_fonts[i].glyphs[g].value);
                g_advances[i][g] = glyph || g_fonts[i].glyphs[g].value == 0 ? (float)ttf_advance_units(&tm, glyph) * px
                                                                              : (float)g_fonts[i].glyphs[g].advanceX;
            }
        }
    }
    free(cps);
    faces_init();
    g_fontsLoaded = true;
}

void renderer_unload_fonts(void) {
    if (!g_fontsLoaded) return;
    arabic_atlas_release();
    for (int i = 0; i < FONT_COUNT; i++) {
        if (g_fonts[i].texture.id != GetFontDefault().texture.id) UnloadFont(g_fonts[i]);
        free(g_advances[i]);
        g_advances[i] = NULL;
    }
    g_fontsLoaded = false;
}

int renderer_font_size(FontId id) { return g_fontSizes[id]; }

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
typedef struct LatinAdv { int fontIdx; const Font *font; float scale; } LatinAdv;

static float latin_advance(void *user, uint32_t cp) {
    const LatinAdv *a = (const LatinAdv *)user;
    return glyph_advance(a->fontIdx, a->font, GetGlyphIndex(*a->font, (int)cp)) * a->scale;
}

static bool font_is_medium(int fontIdx) { return fontIdx == FONT_MEDIUM || fontIdx == FONT_TITLE || fontIdx == FONT_HUGE; }

// Bidi + shaping layout of one line drawn with UI font fontIdx at pixel size `size`.
static int layout_line(int fontIdx, const char *text, int len, float size, float spacing, const TlGlyph **glyphs, float *width) {
    renderer_set_text_language(i18n_code());
    const Font *font = &g_fonts[fontIdx];
    LatinAdv adv = { fontIdx, font, size / (float)font->baseSize };
    float em = g_fontEmPx[fontIdx] > 0 ? g_fontEmPx[fontIdx] * adv.scale : size * 0.85f;
    return tl_layout(text, len, font_is_medium(fontIdx), em, spacing, latin_advance, &adv, glyphs, width);
}

float renderer_caret_x(FontId fontId, float size, const char *text, int len, int pos) {
    int fontIdx = fontId < FONT_COUNT ? (int)fontId : 0;
    const TlGlyph *g;
    float w;
    int n = layout_line(fontIdx, text, len, size, 0, &g, &w);
    return tl_caret_x(g, n, len, pos, w);
}

float renderer_text_width(FontId fontId, float size, const char *text, int len) {
    Clay_TextElementConfig cfg = { 0 };
    cfg.fontId = (uint16_t)fontId;
    cfg.fontSize = (uint16_t)lroundf(size);
    Clay_StringSlice slice = { len, text, text };
    return renderer_measure_text(slice, &cfg, NULL).width;
}

bool renderer_text_is_complex(const char *text, int len) { return tl_needs_layout(text, len); }

Clay_Dimensions renderer_measure_text(Clay_StringSlice text, Clay_TextElementConfig *config, void *userData) {
    (void)userData;
    int fontIdx = config->fontId < FONT_COUNT ? config->fontId : 0;
    Font font = g_fonts[fontIdx];
    float scale = (float)config->fontSize / (float)font.baseSize;
    if (tl_needs_layout(text.chars, text.length)) {
        float maxWidth = 0;
        int lines = 0;
        for (int start = 0; start <= text.length; lines++) {
            int end = start;
            while (end < text.length && text.chars[end] != '\n') end++;
            const TlGlyph *g;
            float w = 0;
            layout_line(fontIdx, text.chars + start, end - start, (float)config->fontSize, (float)config->letterSpacing, &g, &w);
            if (w > maxWidth) maxWidth = w;
            start = end + 1;
        }
        Clay_Dimensions d = { maxWidth, (float)(config->lineHeight ? config->lineHeight : config->fontSize) * (float)lines };
        return d;
    }
    float maxWidth = 0, lineWidth = 0;
    int lineChars = 0, maxLineChars = 0;
    int lines = 1;
    for (int i = 0; i < text.length;) {
        int bytes = 1;
        int cp;
        // GetCodepointNext needs a NUL-terminated string for safety near the end;
        // decode manually within the slice bounds.
        unsigned char c = (unsigned char)text.chars[i];
        if (c < 0x80) { cp = c; bytes = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < text.length) { cp = ((c & 0x1F) << 6) | (text.chars[i + 1] & 0x3F); bytes = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < text.length) { cp = ((c & 0x0F) << 12) | ((text.chars[i + 1] & 0x3F) << 6) | (text.chars[i + 2] & 0x3F); bytes = 3; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < text.length) { cp = ((c & 0x07) << 18) | ((text.chars[i + 1] & 0x3F) << 12) | ((text.chars[i + 2] & 0x3F) << 6) | (text.chars[i + 3] & 0x3F); bytes = 4; }
        else { cp = '?'; bytes = 1; }
        i += bytes;
        if (cp == '\n') {
            if (lineWidth > maxWidth) maxWidth = lineWidth;
            if (lineChars > maxLineChars) maxLineChars = lineChars;
            lineWidth = 0; lineChars = 0; lines++;
            continue;
        }
        int gi = GetGlyphIndex(font, cp);
        lineWidth += glyph_advance(fontIdx, &font, gi) * scale;
        lineChars++;
    }
    if (lineWidth > maxWidth) maxWidth = lineWidth;
    if (lineChars > maxLineChars) maxLineChars = lineChars;
    Clay_Dimensions d;
    d.width = maxWidth + (float)(maxLineChars > 0 ? maxLineChars - 1 : 0) * config->letterSpacing;
    d.height = (float)(config->lineHeight ? config->lineHeight : config->fontSize) * (float)lines;
    return d;
}

// Like DrawTextEx, but advances by the exact fractional widths used for
// measuring. Each glyph is snapped to a whole pixel so it stays crisp.
static void draw_text_complex(int fontIdx, const Font *font, const char *text, float x, float y, float size, float spacing, Color tint) {
    const TlGlyph *g;
    float w;
    int n = layout_line(fontIdx, text, (int)strlen(text), size, spacing, &g, &w);
    float scale = size / (float)font->baseSize;
    float baseline = y + roundf(g_fontAscentPx[fontIdx] * scale);
    float em = g_fontEmPx[fontIdx] * scale;
    bool medium = font_is_medium(fontIdx);
    for (int i = 0; i < n; i++) {
        if (g[i].face == TL_FACE_LATIN) {
            if (g[i].id != ' ' && g[i].id != '\t' && g[i].id != 0x200C && g[i].id != 0x200D && g[i].id != 0x200E && g[i].id != 0x200F)
                DrawTextCodepoint(*font, (int)g[i].id, (Vector2){ roundf(x + g[i].x), y }, size, tint);
            continue;
        }
        float gx = x + g[i].x;
        float ix = floorf(gx);
        int sub = (int)lroundf((gx - ix) * AR_SUBPIXELS);
        if (sub >= AR_SUBPIXELS) { sub = 0; ix += 1; }
        const ArSlot *slot = arabic_glyph(g[i].face, medium, (int)g[i].id, em, sub);
        if (!slot || slot->src.width <= 0) continue;
        Rectangle dst = { ix + slot->x0, baseline + roundf(g[i].y) + slot->y0, slot->src.width, slot->src.height };
        DrawTexturePro(g_arAtlas, slot->src, dst, (Vector2){ 0, 0 }, 0, tint);
    }
}

static void draw_text_line(int fontIdx, const Font *font, const char *text, float x, float y, float size, float spacing, Color tint) {
    if (tl_needs_layout(text, (int)strlen(text))) { draw_text_complex(fontIdx, font, text, x, y, size, spacing, tint); return; }
    float scale = size / (float)font->baseSize;
    float pen = x;
    for (const char *p = text; *p;) {
        int n = 0;
        int cp = GetCodepointNext(p, &n);
        p += n > 0 ? n : 1;
        int gi = GetGlyphIndex(*font, cp);
        if (cp != ' ' && cp != '\t') DrawTextCodepoint(*font, cp, (Vector2){ roundf(pen), y }, size, tint);
        pen += glyph_advance(fontIdx, font, gi) * scale + spacing;
    }
}

static char *g_textBuf;
static int   g_textBufCap;

static Color to_color(Clay_Color c) {
    Color r = { (unsigned char)lroundf(c.r), (unsigned char)lroundf(c.g), (unsigned char)lroundf(c.b), (unsigned char)lroundf(c.a) };
    return r;
}

// ---------------------------------------------------------------------------
// Icons
// ---------------------------------------------------------------------------
typedef struct IconBox { float x, y, s, t; } IconBox;

// Icons are painted into g_cv (see iconraster.h) in pixel units with the box at 0,0.
// Straight strokes and rectangle edges are snapped to the pixel grid ("hinting") so
// they come out as solid pixel rows/columns instead of two half-covered ones.
static IconCanvas g_cv;

static IcColor icc(Color c) { IcColor r = { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f }; return r; }
// Centre of a stroke of width t whose edges land on pixel boundaries.
static float snap_stroke(float v, float t) { return roundf(v - t * 0.5f) + t * 0.5f; }

static Vector2 P(IconBox b, float fx, float fy) { Vector2 v = { b.x + fx * b.s, b.y + fy * b.s }; return v; }
static void L(IconBox b, float x1, float y1, float x2, float y2, Color c) {
    Vector2 p = P(b, x1, y1), q = P(b, x2, y2);
    if (fabsf(p.y - q.y) < 0.01f) p.y = q.y = snap_stroke(p.y, b.t);
    else if (fabsf(p.x - q.x) < 0.01f) p.x = q.x = snap_stroke(p.x, b.t);
    ic_capsule(&g_cv, p.x, p.y, q.x, q.y, b.t, icc(c));
}
static void Dot(IconBox b, float x, float y, float r, Color c) { Vector2 p = P(b, x, y); ic_circle(&g_cv, p.x, p.y, r * b.s, icc(c)); }
static void Tri(IconBox b, float x1, float y1, float x2, float y2, float x3, float y3, Color c) {
    Vector2 p1 = P(b, x1, y1), p2 = P(b, x2, y2), p3 = P(b, x3, y3);
    ic_triangle(&g_cv, p1.x, p1.y, p2.x, p2.y, p3.x, p3.y, icc(c));
}
static void RRect(IconBox b, float x1, float y1, float x2, float y2, float r, Color c) {
    ic_rrect(&g_cv, roundf(b.x + x1 * b.s), roundf(b.y + y1 * b.s), roundf(b.x + x2 * b.s), roundf(b.y + y2 * b.s), r * b.s, icc(c));
}
static void RRectLines(IconBox b, float x1, float y1, float x2, float y2, float r, Color c) {
    // the outline lies inside the rectangle (raylib 6 semantics the icons were designed with)
    ic_rrect_stroke(&g_cv, roundf(b.x + x1 * b.s), roundf(b.y + y1 * b.s), roundf(b.x + x2 * b.s), roundf(b.y + y2 * b.s), r * b.s, b.t, icc(c));
}
// raylib-shaped wrappers for the few shapes drawn directly in paint_icon
static void cv_ring(Vector2 c, float inner, float outer, float a0, float a1, int segments, Color col) {
    (void)segments;
    ic_ring(&g_cv, c.x, c.y, inner, outer, a0, a1, icc(col));
}
static void cv_sector(Vector2 c, float r, float a0, float a1, int segments, Color col) {
    (void)segments;
    ic_ring(&g_cv, c.x, c.y, 0, r, a0, a1, icc(col));
}
static void cv_triangle(Vector2 a, Vector2 b, Vector2 c, Color col) { ic_triangle(&g_cv, a.x, a.y, b.x, b.y, c.x, c.y, icc(col)); }
static void cv_bezier(Vector2 a, Vector2 ctl, Vector2 b, float thick, Color col) {
    ic_bezier2(&g_cv, a.x, a.y, ctl.x, ctl.y, b.x, b.y, thick, icc(col));
}
static Color shade(Color c, float f) {
    Color r = { (unsigned char)fminf(255.f, c.r * f), (unsigned char)fminf(255.f, c.g * f), (unsigned char)fminf(255.f, c.b * f), c.a };
    return r;
}

static void draw_page(IconBox b, Color c) {
    // page with a dog-eared top-right corner
    Color body = c;
    RRect(b, 0.20f, 0.06f, 0.64f, 0.94f, 0.06f, body);
    RRect(b, 0.50f, 0.28f, 0.80f, 0.94f, 0.06f, body);
    Tri(b, 0.62f, 0.06f, 0.62f, 0.30f, 0.80f, 0.30f, body);
    Tri(b, 0.62f, 0.06f, 0.62f, 0.30f, 0.80f, 0.30f, shade(c, 0.70f));
}

static void paint_icon(IconId icon, IconBox b, Color c) {
    float s = b.s;
    Color glyph = { 255, 255, 255, 225 };
    switch (icon) {
    case ICON_NONE: case ICON_COUNT: break;
    case ICON_FOLDER: {
        RRect(b, 0.06f, 0.16f, 0.46f, 0.36f, 0.05f, shade(c, 0.78f));
        RRect(b, 0.06f, 0.24f, 0.94f, 0.84f, 0.07f, shade(c, 0.78f));
        RRect(b, 0.06f, 0.33f, 0.94f, 0.84f, 0.07f, c);
    } break;
    case ICON_FOLDER_PLUS: {
        RRectLines(b, 0.06f, 0.24f, 0.94f, 0.84f, 0.07f, c);
        L(b, 0.06f, 0.24f, 0.40f, 0.24f, c);
        L(b, 0.50f, 0.42f, 0.50f, 0.70f, c);
        L(b, 0.36f, 0.56f, 0.64f, 0.56f, c);
    } break;
    case ICON_FILE: draw_page(b, c); break;
    case ICON_FILE_TEXT:
    case ICON_FILE_DOC:
        draw_page(b, c);
        b.t = fmaxf(1.0f, s * 0.06f);
        L(b, 0.32f, 0.50f, 0.68f, 0.50f, glyph);
        L(b, 0.32f, 0.64f, 0.68f, 0.64f, glyph);
        L(b, 0.32f, 0.78f, 0.56f, 0.78f, glyph);
        break;
    case ICON_FILE_IMAGE:
        draw_page(b, c);
        Tri(b, 0.28f, 0.84f, 0.44f, 0.58f, 0.58f, 0.84f, glyph);
        Tri(b, 0.46f, 0.84f, 0.60f, 0.66f, 0.72f, 0.84f, glyph);
        Dot(b, 0.62f, 0.48f, 0.06f, glyph);
        break;
    case ICON_FILE_VIDEO:
        draw_page(b, c);
        Tri(b, 0.40f, 0.48f, 0.40f, 0.82f, 0.66f, 0.65f, glyph);
        break;
    case ICON_FILE_AUDIO:
        draw_page(b, c);
        Dot(b, 0.42f, 0.78f, 0.08f, glyph);
        b.t = fmaxf(1.2f, s * 0.06f);
        L(b, 0.49f, 0.78f, 0.49f, 0.46f, glyph);
        L(b, 0.49f, 0.46f, 0.64f, 0.52f, glyph);
        break;
    case ICON_FILE_ARCHIVE:
        draw_page(b, c);
        for (int i = 0; i < 4; i++) RRect(b, 0.44f + (i % 2) * 0.08f, 0.40f + i * 0.09f, 0.52f + (i % 2) * 0.08f, 0.46f + i * 0.09f, 0, glyph);
        break;
    case ICON_FILE_APK:
        draw_page(b, c);
        cv_sector(P(b, 0.50f, 0.78f), 0.18f * s, 180, 360, 16, glyph);
        Dot(b, 0.44f, 0.71f, 0.025f, shade(c, 0.8f));
        Dot(b, 0.56f, 0.71f, 0.025f, shade(c, 0.8f));
        b.t = fmaxf(1.0f, s * 0.04f);
        L(b, 0.40f, 0.56f, 0.44f, 0.62f, glyph);
        L(b, 0.60f, 0.56f, 0.56f, 0.62f, glyph);
        break;
    case ICON_ANDROID: {
        cv_sector(P(b, 0.50f, 0.66f), 0.36f * s, 180, 360, 24, c);
        Color eye = { 0, 0, 0, 110 };
        Dot(b, 0.37f, 0.52f, 0.045f, eye);
        Dot(b, 0.63f, 0.52f, 0.045f, eye);
        L(b, 0.30f, 0.24f, 0.37f, 0.36f, c);
        L(b, 0.70f, 0.24f, 0.63f, 0.36f, c);
        RRect(b, 0.14f, 0.70f, 0.86f, 0.74f, 0, c);
    } break;
    case ICON_UP:
        L(b, 0.50f, 0.82f, 0.50f, 0.20f, c);
        L(b, 0.50f, 0.18f, 0.26f, 0.42f, c);
        L(b, 0.50f, 0.18f, 0.74f, 0.42f, c);
        break;
    case ICON_ARROW_RIGHT:
        L(b, 0.18f, 0.50f, 0.80f, 0.50f, c);
        L(b, 0.82f, 0.50f, 0.58f, 0.26f, c);
        L(b, 0.82f, 0.50f, 0.58f, 0.74f, c);
        break;
    case ICON_ARROW_LEFT:
        L(b, 0.82f, 0.50f, 0.20f, 0.50f, c);
        L(b, 0.18f, 0.50f, 0.42f, 0.26f, c);
        L(b, 0.18f, 0.50f, 0.42f, 0.74f, c);
        break;
    case ICON_REFRESH: {
        Vector2 ctr = P(b, 0.5f, 0.5f);
        cv_ring(ctr, 0.30f * s - b.t * 0.5f, 0.30f * s + b.t * 0.5f, -60, 230, 32, c);
        // arrow head at angle -60deg
        float a = -60.0f * DEG2RAD;
        Vector2 tip = { ctr.x + cosf(a) * 0.30f * s, ctr.y + sinf(a) * 0.30f * s };
        float hs = 0.16f * s;
        Vector2 p1 = { tip.x - hs, tip.y - hs * 0.2f };
        Vector2 p2 = { tip.x + hs * 0.35f, tip.y - hs * 1.0f };
        Vector2 p3 = { tip.x + hs * 0.25f, tip.y + hs * 0.6f };
        float cross = (p2.x - p1.x) * (p3.y - p1.y) - (p2.y - p1.y) * (p3.x - p1.x);
        if (cross > 0) cv_triangle(p1, p3, p2, c); else cv_triangle(p1, p2, p3, c);
    } break;
    case ICON_HOME:
        L(b, 0.12f, 0.50f, 0.50f, 0.16f, c);
        L(b, 0.50f, 0.16f, 0.88f, 0.50f, c);
        L(b, 0.24f, 0.42f, 0.24f, 0.86f, c);
        L(b, 0.76f, 0.42f, 0.76f, 0.86f, c);
        L(b, 0.24f, 0.86f, 0.76f, 0.86f, c);
        L(b, 0.42f, 0.86f, 0.42f, 0.62f, c);
        L(b, 0.42f, 0.62f, 0.58f, 0.62f, c);
        L(b, 0.58f, 0.62f, 0.58f, 0.86f, c);
        break;
    case ICON_PLUS:
        L(b, 0.50f, 0.18f, 0.50f, 0.82f, c);
        L(b, 0.18f, 0.50f, 0.82f, 0.50f, c);
        break;
    case ICON_TRASH:
        L(b, 0.16f, 0.26f, 0.84f, 0.26f, c);
        L(b, 0.38f, 0.14f, 0.62f, 0.14f, c);
        L(b, 0.38f, 0.14f, 0.38f, 0.26f, c);
        L(b, 0.62f, 0.14f, 0.62f, 0.26f, c);
        L(b, 0.26f, 0.30f, 0.31f, 0.88f, c);
        L(b, 0.74f, 0.30f, 0.69f, 0.88f, c);
        L(b, 0.31f, 0.88f, 0.69f, 0.88f, c);
        L(b, 0.44f, 0.40f, 0.44f, 0.76f, c);
        L(b, 0.56f, 0.40f, 0.56f, 0.76f, c);
        break;
    case ICON_PHONE:
        RRectLines(b, 0.28f, 0.06f, 0.72f, 0.94f, 0.08f, c);
        L(b, 0.43f, 0.82f, 0.57f, 0.82f, c);
        break;
    case ICON_COMPUTER:
        RRectLines(b, 0.08f, 0.16f, 0.92f, 0.68f, 0.05f, c);
        L(b, 0.50f, 0.68f, 0.50f, 0.84f, c);
        L(b, 0.30f, 0.86f, 0.70f, 0.86f, c);
        break;
    case ICON_UPLOAD:
        L(b, 0.50f, 0.66f, 0.50f, 0.14f, c);
        L(b, 0.50f, 0.12f, 0.28f, 0.34f, c);
        L(b, 0.50f, 0.12f, 0.72f, 0.34f, c);
        L(b, 0.16f, 0.62f, 0.16f, 0.86f, c);
        L(b, 0.84f, 0.62f, 0.84f, 0.86f, c);
        L(b, 0.16f, 0.86f, 0.84f, 0.86f, c);
        break;
    case ICON_DOWNLOAD:
        L(b, 0.50f, 0.12f, 0.50f, 0.64f, c);
        L(b, 0.50f, 0.66f, 0.28f, 0.44f, c);
        L(b, 0.50f, 0.66f, 0.72f, 0.44f, c);
        L(b, 0.16f, 0.62f, 0.16f, 0.86f, c);
        L(b, 0.84f, 0.62f, 0.84f, 0.86f, c);
        L(b, 0.16f, 0.86f, 0.84f, 0.86f, c);
        break;
    case ICON_CHEVRON_DOWN:
        L(b, 0.24f, 0.38f, 0.50f, 0.64f, c);
        L(b, 0.50f, 0.64f, 0.76f, 0.38f, c);
        break;
    case ICON_CHEVRON_RIGHT:
        L(b, 0.38f, 0.24f, 0.64f, 0.50f, c);
        L(b, 0.64f, 0.50f, 0.38f, 0.76f, c);
        break;
    case ICON_CHECK:
        L(b, 0.18f, 0.52f, 0.42f, 0.76f, c);
        L(b, 0.42f, 0.76f, 0.84f, 0.28f, c);
        break;
    case ICON_CLOSE:
        L(b, 0.24f, 0.24f, 0.76f, 0.76f, c);
        L(b, 0.76f, 0.24f, 0.24f, 0.76f, c);
        break;
    case ICON_PENCIL:
        L(b, 0.22f, 0.78f, 0.70f, 0.30f, c);
        L(b, 0.62f, 0.22f, 0.78f, 0.38f, c);
        L(b, 0.16f, 0.84f, 0.22f, 0.66f, c);
        L(b, 0.16f, 0.84f, 0.34f, 0.78f, c);
        break;
    case ICON_EYE: {
        Vector2 l = P(b, 0.08f, 0.50f), rr = P(b, 0.92f, 0.50f);
        cv_bezier(l, P(b, 0.50f, 0.08f), rr, b.t, c);
        cv_bezier(l, P(b, 0.50f, 0.92f), rr, b.t, c);
        Dot(b, 0.50f, 0.50f, 0.12f, c);
    } break;
    case ICON_PACKAGE:
        RRectLines(b, 0.14f, 0.32f, 0.86f, 0.88f, 0.04f, c);
        RRectLines(b, 0.08f, 0.16f, 0.92f, 0.34f, 0.04f, c);
        L(b, 0.40f, 0.48f, 0.60f, 0.48f, c);
        break;
    case ICON_WARNING:
        L(b, 0.50f, 0.12f, 0.08f, 0.86f, c);
        L(b, 0.50f, 0.12f, 0.92f, 0.86f, c);
        L(b, 0.08f, 0.86f, 0.92f, 0.86f, c);
        L(b, 0.50f, 0.38f, 0.50f, 0.62f, c);
        Dot(b, 0.50f, 0.74f, 0.045f, c);
        break;
    case ICON_INFO: {
        Vector2 ctr = P(b, 0.5f, 0.5f);
        cv_ring(ctr, 0.40f * s - b.t * 0.5f, 0.40f * s + b.t * 0.5f, 0, 360, 36, c);
        L(b, 0.50f, 0.44f, 0.50f, 0.72f, c);
        Dot(b, 0.50f, 0.32f, 0.045f, c);
    } break;
    case ICON_LINK:
        L(b, 0.20f, 0.80f, 0.70f, 0.30f, c);
        L(b, 0.40f, 0.30f, 0.72f, 0.28f, c);
        L(b, 0.70f, 0.30f, 0.72f, 0.60f, c);
        break;
    case ICON_FILES:
        RRectLines(b, 0.30f, 0.08f, 0.84f, 0.74f, 0.06f, c);
        RRectLines(b, 0.16f, 0.24f, 0.70f, 0.92f, 0.06f, c);
        break;
    case ICON_EXTERNAL:
        L(b, 0.16f, 0.28f, 0.16f, 0.84f, c);
        L(b, 0.16f, 0.84f, 0.72f, 0.84f, c);
        L(b, 0.72f, 0.84f, 0.72f, 0.60f, c);
        L(b, 0.16f, 0.28f, 0.40f, 0.28f, c);
        L(b, 0.46f, 0.54f, 0.84f, 0.16f, c);
        L(b, 0.56f, 0.16f, 0.84f, 0.16f, c);
        L(b, 0.84f, 0.16f, 0.84f, 0.44f, c);
        break;
    case ICON_SUN: {
        Vector2 ctr = P(b, 0.5f, 0.5f);
        cv_ring(ctr, 0.19f * s - b.t * 0.5f, 0.19f * s + b.t * 0.5f, 0, 360, 32, c);
        for (int i = 0; i < 8; i++) {
            float a = (float)i * 45.0f * DEG2RAD, ca = cosf(a), sa = sinf(a);
            L(b, 0.5f + ca * 0.31f, 0.5f + sa * 0.31f, 0.5f + ca * 0.43f, 0.5f + sa * 0.43f, c);
        }
    } break;
    case ICON_MOON: {
        // crescent: disc 1 with disc 2 cut out (exact, so no seams between pieces)
        Vector2 c1 = P(b, 0.47f, 0.53f), c2 = P(b, 0.68f, 0.34f);
        ic_crescent(&g_cv, c1.x, c1.y, 0.36f * s, c2.x, c2.y, 0.30f * s, icc(c));
    } break;
    case ICON_GEAR: {
        Vector2 ctr = P(b, 0.5f, 0.5f);
        IconBox tb = b;
        tb.t = 0.14f * s;
        for (int i = 0; i < 8; i++) {
            float a = ((float)i * 45.0f + 22.5f) * DEG2RAD, ca = cosf(a), sa = sinf(a);
            L(tb, 0.5f + ca * 0.26f, 0.5f + sa * 0.26f, 0.5f + ca * 0.42f, 0.5f + sa * 0.42f, c);
        }
        cv_ring(ctr, 0.13f * s, 0.32f * s, 0, 360, 36, c);
    } break;
    case ICON_PLAY:
        Tri(b, 0.30f, 0.16f, 0.30f, 0.84f, 0.84f, 0.50f, c);
        break;
    case ICON_PAUSE:
        RRect(b, 0.24f, 0.18f, 0.41f, 0.82f, 0.04f, c);
        RRect(b, 0.59f, 0.18f, 0.76f, 0.82f, 0.04f, c);
        break;
    case ICON_VOLUME:
    case ICON_MUTE: {
        RRect(b, 0.10f, 0.38f, 0.30f, 0.62f, 0.02f, c);
        Tri(b, 0.20f, 0.50f, 0.52f, 0.16f, 0.52f, 0.84f, c);
        if (icon == ICON_VOLUME) {
            Vector2 ctr = P(b, 0.50f, 0.50f);
            cv_ring(ctr, 0.18f * s - b.t * 0.5f, 0.18f * s + b.t * 0.5f, -50, 50, 16, c);
            cv_ring(ctr, 0.34f * s - b.t * 0.5f, 0.34f * s + b.t * 0.5f, -50, 50, 20, c);
        } else {
            L(b, 0.64f, 0.36f, 0.90f, 0.64f, c);
            L(b, 0.90f, 0.36f, 0.64f, 0.64f, c);
        }
    } break;
    case ICON_ZOOM_IN:
    case ICON_ZOOM_OUT:
    case ICON_SEARCH: {
        Vector2 ctr = P(b, 0.43f, 0.43f);
        cv_ring(ctr, 0.28f * s - b.t * 0.5f, 0.28f * s + b.t * 0.5f, 0, 360, 32, c);
        L(b, 0.64f, 0.64f, 0.88f, 0.88f, c);
        if (icon != ICON_SEARCH) L(b, 0.30f, 0.43f, 0.56f, 0.43f, c);
        if (icon == ICON_ZOOM_IN) L(b, 0.43f, 0.30f, 0.43f, 0.56f, c);
    } break;
    case ICON_FIT:
        L(b, 0.14f, 0.36f, 0.14f, 0.14f, c); L(b, 0.14f, 0.14f, 0.36f, 0.14f, c);
        L(b, 0.64f, 0.14f, 0.86f, 0.14f, c); L(b, 0.86f, 0.14f, 0.86f, 0.36f, c);
        L(b, 0.86f, 0.64f, 0.86f, 0.86f, c); L(b, 0.86f, 0.86f, 0.64f, 0.86f, c);
        L(b, 0.36f, 0.86f, 0.14f, 0.86f, c); L(b, 0.14f, 0.86f, 0.14f, 0.64f, c);
        break;
    case ICON_ROTATE: {
        Vector2 ctr = P(b, 0.5f, 0.54f);
        cv_ring(ctr, 0.30f * s - b.t * 0.5f, 0.30f * s + b.t * 0.5f, -80, 180, 32, c);
        Tri(b, 0.50f, 0.06f, 0.50f, 0.42f, 0.70f, 0.24f, c);
    } break;
    case ICON_CHEVRON_LEFT:
        L(b, 0.62f, 0.24f, 0.36f, 0.50f, c);
        L(b, 0.36f, 0.50f, 0.62f, 0.76f, c);
        break;
    case ICON_MUSIC:
        Dot(b, 0.30f, 0.76f, 0.12f, c);
        Dot(b, 0.72f, 0.66f, 0.12f, c);
        L(b, 0.41f, 0.76f, 0.41f, 0.20f, c);
        L(b, 0.83f, 0.66f, 0.83f, 0.10f, c);
        { IconBox tb = b; tb.t = 0.10f * s; L(tb, 0.41f, 0.24f, 0.83f, 0.14f, c); }
        break;
    case ICON_IMAGE:
        RRectLines(b, 0.08f, 0.16f, 0.92f, 0.84f, 0.06f, c);
        Tri(b, 0.18f, 0.74f, 0.40f, 0.42f, 0.60f, 0.74f, c);
        Tri(b, 0.48f, 0.74f, 0.66f, 0.52f, 0.82f, 0.74f, c);
        Dot(b, 0.68f, 0.34f, 0.07f, c);
        break;
    case ICON_MINUS:
        L(b, 0.18f, 0.50f, 0.82f, 0.50f, c);
        break;
    case ICON_DRIVE:
    case ICON_NETWORK_DRIVE:
        RRectLines(b, 0.08f, 0.30f, 0.92f, 0.70f, 0.08f, c);
        Dot(b, 0.76f, 0.50f, 0.055f, c);
        L(b, 0.22f, 0.50f, 0.52f, 0.50f, c);
        if (icon == ICON_NETWORK_DRIVE) {
            L(b, 0.50f, 0.70f, 0.50f, 0.86f, c);
            L(b, 0.20f, 0.88f, 0.80f, 0.88f, c);
        }
        break;
    case ICON_USB_DRIVE:
        RRectLines(b, 0.30f, 0.30f, 0.70f, 0.92f, 0.07f, c);
        RRectLines(b, 0.38f, 0.08f, 0.62f, 0.30f, 0.02f, c);
        L(b, 0.46f, 0.18f, 0.46f, 0.20f, c);
        L(b, 0.54f, 0.18f, 0.54f, 0.20f, c);
        break;
    case ICON_SD_CARD:   // card with the top-right corner cut off and three contacts
        L(b, 0.24f, 0.10f, 0.58f, 0.10f, c);
        L(b, 0.58f, 0.10f, 0.76f, 0.28f, c);
        L(b, 0.76f, 0.28f, 0.76f, 0.90f, c);
        L(b, 0.76f, 0.90f, 0.24f, 0.90f, c);
        L(b, 0.24f, 0.90f, 0.24f, 0.10f, c);
        L(b, 0.38f, 0.22f, 0.38f, 0.36f, c);
        L(b, 0.50f, 0.22f, 0.50f, 0.36f, c);
        L(b, 0.62f, 0.30f, 0.62f, 0.36f, c);
        break;
    case ICON_GLOBE: {   // circle, equator, two meridian arcs
        Vector2 ctr = P(b, 0.5f, 0.5f);
        cv_ring(ctr, 0.40f * s - b.t * 0.5f, 0.40f * s + b.t * 0.5f, 0, 360, 36, c);
        L(b, 0.12f, 0.50f, 0.88f, 0.50f, c);
        cv_bezier(P(b, 0.50f, 0.10f), P(b, 0.24f, 0.50f), P(b, 0.50f, 0.90f), b.t, c);
        cv_bezier(P(b, 0.50f, 0.10f), P(b, 0.76f, 0.50f), P(b, 0.50f, 0.90f), b.t, c);
    } break;
    case ICON_DISC: {
        Vector2 ctr = P(b, 0.5f, 0.5f);
        cv_ring(ctr, 0.40f * s - b.t * 0.5f, 0.40f * s + b.t * 0.5f, 0, 360, 36, c);
        cv_ring(ctr, 0.10f * s - b.t * 0.5f, 0.10f * s + b.t * 0.5f, 0, 360, 16, c);
    } break;
    case ICON_MIRROR:
        RRectLines(b, 0.06f, 0.14f, 0.70f, 0.70f, 0.05f, c);      // computer screen
        L(b, 0.38f, 0.70f, 0.38f, 0.84f, c);
        L(b, 0.22f, 0.86f, 0.50f, 0.86f, c);
        RRect(b, 0.56f, 0.34f, 0.94f, 0.94f, 0.07f, c);           // phone in front
        RRect(b, 0.61f, 0.42f, 0.89f, 0.82f, 0.02f, shade(c, 0.45f));
        break;
    case ICON_NAV_BACK:
        L(b, 0.70f, 0.20f, 0.70f, 0.80f, c);
        L(b, 0.70f, 0.20f, 0.24f, 0.50f, c);
        L(b, 0.70f, 0.80f, 0.24f, 0.50f, c);
        break;
    case ICON_NAV_HOME: {
        Vector2 ctr = P(b, 0.5f, 0.5f);
        cv_ring(ctr, 0.32f * s - b.t * 0.5f, 0.32f * s + b.t * 0.5f, 0, 360, 32, c);
    } break;
    case ICON_NAV_RECENTS:
        RRectLines(b, 0.22f, 0.22f, 0.78f, 0.78f, 0.06f, c);
        break;
    case ICON_POWER: {
        Vector2 ctr = P(b, 0.5f, 0.54f);
        cv_ring(ctr, 0.32f * s - b.t * 0.5f, 0.32f * s + b.t * 0.5f, -50, 230, 32, c);
        L(b, 0.50f, 0.10f, 0.50f, 0.50f, c);
    } break;
    case ICON_VOLUME_UP:
    case ICON_VOLUME_DOWN:
        RRect(b, 0.06f, 0.38f, 0.24f, 0.62f, 0.02f, c);
        Tri(b, 0.15f, 0.50f, 0.46f, 0.18f, 0.46f, 0.82f, c);
        L(b, 0.60f, 0.50f, 0.92f, 0.50f, c);
        if (icon == ICON_VOLUME_UP) L(b, 0.76f, 0.34f, 0.76f, 0.66f, c);
        break;
    case ICON_BELL:
        cv_sector(P(b, 0.50f, 0.46f), 0.28f * s, 180, 360, 20, c);
        RRect(b, 0.22f, 0.44f, 0.78f, 0.72f, 0.02f, c);
        RRect(b, 0.12f, 0.70f, 0.88f, 0.76f, 0.03f, c);
        Dot(b, 0.50f, 0.85f, 0.08f, c);
        Dot(b, 0.50f, 0.15f, 0.05f, c);
        break;
    case ICON_POPOUT:
        RRectLines(b, 0.10f, 0.26f, 0.74f, 0.90f, 0.05f, c);
        L(b, 0.46f, 0.54f, 0.88f, 0.12f, c);
        L(b, 0.60f, 0.10f, 0.90f, 0.10f, c);
        L(b, 0.90f, 0.10f, 0.90f, 0.40f, c);
        break;
    case ICON_DOCK:
        RRectLines(b, 0.08f, 0.14f, 0.92f, 0.86f, 0.05f, c);
        RRect(b, 0.58f, 0.14f, 0.92f, 0.86f, 0.05f, c);
        L(b, 0.20f, 0.50f, 0.46f, 0.50f, c);
        L(b, 0.46f, 0.50f, 0.36f, 0.40f, c);
        L(b, 0.46f, 0.50f, 0.36f, 0.60f, c);
        break;
    case ICON_SCREEN_OFF:
        RRectLines(b, 0.28f, 0.06f, 0.72f, 0.94f, 0.08f, c);
        L(b, 0.12f, 0.16f, 0.88f, 0.84f, c);
        break;
    case ICON_CAMERA: {
        RRectLines(b, 0.08f, 0.30f, 0.92f, 0.86f, 0.10f, c);
        L(b, 0.32f, 0.30f, 0.39f, 0.17f, c);
        L(b, 0.38f, 0.17f, 0.62f, 0.17f, c);
        L(b, 0.61f, 0.17f, 0.68f, 0.30f, c);
        Vector2 ctr = P(b, 0.50f, 0.575f);
        cv_ring(ctr, 0.16f * s - b.t * 0.5f, 0.16f * s + b.t * 0.5f, 0, 360, 32, c);
        Dot(b, 0.78f, 0.43f, 0.045f, c);
    } break;
    case ICON_COPY:
        RRectLines(b, 0.34f, 0.08f, 0.90f, 0.66f, 0.08f, c);      // the sheet in front
        L(b, 0.10f, 0.40f, 0.10f, 0.84f, c);                       // the one behind: an open corner
        L(b, 0.10f, 0.90f, 0.58f, 0.90f, c);
        L(b, 0.10f, 0.34f, 0.22f, 0.34f, c);
        L(b, 0.64f, 0.78f, 0.64f, 0.90f, c);
        break;
    case ICON_TERMINAL:
        RRectLines(b, 0.06f, 0.14f, 0.94f, 0.86f, 0.08f, c);
        L(b, 0.24f, 0.38f, 0.40f, 0.52f, c);
        L(b, 0.40f, 0.52f, 0.24f, 0.66f, c);
        L(b, 0.48f, 0.68f, 0.74f, 0.68f, c);
        break;
    }
}

// ---------------------------------------------------------------------------
// Render loop
// ---------------------------------------------------------------------------
#define SCISSOR_STACK_MAX 32
static Rectangle g_scissor[SCISSOR_STACK_MAX];
static int g_scissorDepth;

static void apply_scissor(void) {
    if (g_scissorDepth == 0) { EndScissorMode(); return; }
    Rectangle r = g_scissor[g_scissorDepth - 1];
    BeginScissorMode((int)floorf(r.x), (int)floorf(r.y), (int)ceilf(r.width), (int)ceilf(r.height));
}

static Rectangle rect_intersect(Rectangle a, Rectangle b) {
    float x1 = fmaxf(a.x, b.x), y1 = fmaxf(a.y, b.y);
    float x2 = fminf(a.x + a.width, b.x + b.width), y2 = fminf(a.y + a.height, b.y + b.height);
    Rectangle r = { x1, y1, fmaxf(0, x2 - x1), fmaxf(0, y2 - y1) };
    return r;
}

// Checkerboard texture (2x2, repeated) shown behind transparent images.
// ---------------------------------------------------------------------------
// Icon atlas: every (icon, pixel size, colour) is rasterized once and drawn 1:1
// with point sampling at a whole-pixel position, so it is exactly as sharp as it was
// rasterized. The atlas is sized for the UI scale (~1 MB at 100%); when it fills up
// it is simply cleared and refilled with what is on screen.
// ---------------------------------------------------------------------------
#define ICON_CACHE_MAX 384

typedef struct IconSlot { uint32_t key, rgba; Rectangle src; } IconSlot;

static IconSlot  g_iconSlots[ICON_CACHE_MAX];
static int       g_iconSlotCount;
static Texture2D g_iconAtlas;
static int       g_iconAtlasSide;
static int       g_shelfX, g_shelfY, g_shelfH;
static uint8_t  *g_iconPx;
static int       g_iconPxCap;

// Stroke width: whole pixels so straight lines are crisp (1 px up to ~17 px icons at
// 100%, 2 px from ~18 px, 3 px at 200%...).
static float icon_stroke(int s) {
    float t = roundf((float)s * 0.088f);
    return t < 1.0f ? 1.0f : t;
}

static void icon_cache_clear(void) {
    g_iconSlotCount = 0;
    g_shelfX = g_shelfY = g_shelfH = 0;
}

static void icon_atlas_release(void) {
    if (g_iconAtlas.id) UnloadTexture(g_iconAtlas);
    memset(&g_iconAtlas, 0, sizeof(g_iconAtlas));
    icon_cache_clear();
}

static bool icon_atlas_ensure(void) {
    if (g_iconAtlas.id) return true;
    // room for ~22 x 22 toolbar-sized icons at the current scale
    int side = ((int)ceilf(22.0f * (17.0f * g_iconScale + 1.0f)) + 63) / 64 * 64;
    if (side < 384) side = 384;
    if (side > 2048) side = 2048;
    Image blank = GenImageColor(side, side, BLANK);
    g_iconAtlas = LoadTextureFromImage(blank);
    UnloadImage(blank);
    if (!g_iconAtlas.id) return false;
    SetTextureFilter(g_iconAtlas, TEXTURE_FILTER_POINT);
    g_iconAtlasSide = side;
    icon_cache_clear();
    return true;
}

static bool icon_atlas_alloc(int s, int *ox, int *oy) {
    int w = s + 1;   // 1 px gap between icons
    if (g_shelfX + w > g_iconAtlasSide) { g_shelfX = 0; g_shelfY += g_shelfH; g_shelfH = 0; }
    if (g_shelfY + w > g_iconAtlasSide) return false;
    *ox = g_shelfX;
    *oy = g_shelfY;
    g_shelfX += w;
    if (w > g_shelfH) g_shelfH = w;
    return true;
}

static bool icon_cached(IconId icon, int s, Color c, Rectangle *src) {
    uint32_t key = ((uint32_t)icon << 16) | (uint32_t)s;
    uint32_t rgba = (uint32_t)c.r | ((uint32_t)c.g << 8) | ((uint32_t)c.b << 16) | ((uint32_t)c.a << 24);
    for (int i = g_iconSlotCount - 1; i >= 0; i--)
        if (g_iconSlots[i].key == key && g_iconSlots[i].rgba == rgba) { *src = g_iconSlots[i].src; return true; }
    if (!icon_atlas_ensure() || s + 1 > g_iconAtlasSide) return false;
    int ox, oy;
    if (g_iconSlotCount >= ICON_CACHE_MAX || !icon_atlas_alloc(s, &ox, &oy)) {
        rlDrawRenderBatchActive();   // icons queued this frame must sample the old contents
        icon_cache_clear();
        if (!icon_atlas_alloc(s, &ox, &oy)) return false;
    }
    if (!ic_begin(&g_cv, s, s)) return false;
    IconBox b = { 0, 0, (float)s, icon_stroke(s) };
    paint_icon(icon, b, c);
    if (g_iconPxCap < s * s * 4) {
        uint8_t *p = (uint8_t *)realloc(g_iconPx, (size_t)s * (size_t)s * 4);
        if (!p) return false;
        g_iconPx = p;
        g_iconPxCap = s * s * 4;
    }
    ic_to_rgba8(&g_cv, g_iconPx);
    Rectangle rec = { (float)ox, (float)oy, (float)s, (float)s };
    UpdateTextureRec(g_iconAtlas, rec, g_iconPx);
    IconSlot *slot = &g_iconSlots[g_iconSlotCount++];
    slot->key = key;
    slot->rgba = rgba;
    slot->src = rec;
    *src = rec;
    return true;
}

static void draw_icon(IconId icon, Rectangle r, Color c) {
    int s = (int)lroundf(fminf(r.width, r.height));
    if (s < 4 || c.a == 0) return;
    Rectangle src;
    if (!icon_cached(icon, s, c, &src)) return;
    if (g_mirrorW > 0 && icon_is_directional(icon)) src.width = -src.width;   // arrows point the other way (raylib flips negative widths)
    Rectangle dst = { roundf(r.x + (r.width - (float)s) * 0.5f), roundf(r.y + (r.height - (float)s) * 0.5f), (float)s, (float)s };
    DrawTexturePro(g_iconAtlas, src, dst, (Vector2){ 0, 0 }, 0, WHITE);
}

static void draw_image(const ImageData *im, Rectangle box) {
    if (!im->texId || im->texW <= 0 || im->texH <= 0) return;
    Rectangle clip = box;
    if (g_scissorDepth > 0) clip = rect_intersect(clip, g_scissor[g_scissorDepth - 1]);
    if (clip.width <= 0 || clip.height <= 0) return;
    if (g_scissorDepth < SCISSOR_STACK_MAX) g_scissor[g_scissorDepth++] = clip;
    apply_scissor();
    Texture2D tex = { im->texId, im->texW, im->texH, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
    float w = (float)im->texW * im->scale, h = (float)im->texH * im->scale;
    Rectangle dst = { box.x + (box.width - w) * 0.5f, box.y + (box.height - h) * 0.5f, w, h };
    DrawTexturePro(tex, (Rectangle){ 0, 0, (float)im->texW, (float)im->texH }, dst, (Vector2){ 0, 0 }, 0, WHITE);
    g_scissorDepth--;
    apply_scissor();
}

void renderer_set_mirror(float windowWidth) { g_mirrorW = windowWidth > 0 ? windowWidth : 0; }

void renderer_draw(Clay_RenderCommandArray commands) {
    g_scissorDepth = 0;
    g_frameTime = GetTime();
    tl_set_time(g_frameTime);
    release_idle_text_memory(g_frameTime);
    for (int j = 0; j < commands.length; j++) {
        Clay_RenderCommand *cmd = Clay_RenderCommandArray_Get(&commands, j);
        Clay_BoundingBox bb = cmd->boundingBox;
        bool mirrored = g_mirrorW > 0;   // right-to-left interface: laid out left to right, drawn mirrored
        if (mirrored) bb.x = g_mirrorW - bb.x - bb.width;
        Rectangle rect = { bb.x, bb.y, bb.width, bb.height };
        switch (cmd->commandType) {
        case CLAY_RENDER_COMMAND_TYPE_TEXT: {
            Clay_TextRenderData *t = &cmd->renderData.text;
            int need = t->stringContents.length + 1;
            if (need > g_textBufCap) {
                free(g_textBuf);
                g_textBufCap = need * 2;
                g_textBuf = (char *)malloc((size_t)g_textBufCap);
            }
            memcpy(g_textBuf, t->stringContents.chars, (size_t)t->stringContents.length);
            g_textBuf[t->stringContents.length] = 0;
            int fontIdx = t->fontId < FONT_COUNT ? t->fontId : 0;
            Font font = g_fonts[fontIdx];
            float y = bb.y;
            if (t->lineHeight && t->lineHeight > t->fontSize) y += (float)(t->lineHeight - t->fontSize) * 0.5f;
            draw_text_line(fontIdx, &font, g_textBuf, bb.x, roundf(y), (float)t->fontSize, (float)t->letterSpacing, to_color(t->textColor));
        } break;
        case CLAY_RENDER_COMMAND_TYPE_IMAGE: {
            Texture2D tex = *(Texture2D *)cmd->renderData.image.imageData;
            Clay_Color tint = cmd->renderData.image.backgroundColor;
            if (tint.r == 0 && tint.g == 0 && tint.b == 0 && tint.a == 0) tint = (Clay_Color){ 255, 255, 255, 255 };
            Rectangle src = { 0, 0, (float)tex.width, (float)tex.height };
            Vector2 origin = { 0, 0 };
            DrawTexturePro(tex, src, rect, origin, 0, to_color(tint));
        } break;
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: {
            Rectangle r = rect;
            if (g_scissorDepth > 0) r = rect_intersect(r, g_scissor[g_scissorDepth - 1]);
            if (g_scissorDepth < SCISSOR_STACK_MAX) g_scissor[g_scissorDepth++] = r;
            apply_scissor();
        } break;
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:
            if (g_scissorDepth > 0) g_scissorDepth--;
            apply_scissor();
            break;
        case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
            Clay_RectangleRenderData *rr = &cmd->renderData.rectangle;
            float radius = mirrored ? rr->cornerRadius.topRight : rr->cornerRadius.topLeft;
            float m = fminf(rect.width, rect.height);
            if (radius > 0 && m > 0) DrawRectangleRounded(rect, fminf(1.0f, radius * 2 / m), 8, to_color(rr->backgroundColor));
            else DrawRectangleRec(rect, to_color(rr->backgroundColor));
        } break;
        case CLAY_RENDER_COMMAND_TYPE_BORDER: {
            Clay_BorderRenderData *br = &cmd->renderData.border;
            Color col = to_color(br->color);
            Clay_BorderWidth w = br->width;
            float radius = mirrored ? br->cornerRadius.topRight : br->cornerRadius.topLeft;
            if (mirrored) { uint16_t t = w.left; w.left = w.right; w.right = t; }
            bool uniform = w.left == w.right && w.left == w.top && w.left == w.bottom && w.left > 0;
            if (uniform && radius > 0) {
                float m = fminf(rect.width, rect.height);
                DrawRectangleRoundedLinesEx(rect, fminf(1.0f, radius * 2 / m), 8, (float)w.left, col);
            } else {
                if (w.left)   DrawRectangleRec((Rectangle){ rect.x, rect.y, (float)w.left, rect.height }, col);
                if (w.right)  DrawRectangleRec((Rectangle){ rect.x + rect.width - w.right, rect.y, (float)w.right, rect.height }, col);
                if (w.top)    DrawRectangleRec((Rectangle){ rect.x, rect.y, rect.width, (float)w.top }, col);
                if (w.bottom) DrawRectangleRec((Rectangle){ rect.x, rect.y + rect.height - w.bottom, rect.width, (float)w.bottom }, col);
            }
        } break;
        case CLAY_RENDER_COMMAND_TYPE_CUSTOM: {
            void *data = cmd->renderData.custom.customData;
            if (!data) break;
            switch (*(int *)data) {
            case CUSTOM_ICON: { IconData *icon = (IconData *)data; draw_icon(icon->icon, rect, to_color(icon->color)); } break;
            case CUSTOM_IMAGE: draw_image((ImageData *)data, rect); break;
            case CUSTOM_SPINNER: {
                SpinnerData *sp = (SpinnerData *)data;
                float r = fminf(rect.width, rect.height) * 0.5f, th = fmaxf(2.0f, r * 0.16f);
                Vector2 ctr = { rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f };
                Color col = to_color(sp->color);
                Color faint = col;
                faint.a = (unsigned char)(col.a / 4);
                DrawRing(ctr, r - th, r, 0, 360, 48, faint);
                float a0 = fmodf(sp->time * 300.0f, 360.0f);
                DrawRing(ctr, r - th, r, a0, a0 + 100.0f, 24, col);
            } break;
            default: break;
            }
        } break;
        case CLAY_RENDER_COMMAND_TYPE_OVERLAY_COLOR_START:
        case CLAY_RENDER_COMMAND_TYPE_OVERLAY_COLOR_END:
        case CLAY_RENDER_COMMAND_TYPE_NONE:
        default:
            break;
        }
    }
    if (g_scissorDepth) { g_scissorDepth = 0; EndScissorMode(); }
}

void renderer_set_window_icon(void) {
    Image icon = LoadImageFromMemory(".png", icon_png, (int)icon_png_len);
    if (icon.data) {
        SetWindowIcon(icon);
        UnloadImage(icon);
    }
}
