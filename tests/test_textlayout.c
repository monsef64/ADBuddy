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

// --- several faces ------------------------------------------------------------
static uint32_t g_fallbackAsked[8];
static int g_fallbackCount;
static int fallback_none(void *user, uint32_t cp) {
    (void)user;
    if (g_fallbackCount < 8) g_fallbackAsked[g_fallbackCount] = cp;
    g_fallbackCount++;
    return 0;
}

static bool all_face(const TlGlyph *g, int n, int face) {
    for (int i = 0; i < n; i++) if (g[i].face != face) return false;
    return n > 0;
}

static unsigned char *load_asset(const char *dir, const char *name, int *len) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    unsigned char *d = read_file(path, len);
    if (!d) printf("FAIL cannot read %s\n", path);
    return d;
}

static void test_faces(const char *assets, unsigned char *arabic, int arabicLen) {
    int lHe = 0, lDe = 0, lTh = 0, lCjk = 0;
    unsigned char *he = load_asset(assets, "NotoSansHebrew-Regular.ttf", &lHe);
    unsigned char *de = load_asset(assets, "NotoSansDevanagariUI-Regular.ttf", &lDe);
    unsigned char *th = load_asset(assets, "NotoSansThai-Regular.ttf", &lTh);
    unsigned char *cjk = load_asset(assets, "NotoSansCJK-UI-Subset.otf", &lCjk);
    CHECK(he && de && th && cjk);
    if (!he || !de || !th || !cjk) goto done;

    CHECK(tl_set_arabic_fonts(arabic, arabicLen, NULL, 0));
    int fHe = tl_add_face(he, lHe, 0, NULL, 0, 0, false);
    int fDe = tl_add_face(de, lDe, 0, NULL, 0, 0, false);
    int fTh = tl_add_face(th, lTh, 0, NULL, 0, 0, false);
    int fCjk = tl_add_face(cjk, lCjk, 0, NULL, 0, 0, true);
    CHECK(fHe == 2 && fDe == 3 && fTh == 4 && fCjk == 5 && tl_face_count() == 5);
    CHECK(tl_add_face((const unsigned char *)"not a font", 10, 0, NULL, 0, 0, false) == 0);
    CHECK(tl_face_has(fHe, 0x05D0) && tl_face_has(fDe, 0x0939) && !tl_face_has(fTh, 0x0939) && tl_face_has(fCjk, 0x8BBE));
    tl_set_fallback(fallback_none, NULL);
    g_fallbackCount = 0;

    const TlGlyph *g;
    float w;
    int n;
    // Hebrew: its own face, right to left (the first letter is drawn on the right)
    const char *shalom = "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d";   // שלום
    CHECK(tl_needs_layout(shalom, (int)strlen(shalom)));
    n = tl_layout(shalom, (int)strlen(shalom), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 4 && all_face(g, n, fHe) && g[0].rtl && g[0].cluster == 6 && g[3].cluster == 0 && w > 0);

    // Devanagari: conjuncts and the i-matra reordered before its consonant
    const char *hindi = "\xe0\xa4\xb9\xe0\xa4\xbf\xe0\xa4\xa8\xe0\xa5\x8d\xe0\xa4\xa6\xe0\xa5\x80";   // हिन्दी: 6 codepoints
    n = tl_layout(hindi, (int)strlen(hindi), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n > 0 && n < 6 && all_face(g, n, fDe) && !g[0].rtl);
    CHECK(n > 0 && g[0].cluster == 0);   // the matra glyph comes first but belongs to the first cluster

    // Thai, left to right in its face
    const char *thai = "\xe0\xb8\xa0\xe0\xb8\xb2\xe0\xb8\xa9\xe0\xb8\xb2";   // ภาษา
    n = tl_layout(thai, (int)strlen(thai), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 4 && all_face(g, n, fTh) && !g[0].rtl && g[0].x < g[3].x);

    // CJK from the last-resort face, after the fallback was asked
    const char *zh = "\xe8\xae\xbe\xe7\xbd\xae";   // 设置
    n = tl_layout(zh, (int)strlen(zh), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 2 && all_face(g, n, fCjk));
    CHECK(g_fallbackCount >= 1 && g_fallbackAsked[0] == 0x8BBE);

    // mixed scripts keep their faces and order: "ab שלום 设置"
    const char *mix = "ab \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xe8\xae\xbe\xe7\xbd\xae";
    n = tl_layout(mix, (int)strlen(mix), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 10);
    if (n == 10) {
        CHECK(g[0].face == TL_FACE_LATIN && g[1].face == TL_FACE_LATIN);
        CHECK(all_face(g + 3, 4, fHe) && g[3].cluster == 9);   // leftmost Hebrew glyph = last letter
        CHECK(all_face(g + 8, 2, fCjk) && g[8].x > g[3].x);
    }

    // a character nobody has goes to the fallback once
    g_fallbackCount = 0;
    const char *ugaritic = "\xf0\x90\x8e\x80";   // U+10380
    tl_layout(ugaritic, 4, false, 20, 0, adv10, NULL, &g, &w);
    tl_layout(ugaritic, 4, false, 20, 0, adv10, NULL, &g, &w);
    CHECK(g_fallbackCount == 1 && g_fallbackAsked[0] == 0x10380);

    // usage clock: shaping stamps the faces it used, nothing else
    tl_set_time(100.0);
    tl_layout(shalom, (int)strlen(shalom), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(tl_face_last_used(fHe) == 100.0 && tl_face_last_used(fDe) < 100.0 && tl_face_last_used(fTh) < 100.0);
    tl_set_time(130.0);
    tl_layout(thai, (int)strlen(thai), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(tl_face_last_used(fTh) == 130.0 && tl_face_last_used(fHe) == 100.0);
    CHECK(tl_face_last_used(0) == 0 && tl_face_last_used(99) == 0);

    // dropping an idle face from the middle: the later ones move down one index
    tl_remove_face(fDe);
    CHECK(tl_face_count() == 4);
    n = tl_layout(thai, (int)strlen(thai), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 4 && all_face(g, n, fTh - 1));
    CHECK(tl_face_last_used(fTh - 1) == 130.0 && tl_face_last_used(fHe) == 100.0);
    n = tl_layout(hindi, (int)strlen(hindi), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n > 0 && g[0].face != fDe && g[0].face != fDe - 1);   // nobody draws Devanagari now
    n = tl_layout(zh, (int)strlen(zh), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 2 && all_face(g, n, fCjk - 1));
    tl_remove_face(0); tl_remove_face(99);
    CHECK(tl_face_count() == 4);

    // forgetting faces (another language picked other system fonts)
    tl_truncate_faces(2);
    CHECK(tl_face_count() == 2);
    n = tl_layout(thai, (int)strlen(thai), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n > 0 && g[0].face != fTh);
    n = tl_layout(shalom, (int)strlen(shalom), false, 20, 0, adv10, NULL, &g, &w);
    CHECK(n == 4 && all_face(g, n, fHe));
    tl_set_fallback(NULL, NULL);
    tl_shutdown();
done:
    free(he); free(de); free(th); free(cjk);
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
        // optional: the assets directory, for the other bundled faces
        if (argc >= 3) test_faces(argv[2], font, len);
        free(font);
    }
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
