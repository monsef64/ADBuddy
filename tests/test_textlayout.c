// Bidi ordering + Arabic shaping (HarfBuzz) tests for src/textlayout.c
//   test_textlayout assets/NotoSansArabicUI-Regular.ttf
#include "textlayout.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static float adv10(void *user, uint32_t cp) { (void)user; (void)cp; return 10.0f; }

static unsigned char *read_file(const char *path, int *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = (unsigned char *)malloc((size_t)n);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
    fclose(f);
    *len = (int)n;
    return d;
}

static int levels(const char *s, uint8_t *lv) { return tl_bidi_levels(s, (int)strlen(s), lv, 64); }

static void test_detect(void) {
    CHECK(!tl_needs_layout("hello world.txt", 15));
    CHECK(!tl_needs_layout("caf\xc3\xa9 \xd0\x9f\xd1\x80\xd0\xb8", 14));        // café При
    CHECK(tl_needs_layout("\xd9\x85\xd9\x84\xd9\x81.txt", 10));                 // ملف.txt
    CHECK(tl_needs_layout("a \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d", 8));          // Hebrew
}

static void test_levels(void) {
    uint8_t lv[64];
    // "abc ملف": left-to-right paragraph, the Arabic word is level 1
    int n = levels("abc \xd9\x85\xd9\x84\xd9\x81", lv);
    CHECK(n == 7);
    CHECK(lv[0] == 0 && lv[2] == 0 && lv[3] == 0 && lv[4] == 1 && lv[6] == 1);
    // "ملف 2024.pdf": right-to-left paragraph; numbers and Latin are level 2
    n = levels("\xd9\x85\xd9\x84\xd9\x81 2024.pdf", lv);
    CHECK(n == 12);
    CHECK(lv[0] == 1 && lv[2] == 1);   // letters
    CHECK(lv[3] == 1);                 // space between Arabic and a number
    CHECK(lv[4] == 2 && lv[7] == 2);   // 2024
    CHECK(lv[8] == 1);                 // '.' between a number and Latin -> paragraph direction
    CHECK(lv[9] == 2 && lv[11] == 2);  // pdf
    // "file 3.5 MB" stays left-to-right
    n = levels("file 3.5 MB", lv);
    for (int i = 0; i < n; i++) CHECK(lv[i] == 0);
    // bracket pairs (N0): "Report (نسخة).txt" keeps both brackets with the Arabic word
    n = levels("Report (\xd9\x86\xd8\xb3\xd8\xae\xd8\xa9).txt", lv);
    CHECK(n == 17);
    CHECK(lv[7] == 0 && lv[12] == 0);                 // the brackets follow the paragraph (encloses no L, text before is L)
    n = levels("\xd9\x85 (\xd9\x86) x", lv);   // "م (ن) x": RTL paragraph, bracket content is R -> brackets R
    CHECK(lv[2] == 1 && lv[4] == 1);
    n = levels("abc \xd9\x85 (\xd9\x86).txt", lv);  // "abc م (ن).txt": inside is R, text before is R -> R
    CHECK(lv[6] == 1 && lv[8] == 1);
    // trailing spaces take the paragraph level
    n = levels("abc \xd9\x85 ", lv);
    CHECK(lv[n - 1] == 0);
}

static void test_layout_latin_only_fonts(void) {
    // without fonts: Arabic letters are still reversed, drawn one by one with the Latin font
    const TlGlyph *g;
    float w;
    const char *s = "ab \xd9\x85\xd9\x84";   // "ab مل"
    int n = tl_layout(s, (int)strlen(s), false, 0, 0, adv10, NULL, &g, &w);
    CHECK(n == 5 && fabsf(w - 50) < 0.01f);
    CHECK(g[0].id == 'a' && g[1].id == 'b' && g[2].id == ' ');
    CHECK(g[3].id == 0x0644 && g[4].id == 0x0645);   // ل then م: visual order of "مل"
}

static void test_shaping(void) {
    const TlGlyph *g;
    float w;
    // a lone beh vs. two behs: joined forms differ from each other
    int n = tl_layout("\xd8\xa8", 2, false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 1);
    uint32_t iso = n ? g[0].id : 0;
    n = tl_layout("\xd8\xa8\xd8\xa8", 4, false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 2);
    if (n == 2) {
        CHECK(g[0].id != g[1].id);              // final (left) and initial (right) forms
        CHECK(g[0].id != iso && g[1].id != iso);
        CHECK(g[0].cluster == 2 && g[1].cluster == 0);   // right-to-left: the first letter is drawn on the right
        CHECK(g[0].x < g[1].x);
    }
    // lam + alef become one ligature
    n = tl_layout("\xd9\x84\xd8\xa7", 4, false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 1);
    // a medium face is used when asked (falls back to regular if missing)
    n = tl_layout("\xd8\xa8", 2, true, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 1 && w > 0);

    // mixed: "ab مرحبا cd" -> the Arabic word sits between "ab " and " cd"
    const char *mix = "ab \xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 cd";
    n = tl_layout(mix, (int)strlen(mix), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n >= 9);
    if (n >= 9) {
        CHECK(g[0].id == 'a' && g[1].id == 'b' && g[2].id == ' ');
        CHECK(g[3].face == TL_FACE_ARABIC && g[3].rtl);
        CHECK(g[3].cluster > g[n - 4].cluster);   // leftmost Arabic glyph is the last letter
        CHECK(g[n - 2].id == 'c' && g[n - 1].id == 'd');
        float arabicStart = g[3].x, arabicEnd = g[n - 3].x;
        CHECK(arabicStart >= 30 - 0.01f && arabicEnd > arabicStart);
    }

    // brackets are mirrored inside right-to-left text: "(ملف)" reads ( ملف ) on screen
    const char *br = "(\xd9\x85\xd9\x84\xd9\x81)";
    n = tl_layout(br, (int)strlen(br), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 5);
    if (n == 5) {
        CHECK(g[0].face == TL_FACE_LATIN && g[0].id == '(' && g[0].cluster == 7);
        CHECK(g[4].face == TL_FACE_LATIN && g[4].id == ')' && g[4].cluster == 0);
    }

    // caret: in right-to-left text the start is on the right
    const char *word = "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7";
    int len = (int)strlen(word);
    n = tl_layout(word, len, false, 20, 0, adv10, NULL, &g, &w);
    CHECK(fabsf(tl_caret_x(g, n, len, 0, w) - w) < 0.5f);
    CHECK(fabsf(tl_caret_x(g, n, len, len, w)) < 0.5f);
    float mid = tl_caret_x(g, n, len, 4, w);
    CHECK(mid > 0.5f && mid < w - 0.5f);
    // and on the left in Latin text
    n = tl_layout("abc", 3, false, 20, 0, adv10, NULL, &g, &w);
    CHECK(tl_caret_x(g, n, 3, 0, w) == 0 && tl_caret_x(g, n, 3, 3, w) == 30 && tl_caret_x(g, n, 3, 1, w) == 10);
}

int main(int argc, char **argv) {
    test_detect();
    test_levels();
    test_layout_latin_only_fonts();
    if (argc < 2) { printf("usage: test_textlayout NotoSansArabicUI-Regular.ttf\n"); return 2; }
    int len = 0;
    unsigned char *font = read_file(argv[1], &len);
    CHECK(font != NULL);
    if (font) {
        CHECK(tl_set_arabic_fonts(font, len, NULL, 0));
        CHECK(tl_have_arabic_fonts());
        test_shaping();
        tl_shutdown();
        free(font);
    }
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
