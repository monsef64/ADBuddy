// Tests for the interface languages: every embedded catalog parses with the
// runtime parser, is complete, has the right number of plural forms and keeps
// printf conversions compatible with the English text (a mismatch would read the
// wrong vararg and could crash); plural rules; locale matching; lookups.
#include "i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks, g_failed;

#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_failed++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// printf conversions of s, e.g. "%d of %d  -  %s" -> "d,d,s," ("%%" skipped).
// Flags, width and precision are ignored; length modifiers are kept ("lld").
static void specs(const char *s, char *out, size_t cap) {
    size_t o = 0;
    out[0] = 0;
    for (const char *p = s; *p; p++) {
        if (*p != '%') continue;
        p++;
        if (*p == '%') continue;
        if (!*p) break;
        while (*p && strchr("-+ #0'", *p)) p++;
        while (*p && ((*p >= '0' && *p <= '9') || *p == '.' || *p == '*')) p++;
        char spec[8];
        size_t n = 0;
        while (*p && strchr("hlLqjzt", *p) && n + 2 < sizeof(spec)) spec[n++] = *p++;
        if (!*p) break;
        spec[n++] = *p;
        spec[n] = 0;
        if (o + n + 2 < cap) { memcpy(out + o, spec, n); o += n; out[o++] = ','; out[o] = 0; }
    }
}

// The specs of s with the first one removed ("d,s," -> "s,").
static const char *drop_first(const char *sp) {
    const char *c = strchr(sp, ',');
    return c ? c + 1 : sp;
}

static void test_catalogs(void) {
    int langs = i18n_count();
    CHECK(langs >= 41, "only %d languages", langs);
    int referenceEntries = -1;
    size_t embedded = 0, text = 0;
    for (int li = 1; li < langs; li++) {
        const I18nLang *L = i18n_lang(li);
        int len = 0;
        char *po = i18n_po_text(li, &len);
        CHECK(po && len > 0, "%s: no embedded catalog (or it does not inflate)", L->code);
        if (!po) continue;
        CHECK(!strncmp(po, "#", 1) || !strncmp(po, "msgid", 5), "%s: not .po text after inflating", L->code);
        size_t stored = i18n_po_embedded_size(li);
#ifdef I18N_EXPECT_COMPRESSED
        CHECK(stored > 0 && stored * 2 < (size_t)len, "%s: stored uncompressed (%zu bytes for %d)", L->code, stored, len);
#endif
        embedded += stored;
        text += (size_t)len;
        char err[256] = "";
        I18nCatalog *c = i18n_parse(po, len, err, sizeof(err));
        free(po);
        CHECK(c != NULL, "%s: does not parse: %s", L->code, err);
        if (!c) continue;
        int np = i18n_nplurals(c);
        CHECK(np >= 1 && np <= 6, "%s: nplurals %d", L->code, np);
        for (long n = 0; n <= 1000; n++) {
            int f = i18n_plural_index(c, n);
            if (f < 0 || f >= np) { CHECK(0, "%s: plural index %d for n=%ld (nplurals %d)", L->code, f, n, np); break; }
        }
        int entries = 0, missing = 0, mismatches = 0;
        const char *ctx, *id, *idp;
        int forms;
        for (int e = 0; i18n_entry(c, e, &ctx, &id, &idp, &forms); e++) {
            if (!id[0]) continue;   // header
            entries++;
            char want[64], wantP[64], got[64];
            specs(id, want, sizeof(want));
            if (idp) {
                specs(idp, wantP, sizeof(wantP));
                CHECK(forms == np, "%s: \"%s\" has %d forms, nplurals is %d", L->code, id, forms, np);
            }
            for (int f = 0; f < (idp ? np : 1); f++) {
                const char *s = i18n_lookup(c, ctx, id, f);
                if (!s) { missing++; continue; }
                specs(s, got, sizeof(got));
                bool ok = !strcmp(got, want) || (idp && !strcmp(got, wantP));
                // a singular form may leave the count out ("one file") but only when
                // nothing follows it, or the next conversion would read the count
                if (!ok && idp && np > 1 && f == 0 && !got[0] && !drop_first(want)[0]) ok = true;
                if (!ok && mismatches++ < 5)
                    CHECK(0, "%s: printf mismatch in \"%s\" form %d: \"%s\" has %s, expected %s", L->code, id, f, s, got, want);
            }
        }
        if (referenceEntries < 0) referenceEntries = entries;
        CHECK(entries == referenceEntries, "%s: %d entries, %s has %d", L->code, entries, i18n_lang(1)->code, referenceEntries);
        CHECK(missing == 0, "%s: %d untranslated", L->code, missing);
        CHECK(mismatches == 0, "%s: %d printf mismatches", L->code, mismatches);
        i18n_free(c);
    }
    CHECK(referenceEntries > 400, "only %d strings", referenceEntries);
    printf("catalogs: %zu KB of text, %zu KB in the executable\n", text / 1024, embedded / 1024);
    CHECK(i18n_po_text(0, NULL) == NULL, "English has no catalog");
}

static int form(const char *code, long n) {
    for (int i = 1; i < i18n_count(); i++) {
        if (strcmp(i18n_lang(i)->code, code)) continue;
        int len = 0;
        char *po = i18n_po_text(i, &len);
        char err[128];
        I18nCatalog *c = po ? i18n_parse(po, len, err, sizeof(err)) : NULL;
        free(po);
        if (!c) return -2;
        int f = i18n_plural_index(c, n);
        i18n_free(c);
        return f;
    }
    return -3;
}

static void test_plurals(void) {
    struct { const char *code; long n; int f; } cases[] = {
        { "fr", 0, 0 }, { "fr", 1, 0 }, { "fr", 2, 1 }, { "de", 0, 1 }, { "de", 1, 0 }, { "de", 7, 1 },
        { "ru", 1, 0 }, { "ru", 2, 1 }, { "ru", 4, 1 }, { "ru", 5, 2 }, { "ru", 11, 2 }, { "ru", 12, 2 }, { "ru", 21, 0 }, { "ru", 22, 1 }, { "ru", 111, 2 },
        { "uk", 21, 0 }, { "hr", 21, 0 }, { "hr", 13, 2 },
        { "pl", 1, 0 }, { "pl", 3, 1 }, { "pl", 5, 2 }, { "pl", 21, 2 }, { "pl", 22, 1 }, { "pl", 112, 2 },
        { "cs", 1, 0 }, { "cs", 4, 1 }, { "cs", 5, 2 }, { "sk", 3, 1 },
        { "ro", 1, 0 }, { "ro", 0, 1 }, { "ro", 19, 1 }, { "ro", 20, 2 }, { "ro", 101, 1 }, { "ro", 120, 2 },
        { "he", 1, 0 }, { "he", 2, 1 }, { "he", 3, 2 },
        { "ar", 0, 0 }, { "ar", 1, 1 }, { "ar", 2, 2 }, { "ar", 3, 3 }, { "ar", 10, 3 }, { "ar", 11, 4 }, { "ar", 99, 4 }, { "ar", 100, 5 }, { "ar", 102, 5 }, { "ar", 103, 3 },
        { "ja", 1, 0 }, { "ja", 5, 0 }, { "zh-CN", 2, 0 }, { "th", 9, 0 },
        { "hi", 1, 0 }, { "hi", 2, 1 }, { "pt-BR", 0, 0 }, { "pt-PT", 0, 1 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int f = form(cases[i].code, cases[i].n);
        CHECK(f == cases[i].f, "%s n=%ld: form %d, expected %d", cases[i].code, cases[i].n, f, cases[i].f);
    }
    CHECK(i18n_eval_plural("n != 1", 1) == 0 && i18n_eval_plural("n != 1", 3) == 1, "n != 1");
    CHECK(i18n_eval_plural("(n%10==1 && n%100!=11) ? 0 : 1", 201) == 0 && i18n_eval_plural("(n%10==1 && n%100!=11) ? 0 : 1", 211) == 1, "parentheses");
    CHECK(i18n_eval_plural("n ==", 1) == -1, "bad expression accepted");
    CHECK(i18n_eval_plural("n > 1 ? 1 : 0 )", 1) == -1, "trailing junk accepted");
}

static const char *matched(const char *locale) {
    int i = i18n_match(locale);
    return i < 0 ? "-" : i18n_lang(i)->code;
}

static void test_match(void) {
    struct { const char *loc, *code; } cases[] = {
        { "fr_FR.UTF-8", "fr" }, { "de-AT", "de" }, { "en_GB", "en" }, { "pt_BR.UTF-8", "pt-BR" }, { "pt_PT", "pt-PT" },
        { "pt", "pt-BR" }, { "pt-AO", "pt-PT" }, { "zh_CN.GB18030", "zh-CN" }, { "zh-Hans", "zh-CN" }, { "zh_TW", "zh-TW" },
        { "zh-Hant-HK", "zh-TW" }, { "zh_HK", "zh-TW" }, { "zh-Hans-HK", "zh-CN" }, { "nb_NO", "nb" }, { "no", "nb" },
        { "iw_IL", "he" }, { "in", "id" }, { "tl_PH", "fil" }, { "fil-PH", "fil" }, { "ar_MA.UTF-8", "ar" },
        { "C", "-" }, { "POSIX", "-" }, { "", "-" }, { "sr@latin", "-" }, { "xx_YY", "-" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        CHECK(!strcmp(matched(cases[i].loc), cases[i].code), "%s -> %s, expected %s", cases[i].loc, matched(cases[i].loc), cases[i].code);
    CHECK(i18n_match(NULL) == -1, "NULL locale");
    int rtl = 0;
    for (int i = 0; i < i18n_count(); i++) rtl += i18n_lang(i)->rtl;
    CHECK(rtl == 4, "%d right-to-left languages", rtl);
    CHECK(i18n_lang(i18n_count()) == NULL && i18n_lang(-1) == NULL, "out of range");
}

static void test_lookup(void) {
    CHECK(i18n_set(0) && i18n_current() == 0 && !i18n_rtl(), "English");
    const char *id = "Rename";
    CHECK(tr(id) == id, "English returns the msgid itself");
    CHECK(!strcmp(trn("%d item", "%d items", 1), "%d item") && !strcmp(trn("%d item", "%d items", 0), "%d items"), "English plurals");

    CHECK(i18n_set(i18n_match("fr")), "set fr");
    CHECK(!strcmp(i18n_code(), "fr") && !i18n_rtl(), "fr current");
    CHECK(strcmp(tr("Rename"), "Rename") != 0, "fr Rename untranslated: %s", tr("Rename"));
    CHECK(!strcmp(tr("no such string, ever"), "no such string, ever"), "fallback to English");
    CHECK(strstr(trn("%d item", "%d items", 1), "%d") != NULL, "fr plural keeps %%d");
    // homonyms told apart by context: the Download folder and the Download verb
    const char *folder = trc("folder", "Download");
    CHECK(folder && strcmp(folder, tr("Download")) != 0, "folder/verb Download not distinct: %s / %s", folder, tr("Download"));

    CHECK(i18n_set(i18n_match("ar")) && i18n_rtl(), "ar is right to left");
    CHECK(i18n_set(i18n_match("ja")) && !i18n_rtl(), "ja");
    CHECK(!i18n_set(-1) && !i18n_set(i18n_count()), "bad index accepted");
    CHECK(!strcmp(i18n_code(), "ja"), "a failed set changed the language");
    i18n_set(0);
}

// Only the current language stays parsed: one switched away from is freed by
// i18n_collect after its grace period, unless it is chosen again first.
static void test_unload(void) {
    int fr = i18n_match("fr"), de = i18n_match("de"), es = i18n_match("es");
    i18n_set(0);
    i18n_collect(1000.0); i18n_collect(1010.0); i18n_collect(1020.0);
    CHECK(i18n_loaded() == 0, "English keeps %d catalogs", i18n_loaded());
    CHECK(i18n_set(fr) && i18n_loaded() == 1, "fr: %d loaded", i18n_loaded());
    i18n_collect(1100.0);
    CHECK(i18n_loaded() == 1, "the current language was freed");
    const char *fromFr = tr("Rename");
    CHECK(i18n_set(de) && i18n_loaded() == 2, "fr + de: %d loaded", i18n_loaded());
    i18n_collect(1100.1);   // fr seen unused: grace period starts
    CHECK(i18n_loaded() == 2 && strlen(fromFr) > 0, "fr freed without a grace period");
    i18n_collect(1101.0);
    CHECK(i18n_loaded() == 2, "fr freed during the grace period");
    i18n_collect(1102.2);
    CHECK(i18n_loaded() == 1, "fr not freed after the grace period: %d loaded", i18n_loaded());
    CHECK(strcmp(tr("Rename"), "Rename") != 0, "de lost its translations");
    // switching back during the grace period keeps the catalog
    CHECK(i18n_set(es), "set es");
    i18n_collect(1200.0);
    CHECK(i18n_set(de) && i18n_loaded() == 2, "de reloaded instead of kept");
    i18n_collect(1201.0);   // es retired now
    i18n_collect(1201.5);
    CHECK(i18n_loaded() == 2, "es freed early");
    i18n_collect(1203.5);
    CHECK(i18n_loaded() == 1 && i18n_current() == de, "es not freed: %d loaded", i18n_loaded());
    // chosen again and left again before i18n_collect ran: a fresh grace period
    CHECK(i18n_set(es), "set es");
    i18n_collect(1250.0);        // de retired at 1250
    i18n_set(de); i18n_set(es);  // both within one frame
    i18n_collect(1252.5);        // de was used this frame: it must not go yet
    CHECK(i18n_loaded() == 2, "de freed right after being used again");
    i18n_collect(1255.0);
    CHECK(i18n_loaded() == 1 && i18n_current() == es, "de not freed later: %d loaded", i18n_loaded());
    CHECK(i18n_set(de), "set de");
    // a freed language loads again when chosen
    CHECK(i18n_set(fr) && strcmp(tr("Rename"), "Rename") != 0, "fr does not load again");
    i18n_set(0);
    i18n_collect(1300.0); i18n_collect(1310.0);
    CHECK(i18n_loaded() == 0, "back to English keeps %d catalogs", i18n_loaded());
}

static void test_parser(void) {
    const char *po =
        "msgid \"\"\n"
        "msgstr \"\"\n"
        "\"Content-Type: text/plain; charset=UTF-8\\n\"\n"
        "\"Plural-Forms: nplurals=3; plural=n==1 ? 0 : n==2 ? 1 : 2;\\n\"\n"
        "\n"
        "# comment\n"
        "#, fuzzy\n"
        "msgid \"Fuzzy\"\n"
        "msgstr \"ignored\"\n"
        "\n"
        "msgid \"Tab\\there \\\"quoted\\\"\"\n"
        "msgstr \"T\\tq \\\"x\\\" \"\n"
        "\"continued\"\n"
        "\n"
        "msgctxt \"verb\"\n"
        "msgid \"Open\"\n"
        "msgstr \"Ouvrir\"\n"
        "\n"
        "msgid \"%d cat\"\n"
        "msgid_plural \"%d cats\"\n"
        "msgstr[0] \"one %d\"\n"
        "msgstr[1] \"two %d\"\n"
        "msgstr[2] \"many %d\"\n"
        "\n"
        "msgid \"Empty\"\n"
        "msgstr \"\"\n";
    char err[128] = "";
    I18nCatalog *c = i18n_parse(po, (int)strlen(po), err, sizeof(err));
    CHECK(c != NULL, "parse: %s", err);
    if (!c) return;
    CHECK(i18n_nplurals(c) == 3, "nplurals %d", i18n_nplurals(c));
    CHECK(i18n_lookup(c, NULL, "Fuzzy", 0) == NULL, "fuzzy entry used");
    const char *t = i18n_lookup(c, NULL, "Tab\there \"quoted\"", 0);
    CHECK(t && !strcmp(t, "T\tq \"x\" continued"), "escapes / continuation: %s", t ? t : "(null)");
    CHECK(i18n_lookup(c, NULL, "Open", 0) == NULL, "context ignored");
    t = i18n_lookup(c, "verb", "Open", 0);
    CHECK(t && !strcmp(t, "Ouvrir"), "context lookup");
    t = i18n_lookup(c, NULL, "%d cat", 2);
    CHECK(t && !strcmp(t, "many %d"), "plural form 2");
    CHECK(i18n_plural_index(c, 2) == 1 && i18n_plural_index(c, 7) == 2, "plural index");
    CHECK(i18n_lookup(c, NULL, "Empty", 0) == NULL, "empty translation used");
    i18n_free(c);

    const char *broken = "msgid \"a\"\nmsgstr \"unterminated\n";
    c = i18n_parse(broken, (int)strlen(broken), err, sizeof(err));
    CHECK(c == NULL && err[0], "broken catalog accepted");
    if (c) i18n_free(c);
}

int main(void) {
    test_parser();
    test_plurals();
    test_match();
    test_catalogs();
    test_lookup();
    test_unload();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
