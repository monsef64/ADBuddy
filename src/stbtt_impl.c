// stb_truetype (public domain / MIT, bundled with raylib), compiled once for the
// Arabic glyph cache in renderer.c: Arabic text is drawn by glyph index (after
// HarfBuzz shaping), which raylib's font API (codepoints only) cannot do. raylib
// keeps its own copy static, so the two never clash.
#include <stdlib.h>
#define STB_TRUETYPE_IMPLEMENTATION
#include "external/stb_truetype.h"
