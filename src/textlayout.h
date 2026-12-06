// ADBuddy - bidirectional text and Arabic shaping (HarfBuzz) for one line of UTF-8 text.
//
// Plain left-to-right text never comes here (tl_needs_layout is false) and is drawn
// character by character as before. Text with Arabic or Hebrew letters is split into
// runs by direction (a compact version of the Unicode bidi algorithm: paragraph
// direction from the first strong letter, numbers, neutrals, mirrored brackets) and by
// font. Runs are put in visual order; Arabic runs are shaped with HarfBuzz so letters
// join and take their initial / medial / final forms.
#ifndef ADBUDDY_TEXTLAYOUT_H
#define ADBUDDY_TEXTLAYOUT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum TlFace { TL_FACE_LATIN = 0, TL_FACE_ARABIC = 1 } TlFace;

typedef struct TlGlyph {
    uint8_t  face;      // TlFace
    uint8_t  rtl;       // belongs to a right-to-left run
    uint32_t id;        // LATIN: Unicode codepoint (brackets already mirrored); ARABIC: glyph index in the Arabic font
    float    x, y;      // position relative to the line start; y is the offset from the baseline (down is +)
    float    advance;
    int      cluster;   // byte offset of the (first) source character
} TlGlyph;

// Advance in pixels of `codepoint` in the Latin UI font.
typedef float (*TlAdvanceFn)(void *user, uint32_t codepoint);

// Registers the Arabic fonts (kept by reference). Without them Arabic letters are
// still ordered right-to-left, but drawn unshaped with the Latin font.
bool tl_set_arabic_fonts(const unsigned char *regular, int regularLen, const unsigned char *medium, int mediumLen);
bool tl_have_arabic_fonts(void);
void tl_shutdown(void);

// True when `text` (len bytes) has right-to-left letters or Arabic characters.
bool tl_needs_layout(const char *text, int len);

// Lays out one line (no '\n'). Latin-font characters advance by advanceFn + spacing;
// Arabic runs are shaped at arabicEmPx pixels per em with the regular or medium face.
// Returns the glyph count; *out stays valid until the next call.
int tl_layout(const char *text, int len, bool medium, float arabicEmPx, float spacing,
              TlAdvanceFn advanceFn, void *user, const TlGlyph **out, float *width);

// Caret x for byte offset `pos` (0..textLen) in a layout returned by tl_layout.
float tl_caret_x(const TlGlyph *g, int count, int textLen, int pos, float width);

// The resolved embedding level of every character (for tests): 0 / 2 left-to-right,
// 1 right-to-left. Returns the character count (at most cap).
int tl_bidi_levels(const char *text, int len, uint8_t *levels, int cap);

#endif
