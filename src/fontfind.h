// ADBuddy - finds a font installed on the system for characters the bundled fonts
// do not have (Chinese, Japanese, Korean, other scripts in file names).
//
// Windows: known fonts in %WINDIR%\Fonts (Microsoft YaHei, Meiryo, Malgun Gothic,
// Nirmala UI, Leelawadee UI, Ebrima, ...). Linux: fontconfig's fc-match when it is
// installed, else common Noto / WenQuanYi / Droid font files.
#ifndef ADBUDDY_FONTFIND_H
#define ADBUDDY_FONTFIND_H

#include <stdbool.h>
#include <stdint.h>

typedef struct FontFile {
    unsigned char *data;   // whole file: mapped read-only (or malloc'd); fontfind_release()
    int            len;
    int            index;  // face in a collection (.ttc)
    bool           mapped;
    char           path[512];
} FontFile;

// Returns true and fills *out with a font that has a glyph for `cp`. `lang` (BCP 47,
// may be NULL) picks the regional style for Han characters: ja, ko, zh-TW, zh-CN.
// `skip(user, path, index)` rejects fonts the caller already uses.
bool fontfind_for_char(uint32_t cp, const char *lang, bool (*skip)(void *user, const char *path, int index),
                       void *user, FontFile *out);

// Unmaps / frees f->data.
void fontfind_release(FontFile *f);

// True when the font data has a glyph for `cp` (cmap lookup with stb_truetype).
bool fontfind_has_glyph(const unsigned char *data, int len, int index, uint32_t cp);

#endif
