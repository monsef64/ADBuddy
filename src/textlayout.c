// ADBuddy - bidirectional text and Arabic shaping, see textlayout.h
#include "textlayout.h"

#include <hb.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Character properties
// ---------------------------------------------------------------------------
enum { BC_L, BC_R, BC_EN, BC_AN, BC_CS, BC_ET, BC_NSM, BC_WS, BC_ON };

static bool is_arabic_mark(uint32_t c) {
    return (c >= 0x0610 && c <= 0x061A) || (c >= 0x064B && c <= 0x065F) || c == 0x0670 || (c >= 0x06D6 && c <= 0x06DC) ||
           (c >= 0x06DF && c <= 0x06E4) || c == 0x06E7 || c == 0x06E8 || (c >= 0x06EA && c <= 0x06ED) ||
           (c >= 0x0898 && c <= 0x089F) || (c >= 0x08CA && c <= 0x08E1) || (c >= 0x08E3 && c <= 0x08FF);
}

// Characters drawn with the Arabic font.
static bool is_arabic_face(uint32_t c) {
    return (c >= 0x0600 && c <= 0x06FF) || (c >= 0x0750 && c <= 0x077F) || (c >= 0x0870 && c <= 0x08FF) ||
           (c >= 0xFB50 && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFC);
}

// Simplified Unicode bidi classes (UAX #9) for the characters a file manager meets.
static int bidi_class(uint32_t c) {
    if (c < 0x80) {
        if (c >= '0' && c <= '9') return BC_EN;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return BC_L;
        if (c == ' ' || c == '\t') return BC_WS;
        if (c == ',' || c == '.' || c == ':' || c == '/') return BC_CS;
        if (c == '#' || c == '$' || c == '%' || c == '+' || c == '-') return BC_ET;
        return BC_ON;
    }
    if (c == 0xA0) return BC_CS;
    if ((c >= 0xA2 && c <= 0xA5) || c == 0xB0 || c == 0xB1) return BC_ET;
    if (c == 0xB2 || c == 0xB3 || c == 0xB9) return BC_EN;
    if (c == 0xAA || c == 0xB5 || c == 0xBA) return BC_L;
    if (c < 0xC0 || c == 0xD7 || c == 0xF7) return BC_ON;
    if (c >= 0x0300 && c <= 0x036F) return BC_NSM;
    if (c >= 0x0591 && c <= 0x05BD) return BC_NSM;
    if (c >= 0x0590 && c <= 0x05FF) return BC_R;
    if ((c >= 0x0600 && c <= 0x0605) || (c >= 0x0660 && c <= 0x0669) || c == 0x066B || c == 0x066C) return BC_AN;
    if (c >= 0x06F0 && c <= 0x06F9) return BC_EN;
    if (c == 0x060C) return BC_CS;
    if (is_arabic_mark(c)) return BC_NSM;
    if (c >= 0x0600 && c <= 0x08FF) return BC_R;
    if (c >= 0xFB1D && c <= 0xFDFF) return BC_R;
    if (c >= 0xFE70 && c <= 0xFEFE) return BC_R;
    if (c == 0x200C || c == 0x200D) return BC_NSM;   // joiners: zero width, keep the run together
    if (c == 0x200E) return BC_L;                     // LRM
    if (c == 0x200F || c == 0x061C) return BC_R;     // RLM, ALM
    if (c >= 0x2000 && c <= 0x200A) return BC_WS;
    if (c >= 0x2010 && c <= 0x2BFF) return (c >= 0x2030 && c <= 0x2034) ? BC_ET : BC_ON;
    if (c >= 0x3000 && c <= 0x303F) return BC_ON;
    return BC_L;
}

static uint32_t mirror_char(uint32_t c) {
    switch (c) {
    case '(': return ')';
    case ')': return '(';
    case '[': return ']';
    case ']': return '[';
    case '{': return '}';
    case '}': return '{';
    case '<': return '>';
    case '>': return '<';
    case 0xAB: return 0xBB;
    case 0xBB: return 0xAB;
    case 0x2039: return 0x203A;
    case 0x203A: return 0x2039;
    default: return c;
    }
}

static uint32_t utf8_next(const char *s, int len, int *i) {
    const unsigned char *p = (const unsigned char *)s + *i;
    int left = len - *i;
    uint32_t c = p[0];
    int n = 1;
    if (c >= 0xF0 && left >= 4 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        c = ((c & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) | ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F); n = 4;
    } else if (c >= 0xE0 && left >= 3 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        c = ((c & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F); n = 3;
    } else if (c >= 0xC0 && left >= 2 && (p[1] & 0xC0) == 0x80) {
        c = ((c & 0x1F) << 6) | (p[1] & 0x3F); n = 2;
    } else if (c >= 0x80) {
        c = '?';
    }
    *i += n;
    return c;
}

bool tl_needs_layout(const char *text, int len) {
    for (int i = 0; i < len;) {
        unsigned char b = (unsigned char)text[i];
        if (b < 0xD6) { i++; continue; }   // fast skip: everything below U+0580 starts with a smaller byte
        uint32_t c = utf8_next(text, len, &i);
        if ((c >= 0x0590 && c <= 0x08FF) || (c >= 0xFB1D && c <= 0xFEFE) || c == 0x200F) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Scratch buffers (one layout at a time, render thread only)
// ---------------------------------------------------------------------------
static uint32_t *g_cp;
static int      *g_off;
static uint8_t  *g_cls, *g_lev;
static int       g_charCap;
static TlGlyph  *g_glyphs;
static int       g_glyphCap, g_glyphCount;

typedef struct TlRun { int start, end; uint8_t level, face; } TlRun;   // character indices [start, end)
static TlRun *g_runs;
static int    g_runCap;

static bool reserve_chars(int n) {
    if (n <= g_charCap) return true;
    int cap = n < 64 ? 64 : n * 2;
    uint32_t *cp = (uint32_t *)realloc(g_cp, sizeof(uint32_t) * (size_t)cap);
    if (cp) g_cp = cp;
    int *off = (int *)realloc(g_off, sizeof(int) * (size_t)(cap + 1));
    if (off) g_off = off;
    uint8_t *cls = (uint8_t *)realloc(g_cls, (size_t)cap);
    if (cls) g_cls = cls;
    uint8_t *lev = (uint8_t *)realloc(g_lev, (size_t)cap);
    if (lev) g_lev = lev;
    TlRun *runs = (TlRun *)realloc(g_runs, sizeof(TlRun) * (size_t)cap);
    if (runs) g_runs = runs;
    if (!cp || !off || !cls || !lev || !runs) return false;
    g_charCap = cap;
    g_runCap = cap;
    return true;
}

static TlGlyph *push_glyph(void) {
    if (g_glyphCount == g_glyphCap) {
        int cap = g_glyphCap ? g_glyphCap * 2 : 128;
        TlGlyph *g = (TlGlyph *)realloc(g_glyphs, sizeof(TlGlyph) * (size_t)cap);
        if (!g) return NULL;
        g_glyphs = g;
        g_glyphCap = cap;
    }
    TlGlyph *g = &g_glyphs[g_glyphCount++];
    memset(g, 0, sizeof(*g));
    return g;
}

// ---------------------------------------------------------------------------
// Bidi: resolve one embedding level per character (UAX #9, rules P2-P3, W1-W7, N1-N2, I1-I2, L1)
// ---------------------------------------------------------------------------
static int decode(const char *text, int len) {
    int n = 0;
    for (int i = 0; i < len;) {
        if (!reserve_chars(n + 1)) break;
        g_off[n] = i;
        g_cp[n] = utf8_next(text, len, &i);
        n++;
    }
    if (g_off) g_off[n] = len;
    return n;
}

static int resolve_levels(int n) {
    uint8_t *cls = g_cls, *lev = g_lev;
    int para = 0;
    memset(lev, 0, (size_t)n);
    for (int i = 0; i < n; i++) cls[i] = (uint8_t)bidi_class(g_cp[i]);
    for (int i = 0; i < n; i++) {
        if (cls[i] == BC_L) { para = 0; break; }
        if (cls[i] == BC_R) { para = 1; break; }
    }
    int sos = para ? BC_R : BC_L;
    // W1: a mark takes the type of the character before it
    for (int i = 0; i < n; i++) if (cls[i] == BC_NSM) cls[i] = (uint8_t)(i ? cls[i - 1] : sos);
    // W2: European digits after Arabic letters behave like Arabic digits
    int strong = sos;
    for (int i = 0; i < n; i++) {
        if (cls[i] == BC_L || cls[i] == BC_R) strong = cls[i];
        else if (cls[i] == BC_EN && strong == BC_R) cls[i] = BC_AN;
    }
    // W4: one separator between two numbers of the same kind joins them (1,000  3.5)
    for (int i = 1; i + 1 < n; i++) {
        if (cls[i] != BC_CS && !(cls[i] == BC_ET && (g_cp[i] == '+' || g_cp[i] == '-'))) continue;
        if (cls[i - 1] == BC_EN && cls[i + 1] == BC_EN) cls[i] = BC_EN;
        else if (cls[i] == BC_CS && cls[i - 1] == BC_AN && cls[i + 1] == BC_AN) cls[i] = BC_AN;
    }
    // W5: currency / percent signs next to European numbers
    for (int i = 0; i < n; i++) {
        if (cls[i] != BC_ET) continue;
        int j = i;
        while (j < n && cls[j] == BC_ET) j++;
        bool en = (i > 0 && cls[i - 1] == BC_EN) || (j < n && cls[j] == BC_EN);
        for (int k = i; k < j; k++) cls[k] = en ? BC_EN : BC_ON;
        i = j - 1;
    }
    // W6: leftover separators are neutral
    for (int i = 0; i < n; i++) if (cls[i] == BC_CS || cls[i] == BC_ET) cls[i] = BC_ON;
    // W7: European numbers after left-to-right text are left-to-right
    strong = sos;
    for (int i = 0; i < n; i++) {
        if (cls[i] == BC_L || cls[i] == BC_R) strong = cls[i];
        else if (cls[i] == BC_EN && strong == BC_L) cls[i] = BC_L;
    }
    // N0: a bracket pair takes the direction of what it encloses (or of the text
    // before it when that agrees), so "(نسخة)" keeps its brackets together
    {
        enum { MAXPAIR = 32 };
        int stack[MAXPAIR], depth = 0;
        int pairs[MAXPAIR][2], np = 0;
        for (int i = 0; i < n && np < MAXPAIR; i++) {
            if (cls[i] != BC_ON) continue;
            uint32_t c = g_cp[i];
            if (c == '(' || c == '[' || c == '{') {
                if (depth == MAXPAIR) break;
                stack[depth++] = i;
            } else if (c == ')' || c == ']' || c == '}') {
                uint32_t open = c == ')' ? '(' : c == ']' ? '[' : '{';
                for (int d = depth - 1; d >= 0; d--) {
                    if (g_cp[stack[d]] != open) continue;
                    pairs[np][0] = stack[d];
                    pairs[np][1] = i;
                    np++;
                    depth = d;
                    break;
                }
            }
        }
        // in the order of the opening brackets
        for (int a = 0; a < np; a++)
            for (int b2 = a + 1; b2 < np; b2++)
                if (pairs[b2][0] < pairs[a][0]) { int t0 = pairs[a][0], t1 = pairs[a][1]; pairs[a][0] = pairs[b2][0]; pairs[a][1] = pairs[b2][1]; pairs[b2][0] = t0; pairs[b2][1] = t1; }
        for (int k = 0; k < np; k++) {
            int o = pairs[k][0], c = pairs[k][1];
            bool sameDir = false, opposite = false;
            for (int i = o + 1; i < c; i++) {
                int t = cls[i] == BC_L ? BC_L : (cls[i] == BC_R || cls[i] == BC_EN || cls[i] == BC_AN) ? BC_R : -1;
                if (t < 0) continue;
                if (t == sos) sameDir = true; else opposite = true;
            }
            int dir = -1;
            if (sameDir) dir = sos;
            else if (opposite) {
                int before = sos;
                for (int i = o - 1; i >= 0; i--) {
                    if (cls[i] == BC_L) { before = BC_L; break; }
                    if (cls[i] == BC_R || cls[i] == BC_EN || cls[i] == BC_AN) { before = BC_R; break; }
                }
                dir = before != sos ? before : sos;
            }
            if (dir >= 0) cls[o] = cls[c] = (uint8_t)dir;
        }
    }
    // N1 / N2: neutrals between two runs of the same direction take it; otherwise the paragraph's
    for (int i = 0; i < n; i++) {
        if (cls[i] != BC_WS && cls[i] != BC_ON) continue;
        int j = i;
        while (j < n && (cls[j] == BC_WS || cls[j] == BC_ON)) j++;
        int before = i > 0 ? (cls[i - 1] == BC_L ? BC_L : BC_R) : sos;
        int after = j < n ? (cls[j] == BC_L ? BC_L : BC_R) : sos;
        int dir = before == after ? before : sos;
        for (int k = i; k < j; k++) lev[k] = (uint8_t)(dir == BC_L ? (para ? 2 : 0) : 1);
        for (int k = i; k < j; k++) cls[k] = (uint8_t)(cls[k] == BC_WS ? BC_WS : BC_ON);   // keep for L1
        for (int k = i; k < j; k++) lev[k] |= 0x80;   // resolved
        i = j - 1;
    }
    // I1 / I2
    for (int i = 0; i < n; i++) {
        if (lev[i] & 0x80) { lev[i] &= 0x7F; continue; }
        int c = cls[i];
        if (para == 0) lev[i] = (uint8_t)(c == BC_L ? 0 : c == BC_R ? 1 : 2);
        else lev[i] = (uint8_t)(c == BC_R ? 1 : 2);
    }
    // L1: trailing white space goes back to the paragraph level
    for (int i = n - 1; i >= 0 && g_cp[i] == ' '; i--) lev[i] = (uint8_t)para;
    return para;
}

int tl_bidi_levels(const char *text, int len, uint8_t *levels, int cap) {
    int n = decode(text, len);
    if (n > g_charCap) n = g_charCap;
    resolve_levels(n);
    if (n > cap) n = cap;
    memcpy(levels, g_lev, (size_t)n);
    return n;
}

// ---------------------------------------------------------------------------
// HarfBuzz
// ---------------------------------------------------------------------------
static hb_font_t   *g_hbFont[2];
static hb_buffer_t *g_hbBuf;
static hb_language_t g_lang;

static hb_font_t *make_font(const unsigned char *data, int len) {
    if (!data || len <= 0) return NULL;
    hb_blob_t *blob = hb_blob_create((const char *)data, (unsigned int)len, HB_MEMORY_MODE_READONLY, NULL, NULL);
    hb_face_t *face = hb_face_create(blob, 0);
    hb_blob_destroy(blob);
    hb_font_t *font = NULL;
    if (hb_face_get_glyph_count(face) > 0) font = hb_font_create(face);
    hb_face_destroy(face);
    return font;
}

bool tl_set_arabic_fonts(const unsigned char *regular, int regularLen, const unsigned char *medium, int mediumLen) {
    tl_shutdown();
    g_hbFont[0] = make_font(regular, regularLen);
    g_hbFont[1] = make_font(medium, mediumLen);
    if (!g_hbFont[1] && g_hbFont[0]) g_hbFont[1] = hb_font_reference(g_hbFont[0]);
    if (!g_hbFont[0]) { tl_shutdown(); return false; }
    g_hbBuf = hb_buffer_create();
    g_lang = hb_language_from_string("ar", -1);
    return hb_buffer_allocation_successful(g_hbBuf);
}

bool tl_have_arabic_fonts(void) { return g_hbFont[0] != NULL; }

void tl_shutdown(void) {
    for (int i = 0; i < 2; i++) {
        if (g_hbFont[i]) hb_font_destroy(g_hbFont[i]);
        g_hbFont[i] = NULL;
    }
    if (g_hbBuf) hb_buffer_destroy(g_hbBuf);
    g_hbBuf = NULL;
}

static float shape_arabic(const char *text, int len, const TlRun *r, bool medium, float emPx, float pen) {
    hb_font_t *font = g_hbFont[medium ? 1 : 0];
    int scale = (int)lroundf(emPx * 64.0f);
    hb_font_set_scale(font, scale, scale);
    hb_buffer_clear_contents(g_hbBuf);
    hb_buffer_add_utf8(g_hbBuf, text, len, (unsigned int)g_off[r->start], g_off[r->end] - g_off[r->start]);
    hb_buffer_set_direction(g_hbBuf, (r->level & 1) ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(g_hbBuf, HB_SCRIPT_ARABIC);
    hb_buffer_set_language(g_hbBuf, g_lang);
    hb_shape(font, g_hbBuf, NULL, 0);
    unsigned int count = 0;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(g_hbBuf, &count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(g_hbBuf, NULL);
    for (unsigned int k = 0; k < count; k++) {
        TlGlyph *g = push_glyph();
        if (!g) break;
        g->face = TL_FACE_ARABIC;
        g->rtl = (uint8_t)(r->level & 1);
        g->id = info[k].codepoint;
        g->x = pen + (float)pos[k].x_offset / 64.0f;
        g->y = -(float)pos[k].y_offset / 64.0f;
        g->advance = (float)pos[k].x_advance / 64.0f;
        g->cluster = (int)info[k].cluster;
        pen += g->advance;
    }
    return pen;
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
int tl_layout(const char *text, int len, bool medium, float arabicEmPx, float spacing,
              TlAdvanceFn advanceFn, void *user, const TlGlyph **out, float *width) {
    g_glyphCount = 0;
    int n = decode(text, len);
    if (n > g_charCap) n = g_charCap;
    float pen = 0;
    if (n > 0) {
        resolve_levels(n);
        bool shape = g_hbFont[0] && arabicEmPx > 0;
        // runs of one level and one font, in logical order
        int runs = 0, maxLevel = 0;
        for (int i = 0; i < n;) {
            uint8_t face = (uint8_t)((shape && (is_arabic_face(g_cp[i]))) ? TL_FACE_ARABIC : TL_FACE_LATIN);
            int j = i + 1;
            while (j < n && g_lev[j] == g_lev[i]) {
                uint32_t c = g_cp[j];
                uint8_t f = (uint8_t)((shape && (is_arabic_face(c) || ((c == 0x200C || c == 0x200D) && face == TL_FACE_ARABIC)))
                                          ? TL_FACE_ARABIC : TL_FACE_LATIN);
                if (f != face) break;
                j++;
            }
            g_runs[runs].start = i;
            g_runs[runs].end = j;
            g_runs[runs].level = g_lev[i];
            g_runs[runs].face = face;
            if (g_lev[i] > maxLevel) maxLevel = g_lev[i];
            runs++;
            i = j;
        }
        // L2: reverse every sequence of runs at or above each odd level, highest first
        for (int lvl = maxLevel; lvl >= 1; lvl--) {
            for (int i = 0; i < runs;) {
                if (g_runs[i].level < lvl) { i++; continue; }
                int j = i;
                while (j < runs && g_runs[j].level >= lvl) j++;
                for (int a = i, b = j - 1; a < b; a++, b--) { TlRun t = g_runs[a]; g_runs[a] = g_runs[b]; g_runs[b] = t; }
                i = j;
            }
        }
        for (int r = 0; r < runs; r++) {
            const TlRun *run = &g_runs[r];
            bool rtl = (run->level & 1) != 0;
            if (run->face == TL_FACE_ARABIC) { pen = shape_arabic(text, len, run, medium, arabicEmPx, pen); continue; }
            for (int k = 0; k < run->end - run->start; k++) {
                int i = rtl ? run->end - 1 - k : run->start + k;
                TlGlyph *g = push_glyph();
                if (!g) break;
                g->face = TL_FACE_LATIN;
                g->rtl = (uint8_t)rtl;
                g->id = rtl ? mirror_char(g_cp[i]) : g_cp[i];
                g->x = pen;
                g->advance = advanceFn ? advanceFn(user, g->id) + spacing : 0;
                g->cluster = g_off[i];
                pen += g->advance;
            }
        }
    }
    if (out) *out = g_glyphs;
    if (width) *width = pen;
    return g_glyphCount;
}

float tl_caret_x(const TlGlyph *g, int count, int textLen, int pos, float width) {
    if (count <= 0) return 0;
    if (pos >= textLen) {   // after the logically last character: its trailing edge
        int last = -1;
        for (int i = 0; i < count; i++) if (last < 0 || g[i].cluster > g[last].cluster) last = i;
        float x = g[last].rtl ? g[last].x : g[last].x + g[last].advance;
        for (int i = 0; i < count; i++) {
            if (g[i].cluster != g[last].cluster) continue;
            if (g[last].rtl) x = fminf(x, g[i].x);
            else x = fmaxf(x, g[i].x + g[i].advance);
        }
        return x;
    }
    // the cluster holding `pos`: the largest cluster start <= pos; its leading edge
    int best = -1;
    for (int i = 0; i < count; i++)
        if (g[i].cluster <= pos && (best < 0 || g[i].cluster > g[best].cluster)) best = i;
    if (best < 0) return g[0].rtl ? width : 0;
    bool rtl = g[best].rtl;
    float x = rtl ? -1e9f : 1e9f;
    for (int i = 0; i < count; i++) {
        if (g[i].cluster != g[best].cluster) continue;
        if (rtl) x = fmaxf(x, g[i].x + g[i].advance);
        else x = fminf(x, g[i].x);
    }
    return x;
}
