// ADBuddy - interface languages, see i18n.h
#include "i18n.h"
#include "lang_embedded.h"
#include "miniz.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// ---------------------------------------------------------------------------
// Languages (keep sorted by code after English; lang/<code>.po must exist)
// ---------------------------------------------------------------------------
typedef struct LangDef { I18nLang info; const unsigned char *po; const size_t *poLen; } LangDef;

#define PO(sym) sym, &sym##_len
static const LangDef kLangs[] = {
    { { "en",    "English",            "English",               false }, NULL, NULL },
    { { "ar",    "العربية",            "Arabic",                true  }, PO(po_ar) },
    { { "bg",    "Български",          "Bulgarian",             false }, PO(po_bg) },
    { { "bn",    "বাংলা",              "Bengali",               false }, PO(po_bn) },
    { { "ca",    "Català",             "Catalan",               false }, PO(po_ca) },
    { { "cs",    "Čeština",            "Czech",                 false }, PO(po_cs) },
    { { "da",    "Dansk",              "Danish",                false }, PO(po_da) },
    { { "de",    "Deutsch",            "German",                false }, PO(po_de) },
    { { "el",    "Ελληνικά",           "Greek",                 false }, PO(po_el) },
    { { "es",    "Español",            "Spanish",               false }, PO(po_es) },
    { { "fa",    "فارسی",              "Persian",               true  }, PO(po_fa) },
    { { "fi",    "Suomi",              "Finnish",               false }, PO(po_fi) },
    { { "fil",   "Filipino",           "Filipino",              false }, PO(po_fil) },
    { { "fr",    "Français",           "French",                false }, PO(po_fr) },
    { { "he",    "עברית",              "Hebrew",                true  }, PO(po_he) },
    { { "hi",    "हिन्दी",               "Hindi",                 false }, PO(po_hi) },
    { { "hr",    "Hrvatski",           "Croatian",              false }, PO(po_hr) },
    { { "hu",    "Magyar",             "Hungarian",             false }, PO(po_hu) },
    { { "id",    "Bahasa Indonesia",   "Indonesian",            false }, PO(po_id) },
    { { "it",    "Italiano",           "Italian",               false }, PO(po_it) },
    { { "ja",    "日本語",             "Japanese",              false }, PO(po_ja) },
    { { "ko",    "한국어",             "Korean",                false }, PO(po_ko) },
    { { "ms",    "Bahasa Melayu",      "Malay",                 false }, PO(po_ms) },
    { { "nb",    "Norsk bokmål",       "Norwegian",             false }, PO(po_nb) },
    { { "nl",    "Nederlands",         "Dutch",                 false }, PO(po_nl) },
    { { "pl",    "Polski",             "Polish",                false }, PO(po_pl) },
    { { "pt-BR", "Português (Brasil)", "Portuguese (Brazil)",   false }, PO(po_pt_BR) },
    { { "pt-PT", "Português (Portugal)", "Portuguese (Portugal)", false }, PO(po_pt_PT) },
    { { "ro",    "Română",             "Romanian",              false }, PO(po_ro) },
    { { "ru",    "Русский",            "Russian",               false }, PO(po_ru) },
    { { "sk",    "Slovenčina",         "Slovak",                false }, PO(po_sk) },
    { { "sv",    "Svenska",            "Swedish",               false }, PO(po_sv) },
    { { "sw",    "Kiswahili",          "Swahili",               false }, PO(po_sw) },
    { { "ta",    "தமிழ்",              "Tamil",                 false }, PO(po_ta) },
    { { "th",    "ไทย",                "Thai",                  false }, PO(po_th) },
    { { "tr",    "Türkçe",             "Turkish",               false }, PO(po_tr) },
    { { "uk",    "Українська",         "Ukrainian",             false }, PO(po_uk) },
    { { "ur",    "اردو",               "Urdu",                  true  }, PO(po_ur) },
    { { "vi",    "Tiếng Việt",         "Vietnamese",            false }, PO(po_vi) },
    { { "zh-CN", "简体中文",           "Chinese (Simplified)",  false }, PO(po_zh_CN) },
    { { "zh-TW", "繁體中文",           "Chinese (Traditional)", false }, PO(po_zh_TW) },
};
#define LANG_COUNT ((int)(sizeof(kLangs) / sizeof(kLangs[0])))

int i18n_count(void) { return LANG_COUNT; }
const I18nLang *i18n_lang(int index) { return index >= 0 && index < LANG_COUNT ? &kLangs[index].info : NULL; }

// The catalogs are embedded gzip-compressed (cmake/EmbedFiles.cmake with COMPRESS,
// CMake >= 3.19; older CMake embeds the plain text). Only the language being switched
// to is inflated, into a temporary buffer that i18n_set frees once it is parsed.
static char *gunzip(const unsigned char *d, size_t n, size_t *outLen) {
    if (n < 18 || d[0] != 0x1F || d[1] != 0x8B || d[2] != 8) return NULL;
    unsigned flags = d[3];
    size_t p = 10;
    if (flags & 4) { if (p + 2 > n) return NULL; p += 2 + (size_t)(d[p] | d[p + 1] << 8); }   // FEXTRA
    for (unsigned bit = 8; bit <= 16; bit <<= 1)                                                  // FNAME, FCOMMENT
        if (flags & bit) { while (p < n && d[p]) p++; p++; }
    if (flags & 2) p += 2;                                                                        // FHCRC
    if (p + 8 > n) return NULL;
    size_t isize = (size_t)d[n - 4] | (size_t)d[n - 3] << 8 | (size_t)d[n - 2] << 16 | (size_t)d[n - 1] << 24;
    size_t got = 0;
    char *out = (char *)tinfl_decompress_mem_to_heap(d + p, n - p - 8, &got, 0);   // raw deflate
    if (!out || got != isize) { free(out); return NULL; }
    *outLen = got;
    return out;
}

char *i18n_po_text(int index, int *len) {
    if (len) *len = 0;
    if (index <= 0 || index >= LANG_COUNT || !kLangs[index].po) return NULL;
    const unsigned char *d = kLangs[index].po;
    size_t n = *kLangs[index].poLen, outLen = 0;
    char *text = NULL;
    if (n >= 2 && d[0] == 0x1F && d[1] == 0x8B) text = gunzip(d, n, &outLen);
    else if ((text = (char *)malloc(n + 1)) != NULL) { memcpy(text, d, n); outLen = n; }
    if (!text || outLen > 0x7FFFFFFF) { free(text); return NULL; }
    if (len) *len = (int)outLen;
    return text;
}

size_t i18n_po_embedded_size(int index) {
    return index > 0 && index < LANG_COUNT && kLangs[index].po ? *kLangs[index].poLen : 0;
}

// ---------------------------------------------------------------------------
// Plural-Forms expressions: the C subset gettext uses (n, numbers, ! * / % + -
// < > <= >= == != && || ?: and parentheses)
// ---------------------------------------------------------------------------
typedef struct PExpr { const char *p; long n; bool err; } PExpr;

static long pe_cond(PExpr *e);
static void pe_ws(PExpr *e) { while (*e->p == ' ' || *e->p == '\t' || *e->p == '\n' || *e->p == '\r') e->p++; }
static bool pe_eat(PExpr *e, const char *tok) {
    pe_ws(e);
    size_t l = strlen(tok);
    if (strncmp(e->p, tok, l) != 0) return false;
    // "<" must not match the start of "<=", "!" not "!=", "=" never stands alone
    if (l == 1 && (tok[0] == '<' || tok[0] == '>' || tok[0] == '!') && e->p[1] == '=') return false;
    e->p += l;
    return true;
}
static long pe_primary(PExpr *e) {
    pe_ws(e);
    if (pe_eat(e, "!")) return !pe_primary(e);
    if (pe_eat(e, "(")) {
        long v = pe_cond(e);
        if (!pe_eat(e, ")")) e->err = true;
        return v;
    }
    if (*e->p == 'n') { e->p++; return e->n; }
    if (isdigit((unsigned char)*e->p)) {
        long v = 0;
        while (isdigit((unsigned char)*e->p)) v = v * 10 + (*e->p++ - '0');
        return v;
    }
    e->err = true;
    return 0;
}
static long pe_mul(PExpr *e) {
    long v = pe_primary(e);
    for (;;) {
        if (pe_eat(e, "*")) v *= pe_primary(e);
        else if (pe_eat(e, "/")) { long d = pe_primary(e); v = d ? v / d : 0; }
        else if (pe_eat(e, "%")) { long d = pe_primary(e); v = d ? v % d : 0; }
        else return v;
    }
}
static long pe_add(PExpr *e) {
    long v = pe_mul(e);
    for (;;) {
        if (pe_eat(e, "+")) v += pe_mul(e);
        else if (pe_eat(e, "-")) v -= pe_mul(e);
        else return v;
    }
}
static long pe_rel(PExpr *e) {
    long v = pe_add(e);
    for (;;) {
        if (pe_eat(e, "<=")) v = v <= pe_add(e);
        else if (pe_eat(e, ">=")) v = v >= pe_add(e);
        else if (pe_eat(e, "<")) v = v < pe_add(e);
        else if (pe_eat(e, ">")) v = v > pe_add(e);
        else return v;
    }
}
static long pe_eq(PExpr *e) {
    long v = pe_rel(e);
    for (;;) {
        if (pe_eat(e, "==")) v = v == pe_rel(e);
        else if (pe_eat(e, "!=")) v = v != pe_rel(e);
        else return v;
    }
}
static long pe_and(PExpr *e) {
    long v = pe_eq(e);
    while (pe_eat(e, "&&")) { long r = pe_eq(e); v = v && r; }
    return v;
}
static long pe_or(PExpr *e) {
    long v = pe_and(e);
    while (pe_eat(e, "||")) { long r = pe_and(e); v = v || r; }
    return v;
}
static long pe_cond(PExpr *e) {
    long c = pe_or(e);
    if (!pe_eat(e, "?")) return c;
    long a = pe_cond(e);
    if (!pe_eat(e, ":")) { e->err = true; return 0; }
    long b = pe_cond(e);
    return c ? a : b;
}

int i18n_eval_plural(const char *expr, long n) {
    if (!expr) return -1;
    PExpr e = { expr, n < 0 ? -n : n, false };
    long v = pe_cond(&e);
    pe_ws(&e);
    if (*e.p == ';') e.p++;
    pe_ws(&e);
    if (e.err || *e.p) return -1;
    return (int)v;
}

// ---------------------------------------------------------------------------
// Catalogs
// ---------------------------------------------------------------------------
typedef struct PoEntry {
    const char *key;      // "context\004msgid" or "msgid"
    const char *msgid, *context, *plural;
    const char *str;      // the msgstr forms, NUL separated
    int         forms;
    uint32_t    hash;
} PoEntry;

struct I18nCatalog {
    char    *mem;         // every string of the catalog
    size_t   memLen, memCap;
    PoEntry *entries;
    int      count, cap;
    int     *table;       // open addressing: entry index + 1, 0 = empty
    int      tableSize;   // power of two
    int      nplurals;
    char     plural[256]; // Plural-Forms expression
};

static uint32_t hash_key(const char *context, const char *msgid) {
    uint32_t h = 2166136261u;
    if (context) {
        for (const unsigned char *p = (const unsigned char *)context; *p; p++) h = (h ^ *p) * 16777619u;
        h = (h ^ 4u) * 16777619u;
    }
    for (const unsigned char *p = (const unsigned char *)msgid; *p; p++) h = (h ^ *p) * 16777619u;
    return h;
}

// Parser state: one entry being collected.
typedef struct PoBuild {
    char  *buf[4];        // msgctxt, msgid, msgid_plural, msgstr (forms joined by NUL)
    size_t len[4], cap[4];
    int    forms;
    bool   fuzzy, have;
} PoBuild;

enum { F_CTX, F_ID, F_PLURAL, F_STR };

static bool pb_put(PoBuild *b, int f, const char *s, size_t n) {
    if (b->len[f] + n + 1 > b->cap[f]) {
        size_t cap = (b->len[f] + n + 1) * 2;
        char *p = (char *)realloc(b->buf[f], cap);
        if (!p) return false;
        b->buf[f] = p;
        b->cap[f] = cap;
    }
    memcpy(b->buf[f] + b->len[f], s, n);
    b->len[f] += n;
    b->buf[f][b->len[f]] = 0;
    return true;
}

static char *cat_store(I18nCatalog *c, const char *s, size_t n) {
    // strings are referenced by offset until parsing ends (mem may move)
    if (c->memLen + n + 1 > c->memCap) {
        size_t cap = c->memCap ? c->memCap * 2 : 65536;
        while (cap < c->memLen + n + 1) cap *= 2;
        char *m = (char *)realloc(c->mem, cap);
        if (!m) return NULL;
        c->mem = m;
        c->memCap = cap;
    }
    char *at = c->mem + c->memLen;
    memcpy(at, s, n);
    at[n] = 0;
    c->memLen += n + 1;
    return (char *)(uintptr_t)(at - c->mem + 1);   // offset + 1 (0 stays "none")
}

static void parse_header(I18nCatalog *c, const char *hdr) {
    const char *pf = strstr(hdr, "Plural-Forms:");
    if (!pf) return;
    const char *np = strstr(pf, "nplurals=");
    const char *pl = strstr(pf, "plural=");
    if (np) c->nplurals = atoi(np + 9);
    if (pl) {
        pl += 7;
        size_t n = 0;
        while (pl[n] && pl[n] != ';' && pl[n] != '\n' && n + 1 < sizeof(c->plural)) n++;
        memcpy(c->plural, pl, n);
        c->plural[n] = 0;
    }
}

static bool pb_finish(I18nCatalog *c, PoBuild *b) {
    if (!b->have) return true;
    bool keep = !b->fuzzy && b->buf[F_ID] && b->buf[F_STR];
    if (keep && b->len[F_ID] == 0 && !b->buf[F_CTX]) { parse_header(c, b->buf[F_STR]); keep = false; }
    if (keep) {
        // an entry with no translated form is left out (English is used)
        bool any = false;
        const char *s = b->buf[F_STR];
        for (int f = 0, o = 0; f < b->forms; f++) { if (s[o]) any = true; o += (int)strlen(s + o) + 1; }
        keep = any;
    }
    if (keep) {
        if (c->count == c->cap) {
            int cap = c->cap ? c->cap * 2 : 256;
            PoEntry *e = (PoEntry *)realloc(c->entries, sizeof(PoEntry) * (size_t)cap);
            if (!e) return false;
            c->entries = e;
            c->cap = cap;
        }
        PoEntry *e = &c->entries[c->count];
        memset(e, 0, sizeof(*e));
        e->context = b->buf[F_CTX] ? cat_store(c, b->buf[F_CTX], b->len[F_CTX]) : NULL;
        e->msgid = cat_store(c, b->buf[F_ID], b->len[F_ID]);
        e->plural = b->buf[F_PLURAL] ? cat_store(c, b->buf[F_PLURAL], b->len[F_PLURAL]) : NULL;
        e->str = cat_store(c, b->buf[F_STR], b->len[F_STR]);
        e->forms = b->forms;
        if (!e->msgid || !e->str) return false;
        c->count++;
    }
    for (int f = 0; f < 4; f++) { b->len[f] = 0; if (b->buf[f]) { free(b->buf[f]); b->buf[f] = NULL; b->cap[f] = 0; } }
    b->forms = 0;
    b->fuzzy = b->have = false;
    return true;
}

// Reads a quoted string at p (after spaces); appends its unescaped text to field f.
static const char *read_quoted(PoBuild *b, int f, const char *p, const char *end, bool *ok) {
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p >= end || *p != '"') { *ok = false; return p; }
    p++;
    char tmp[256];
    size_t t = 0;
    while (p < end && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && p < end) {
            char e = *p++;
            switch (e) {
            case 'n': ch = '\n'; break;
            case 't': ch = '\t'; break;
            case 'r': ch = '\r'; break;
            case 'a': ch = '\a'; break;
            case '"': ch = '"'; break;
            case '\\': ch = '\\'; break;
            default:
                if (e >= '0' && e <= '7') {
                    int v = e - '0';
                    for (int k = 0; k < 2 && p < end && *p >= '0' && *p <= '7'; k++) v = v * 8 + (*p++ - '0');
                    ch = (char)v;
                } else ch = e;
            }
        }
        tmp[t++] = ch;
        if (t == sizeof(tmp)) { if (!pb_put(b, f, tmp, t)) { *ok = false; return p; } t = 0; }
    }
    if (p >= end) { *ok = false; return p; }
    if (!pb_put(b, f, tmp, t)) *ok = false;
    if (!b->buf[f] && !pb_put(b, f, "", 0)) *ok = false;   // "" still creates the field
    return p + 1;
}

I18nCatalog *i18n_parse(const char *data, int len, char *err, int errCap) {
    I18nCatalog *c = (I18nCatalog *)calloc(1, sizeof(I18nCatalog));
    if (!c) return NULL;
    c->nplurals = 2;
    snprintf(c->plural, sizeof(c->plural), "n != 1");
    PoBuild b;
    memset(&b, 0, sizeof(b));
    int field = -1, lineNo = 0;
    bool ok = true, lastWasStr = false;
    const char *p = data, *end = data + len;
    if (len >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    while (ok && p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        if (!eol) eol = end;
        lineNo++;
        const char *s = p;
        while (s < eol && (*s == ' ' || *s == '\t' || *s == '\r')) s++;
        const char *e = eol;
        while (e > s && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) e--;
        if (s == e) { /* blank line: entries end at the next keyword */ }
        else if (*s == '#') {
            if (lastWasStr) { ok = pb_finish(c, &b); lastWasStr = false; }
            if (s + 1 < e && s[1] == ',') {
                const char *f = s + 2;
                while (f + 5 <= e) { if (!strncmp(f, "fuzzy", 5)) { b.fuzzy = true; break; } f++; }
            }
        } else if (*s == '"') {
            if (field < 0) ok = false;
            else {
                const char *r = read_quoted(&b, field, s, e, &ok);
                if (ok && r != e) ok = false;
            }
        } else {
            const char *kw = s;
            while (s < e && *s != ' ' && *s != '\t') s++;
            size_t kl = (size_t)(s - kw);
            int f = -1;
            if (kl == 7 && !strncmp(kw, "msgctxt", 7)) f = F_CTX;
            else if (kl == 5 && !strncmp(kw, "msgid", 5)) f = F_ID;
            else if (kl == 12 && !strncmp(kw, "msgid_plural", 12)) f = F_PLURAL;
            else if (kl >= 6 && !strncmp(kw, "msgstr", 6)) f = F_STR;
            if (f < 0) ok = false;
            else {
                if ((f == F_CTX || f == F_ID) && lastWasStr) { ok = pb_finish(c, &b); lastWasStr = false; }
                if (f == F_ID && b.buf[F_ID]) ok = false;   // msgid twice without msgstr
                if (ok && f == F_STR) {
                    int idx = 0;
                    if (kl > 6) {
                        if (kw[6] != '[' || kw[kl - 1] != ']') ok = false;
                        else idx = atoi(kw + 7);
                    }
                    if (ok && idx != b.forms) ok = false;   // forms must come in order
                    if (ok && b.forms > 0 && !pb_put(&b, F_STR, "\0", 1)) ok = false;
                    b.forms++;
                    lastWasStr = true;
                }
                if (ok) {
                    b.have = true;
                    field = f;
                    const char *r = read_quoted(&b, f, s, e, &ok);
                    if (ok && r != e) ok = false;
                }
            }
        }
        p = eol < end ? eol + 1 : end;
    }
    if (ok) ok = pb_finish(c, &b);
    for (int f = 0; f < 4; f++) free(b.buf[f]);
    if (!ok) {
        if (err && errCap > 0) snprintf(err, (size_t)errCap, "syntax error on line %d", lineNo);
        i18n_free(c);
        return NULL;
    }
    // give back the growth slack (strings are still offsets, so mem may move)
    if (c->memLen && c->memLen < c->memCap) {
        char *m = (char *)realloc(c->mem, c->memLen);
        if (m) { c->mem = m; c->memCap = c->memLen; }
    }
    if (c->count && c->count < c->cap) {
        PoEntry *e = (PoEntry *)realloc(c->entries, sizeof(PoEntry) * (size_t)c->count);
        if (e) { c->entries = e; c->cap = c->count; }
    }
    // offsets -> pointers, keys, hash table
    for (int i = 0; i < c->count; i++) {
        PoEntry *e = &c->entries[i];
#define FIX(x) if (x) x = c->mem + ((uintptr_t)(x) - 1)
        FIX(e->context); FIX(e->msgid); FIX(e->plural); FIX(e->str);
#undef FIX
        e->hash = hash_key(e->context, e->msgid);
    }
    c->tableSize = 64;
    while (c->tableSize < c->count * 2) c->tableSize *= 2;
    c->table = (int *)calloc((size_t)c->tableSize, sizeof(int));
    if (!c->table) { i18n_free(c); return NULL; }
    for (int i = 0; i < c->count; i++) {
        uint32_t h = c->entries[i].hash & (uint32_t)(c->tableSize - 1);
        while (c->table[h]) h = (h + 1) & (uint32_t)(c->tableSize - 1);
        c->table[h] = i + 1;
    }
    if (c->nplurals < 1 || c->nplurals > 6 || i18n_eval_plural(c->plural, 1) < 0) {
        if (err && errCap > 0) snprintf(err, (size_t)errCap, "bad Plural-Forms header");
        i18n_free(c);
        return NULL;
    }
    return c;
}

void i18n_free(I18nCatalog *c) {
    if (!c) return;
    free(c->mem);
    free(c->entries);
    free(c->table);
    free(c);
}

static const PoEntry *find(const I18nCatalog *c, const char *context, const char *msgid) {
    if (!c || !c->table || !msgid) return NULL;
    uint32_t hash = hash_key(context, msgid);
    for (uint32_t h = hash & (uint32_t)(c->tableSize - 1);; h = (h + 1) & (uint32_t)(c->tableSize - 1)) {
        int i = c->table[h];
        if (!i) return NULL;
        const PoEntry *e = &c->entries[i - 1];
        if (e->hash == hash && !strcmp(e->msgid, msgid) &&
            ((!context && !e->context) || (context && e->context && !strcmp(context, e->context))))
            return e;
    }
}

static const char *form_of(const PoEntry *e, int form) {
    if (form < 0 || form >= e->forms) return NULL;
    const char *s = e->str;
    for (int f = 0; f < form; f++) s += strlen(s) + 1;
    return s[0] ? s : NULL;
}

const char *i18n_lookup(const I18nCatalog *c, const char *context, const char *msgid, int form) {
    const PoEntry *e = find(c, context, msgid);
    return e ? form_of(e, form) : NULL;
}

int i18n_nplurals(const I18nCatalog *c) { return c ? c->nplurals : 2; }

int i18n_plural_index(const I18nCatalog *c, long n) {
    if (!c) return n == 1 ? 0 : 1;
    int v = i18n_eval_plural(c->plural, n);
    return v < 0 || v >= c->nplurals ? 0 : v;
}

bool i18n_entry(const I18nCatalog *c, int index, const char **context, const char **msgid, const char **msgidPlural, int *forms) {
    if (!c || index < 0 || index >= c->count) return false;
    const PoEntry *e = &c->entries[index];
    if (context) *context = e->context;
    if (msgid) *msgid = e->msgid;
    if (msgidPlural) *msgidPlural = e->plural;
    if (forms) *forms = e->forms;
    return true;
}

// ---------------------------------------------------------------------------
// Current language
// ---------------------------------------------------------------------------
// Only the current language stays in memory. A catalog switched away from is freed
// by i18n_collect after a grace period: strings it returned may still be in use for
// the rest of that frame (Clay draws after the layout pass that switched), and a
// worker thread may be in the middle of a lookup or of copying a message.
#define I18N_GRACE_SECONDS 2.0
static I18nCatalog *g_catalogs[LANG_COUNT];
static bool         g_retiring[LANG_COUNT];
static double       g_retiredAt[LANG_COUNT];
static I18nCatalog *volatile g_cur;
static volatile int g_curIndex;

bool i18n_set(int index) {
    if (index < 0 || index >= LANG_COUNT) return false;
    if (index == 0) { g_cur = NULL; g_curIndex = 0; return true; }
    if (!g_catalogs[index]) {
        char err[128] = "";
        int len = 0;
        char *text = i18n_po_text(index, &len);
        if (!text) snprintf(err, sizeof(err), "embedded data is damaged");
        else g_catalogs[index] = i18n_parse(text, len, err, sizeof(err));
        free(text);   // the catalog keeps its own copies of the strings
        if (!g_catalogs[index]) {
            fprintf(stderr, "[i18n] lang/%s.po: %s\n", kLangs[index].info.code, err);
            return false;
        }
    }
    g_retiring[index] = false;   // switched back before it was freed: keep it
    g_cur = g_catalogs[index];
    g_curIndex = index;
    return true;
}

void i18n_collect(double now) {
    for (int i = 1; i < LANG_COUNT; i++) {
        if (!g_catalogs[i] || i == g_curIndex) { g_retiring[i] = false; continue; }
        if (!g_retiring[i]) { g_retiring[i] = true; g_retiredAt[i] = now; continue; }
        if (now - g_retiredAt[i] >= I18N_GRACE_SECONDS) {
            i18n_free(g_catalogs[i]);
            g_catalogs[i] = NULL;
            g_retiring[i] = false;
        }
    }
}

int i18n_loaded(void) {
    int n = 0;
    for (int i = 1; i < LANG_COUNT; i++) n += g_catalogs[i] != NULL;
    return n;
}

int i18n_current(void) { return g_curIndex; }
const char *i18n_code(void) { return kLangs[g_curIndex].info.code; }
bool i18n_rtl(void) { return kLangs[g_curIndex].info.rtl; }

const char *tr(const char *msgid) {
    const I18nCatalog *c = g_cur;
    const char *s = c ? i18n_lookup(c, NULL, msgid, 0) : NULL;
    return s ? s : msgid;
}

const char *trc(const char *context, const char *msgid) {
    const I18nCatalog *c = g_cur;
    const char *s = c ? i18n_lookup(c, context, msgid, 0) : NULL;
    return s ? s : msgid;
}

const char *trn(const char *one, const char *other, long n) {
    const I18nCatalog *c = g_cur;
    if (c) {
        const char *s = i18n_lookup(c, NULL, one, i18n_plural_index(c, n));
        if (s) return s;
    }
    return n == 1 || n == -1 ? one : other;
}

// ---------------------------------------------------------------------------
// Locale names -> languages
// ---------------------------------------------------------------------------
int i18n_match(const char *locale) {
    if (!locale) return -1;
    // normalise: lower-case language, upper-case region, drop encoding; keep the
    // script and "@modifier" for Chinese / Serbian decisions
    char lang[16] = "", region[16] = "", script[16] = "", mod[16] = "";
    const char *p = locale;
    size_t n = 0;
    while (*p && isalpha((unsigned char)*p) && n + 1 < sizeof(lang)) lang[n++] = (char)tolower((unsigned char)*p++);
    lang[n] = 0;
    if (!lang[0] || !strcmp(lang, "c") || !strcmp(lang, "posix")) return -1;
    while (*p == '_' || *p == '-') {
        p++;
        char part[16];
        n = 0;
        while (*p && isalnum((unsigned char)*p) && n + 1 < sizeof(part)) part[n++] = *p++;
        part[n] = 0;
        if (n == 4) { for (size_t i = 0; i < n; i++) part[i] = (char)tolower((unsigned char)part[i]); memcpy(script, part, n + 1); }
        else if (n == 2 || n == 3) { for (size_t i = 0; i < n; i++) part[i] = (char)toupper((unsigned char)part[i]); if (!region[0]) memcpy(region, part, n + 1); }
    }
    while (*p && *p != '@') p++;
    if (*p == '@') { p++; n = 0; while (*p && n + 1 < sizeof(mod)) mod[n++] = (char)tolower((unsigned char)*p++); mod[n] = 0; }
    (void)mod;

    // aliases and old codes
    if (!strcmp(lang, "iw")) strcpy(lang, "he");
    else if (!strcmp(lang, "in")) strcpy(lang, "id");
    else if (!strcmp(lang, "no") || !strcmp(lang, "nn")) strcpy(lang, "nb");
    else if (!strcmp(lang, "tl")) strcpy(lang, "fil");
    else if (!strcmp(lang, "zsm")) strcpy(lang, "ms");
    else if (!strcmp(lang, "pes") || !strcmp(lang, "prs")) strcpy(lang, "fa");

    char code[24];
    if (!strcmp(lang, "zh")) {
        bool trad = !strcmp(script, "hant") || (!script[0] && (!strcmp(region, "TW") || !strcmp(region, "HK") || !strcmp(region, "MO")));
        snprintf(code, sizeof(code), "%s", trad ? "zh-TW" : "zh-CN");
    } else if (!strcmp(lang, "pt")) {
        bool europe = region[0] && strcmp(region, "BR") != 0;   // Portugal, Angola, Mozambique...
        snprintf(code, sizeof(code), "%s", europe ? "pt-PT" : "pt-BR");
    } else snprintf(code, sizeof(code), "%s", lang);
    for (int i = 0; i < LANG_COUNT; i++)
        if (!strcmp(kLangs[i].info.code, code)) return i;
    return -1;
}

int i18n_system(void) {
#ifdef _WIN32
    typedef BOOL (WINAPI *PrefFn)(DWORD, PULONG, WCHAR *, PULONG);
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    PrefFn fn = k ? (PrefFn)(void *)GetProcAddress(k, "GetUserPreferredUILanguages") : NULL;
    if (fn) {
        ULONG num = 0, size = 0;
        if (fn(8 /* MUI_LANGUAGE_NAME */, &num, NULL, &size) && size > 0 && size < 4096) {
            WCHAR buf[4096];
            if (fn(8, &num, buf, &size)) {
                for (const WCHAR *w = buf; *w; w += wcslen(w) + 1) {
                    char a[64];
                    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, a, sizeof(a), NULL, NULL) > 0) {
                        int m = i18n_match(a);
                        if (m >= 0) return m;
                    }
                }
            }
        }
    }
    WCHAR name[85];
    if (GetUserDefaultLocaleName(name, 85) > 0) {
        char a[96];
        if (WideCharToMultiByte(CP_UTF8, 0, name, -1, a, sizeof(a), NULL, NULL) > 0) {
            int m = i18n_match(a);
            if (m >= 0) return m;
        }
    }
    return 0;
#else
    // GNU LANGUAGE is a ':' separated preference list; it only counts when a locale is set
    const char *all = getenv("LC_ALL"), *msg = getenv("LC_MESSAGES"), *lang = getenv("LANG");
    const char *locale = all && all[0] ? all : msg && msg[0] ? msg : lang;
    const char *list = getenv("LANGUAGE");
    if (list && list[0] && locale && locale[0] && strcmp(locale, "C") != 0 && strcmp(locale, "POSIX") != 0) {
        char item[64];
        for (const char *p = list; *p;) {
            size_t n = strcspn(p, ":");
            if (n > 0 && n < sizeof(item)) {
                memcpy(item, p, n);
                item[n] = 0;
                int m = i18n_match(item);
                if (m >= 0) return m;
            }
            p += n;
            if (*p == ':') p++;
        }
    }
    int m = i18n_match(locale);
    return m >= 0 ? m : 0;
#endif
}
