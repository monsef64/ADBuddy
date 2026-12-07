// ADBuddy - interface languages.
//
// Every user-visible string is written in English in the source and wrapped in
// _("...") (or _n() for counts, N_() to only mark it). The translations are gettext
// .po files in lang/, embedded in the executable at build time and parsed the first
// time a language is used. A missing or empty translation falls back to English.
//
// Only the current language is kept in memory: the catalogs are stored compressed,
// the chosen one is inflated and parsed, and one switched away from is freed by
// i18n_collect() a couple of seconds later. tr()/trn() may be called from any thread
// (switching only swaps a pointer); copy the result rather than keeping the pointer.
#ifndef ADBUDDY_I18N_H
#define ADBUDDY_I18N_H

#include <stdbool.h>
#include <stddef.h>

#if defined(__GNUC__) || defined(__clang__)
#define I18N_FMT_ARG(i) __attribute__((format_arg(i)))
#else
#define I18N_FMT_ARG(i)
#endif

typedef struct I18nLang {
    const char *code;      // BCP 47 tag: "fr", "pt-BR", "zh-TW"
    const char *native;    // name in the language itself: "Français"
    const char *english;   // English name: "French"
    bool        rtl;       // written right to left (the whole interface is mirrored)
} I18nLang;

int             i18n_count(void);              // number of languages, 0 = English
const I18nLang *i18n_lang(int index);          // NULL when out of range
// Best supported language for a locale name such as "pt_BR.UTF-8", "zh-Hant-TW",
// "nb_NO" or "sr@latin"; -1 when there is none.
int             i18n_match(const char *locale);
// The language the operating system uses (first supported entry of its preferred
// list), 0 (English) when none is supported.
int             i18n_system(void);

// Switches the interface language. False (and no change) for a bad index or a
// catalog that does not parse.
bool            i18n_set(int index);
int             i18n_current(void);
const char     *i18n_code(void);               // code of the current language
bool            i18n_rtl(void);                // the current language is right to left
// Frees the catalogs of languages no longer in use (after a short grace period).
// Call once per frame, after drawing, from the thread that calls i18n_set.
void            i18n_collect(double nowSeconds);
int             i18n_loaded(void);             // parsed catalogs in memory (tests)

// Translations. A returned string stays valid for the current frame and at least
// two seconds after a language switch; store a copy if it must live longer.
const char *tr(const char *msgid) I18N_FMT_ARG(1);
// Plural forms: `one` / `other` are the English singular and plural; the
// language's own plural rule picks the form for n.
const char *trn(const char *one, const char *other, long n) I18N_FMT_ARG(1) I18N_FMT_ARG(2);
// A string whose English text alone is ambiguous ("Open" a file / "Open" state).
const char *trc(const char *context, const char *msgid) I18N_FMT_ARG(2);

#define _(s)          tr(s)
#define _n(s, p, n)   trn(s, p, (long)(n))
#define _c(c, s)      trc(c, s)
#define N_(s)         s

// --- for tests -------------------------------------------------------------
// Parses a .po file held in memory; returns an opaque catalog (NULL on error, with a
// message in err). Lookups on it work like tr()/trn() with that language active.
typedef struct I18nCatalog I18nCatalog;
I18nCatalog *i18n_parse(const char *data, int len, char *err, int errCap);
void         i18n_free(I18nCatalog *c);
// Raw lookup: NULL when the catalog has no (non-empty) translation.
const char  *i18n_lookup(const I18nCatalog *c, const char *context, const char *msgid, int form);
int          i18n_nplurals(const I18nCatalog *c);
// Plural form index for n (evaluates the catalog's Plural-Forms expression).
int          i18n_plural_index(const I18nCatalog *c, long n);
// Iterates the entries: returns false after the last one. *forms is the number of
// msgstr forms (1 for singular entries).
bool         i18n_entry(const I18nCatalog *c, int index, const char **context, const char **msgid,
                        const char **msgidPlural, int *forms);
// The .po text of a language, inflated into a new buffer (free() it); NULL for
// English or damaged data.
char        *i18n_po_text(int index, int *len);
// Bytes the language takes in the executable (compressed when the build could).
size_t       i18n_po_embedded_size(int index);
// Evaluates a Plural-Forms expression ("n != 1", "n%10==1 && n%100!=11 ? 0 : ...");
// -1 when it does not parse.
int          i18n_eval_plural(const char *expr, long n);

#endif
