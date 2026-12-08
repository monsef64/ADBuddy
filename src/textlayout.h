// ADBuddy - bidirectional text and complex-script shaping (HarfBuzz) for one line of UTF-8 text.
//
// Text the Latin UI font can draw left to right never comes here (tl_needs_layout is
// false) and is drawn character by character. Other text is split into runs by
// direction (a compact version of the Unicode bidi algorithm: paragraph direction from
// the first strong letter, numbers, neutrals, mirrored brackets) and by font. Runs are
// put in visual order; runs in other fonts (Arabic, Hebrew, Devanagari, Bengali, Tamil,
// Thai, CJK, system fallbacks...) are shaped with HarfBuzz so letters join, reorder
// and stack as the script requires.
#ifndef ADBUDDY_TEXTLAYOUT_H
#define ADBUDDY_TEXTLAYOUT_H

#include <stdbool.h>
#include <stdint.h>

// Glyph sources: 0 is the Latin UI font (drawn by codepoint); 1.. are the faces
// registered with tl_add_face (drawn by glyph index), the bundled Arabic font first.
enum { TL_FACE_LATIN = 0, TL_FACE_ARABIC = 1, TL_MAX_FACES = 32 };

typedef struct TlGlyph {
    uint8_t  face;      // TL_FACE_LATIN or a face index
    uint8_t  rtl;       // belongs to a right-to-left run
    uint32_t id;        // LATIN: Unicode codepoint (brackets already mirrored); else glyph index in the face
    float    x, y;      // position relative to the line start; y is the offset from the baseline (down is +)
    float    advance;
    int      cluster;   // byte offset of the (first) source character
} TlGlyph;

// Advance in pixels of `codepoint` in the Latin UI font.
typedef float (*TlAdvanceFn)(void *user, uint32_t codepoint);

// Registers a font face (kept by reference) for characters the Latin UI font does
// not have; `index` picks the face of a collection (.ttc). `medium` may be NULL (the
// regular face is used for medium text). Faces are tried in the order they were
// added; a `lastResort` face only after the fallback callback found nothing.
// Returns the face index, or 0 when the data is not a usable font.
int  tl_add_face(const unsigned char *regular, int regularLen, int regularIndex,
                 const unsigned char *medium, int mediumLen, int mediumIndex, bool lastResort);
int  tl_face_count(void);                  // highest face index in use
// Forgets the faces added after the first `keep` ones (e.g. system fonts chosen
// for another language). The caller owns the font data.
void tl_truncate_faces(int keep);
// Forgets one face; the faces after it move down one index (glyph caches keyed by
// face index must be cleared). The caller owns the font data.
void tl_remove_face(int face);
// Clock for tl_face_last_used (seconds, any origin): set it once per frame.
void tl_set_time(double now);
// When the face last shaped text (or was added), in tl_set_time's clock.
double tl_face_last_used(int face);
bool tl_face_has(int face, uint32_t codepoint);
// Asked for a character no registered face has (once per character until the faces
// change). May register a new face and return its index; 0 = none.
typedef int (*TlFallbackFn)(void *user, uint32_t codepoint);
void tl_set_fallback(TlFallbackFn fn, void *user);
// Language of the text for HarfBuzz (picks e.g. Japanese vs Chinese glyph forms).
void tl_set_language(const char *bcp47);

// Compatibility: registers the Arabic fonts as face 1 (forgetting any other face).
bool tl_set_arabic_fonts(const unsigned char *regular, int regularLen, const unsigned char *medium, int mediumLen);
bool tl_have_arabic_fonts(void);
void tl_shutdown(void);

// True for characters drawn with the Latin UI font (the codepoints baked into its atlas).
bool tl_in_latin_font(uint32_t codepoint);
// The ranges tl_in_latin_font accepts, for building the Latin atlas: pairs of first/last.
int  tl_latin_ranges(const uint32_t (**ranges)[2]);
// Tells which codepoints of those ranges the Latin font really has (NULL = all);
// the others are drawn with the other faces.
void tl_set_latin_coverage(bool (*has)(void *user, uint32_t codepoint), void *user);

// True when `text` (len bytes) needs tl_layout: right-to-left letters or characters
// the Latin UI font does not have.
bool tl_needs_layout(const char *text, int len);

// Lays out one line (no '\n'). Latin-font characters advance by advanceFn + spacing;
// other runs are shaped with HarfBuzz at emPx pixels per em (regular or medium face).
// emPx <= 0 disables shaping (everything uses the Latin font). Returns the glyph
// count; *out stays valid until the next call.
int tl_layout(const char *text, int len, bool medium, float emPx, float spacing,
              TlAdvanceFn advanceFn, void *user, const TlGlyph **out, float *width);

// Caret x for byte offset `pos` (0..textLen) in a layout returned by tl_layout.
float tl_caret_x(const TlGlyph *g, int count, int textLen, int pos, float width);

// The resolved embedding level of every character (for tests): 0 / 2 left-to-right,
// 1 right-to-left. Returns the character count (at most cap).
int tl_bidi_levels(const char *text, int len, uint8_t *levels, int cap);

#endif
