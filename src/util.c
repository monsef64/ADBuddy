// ADBuddy - small string / path helpers
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#include "util.h"
#include "platform.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <time.h>

void str_copy(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    if (!src) { dst[0] = 0; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memmove(dst, src, n);
    dst[n] = 0;
}

bool str_ends_with_ci(const char *s, const char *suffix) {
    size_t ls = strlen(s), lx = strlen(suffix);
    if (lx > ls) return false;
    return str_cmp_ci(s + ls - lx, suffix) == 0;
}

bool str_starts_with(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

int str_cmp_ci(const char *a, const char *b) {
    for (;; a++, b++) {
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb || !ca) return ca - cb;
    }
}

// Natural order compare ("file2" < "file10"), case-insensitive.
int str_cmp_natural_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            const char *sa = a, *sb = b;
            while (isdigit((unsigned char)*a)) a++;
            while (isdigit((unsigned char)*b)) b++;
            size_t la = (size_t)(a - sa), lb = (size_t)(b - sb);
            if (la != lb) return la < lb ? -1 : 1;
            int c = strncmp(sa, sb, la);
            if (c) return c;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++; b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

void str_trim(char *s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == '\t')) s[--n] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') i++;
    if (i) memmove(s, s + i, n - i + 1);
}

char *strtok_r_compat(char *str, const char *delim, char **save) {
    char *s = str ? str : *save;
    if (!s) return NULL;
    s += strspn(s, delim);
    if (!*s) { *save = s; return NULL; }
    char *end = s + strcspn(s, delim);
    if (*end) { *end = 0; *save = end + 1; }
    else *save = end;
    return s;
}

void path_join_local(char *dst, size_t cap, const char *dir, const char *name) {
#if defined(_WIN32)
    if (!dir[0]) {
        // Virtual "This PC" root: name is a drive like "C:"
        snprintf(dst, cap, "%s\\", name);
        return;
    }
#endif
    size_t n = strlen(dir);
    bool sep = n > 0 && (dir[n - 1] == '/' || dir[n - 1] == '\\');
    char tmp[PLAT_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s%s%s", dir, sep ? "" : PLAT_SEP_STR, name);
    str_copy(dst, cap, tmp);
}

bool path_parent_local(char *dst, size_t cap, const char *path) {
    char tmp[PLAT_PATH_MAX];
    str_copy(tmp, sizeof(tmp), path);
    size_t n = strlen(tmp);
#if defined(_WIN32)
    // "C:\" or "C:" -> virtual root ""
    if ((n == 3 && tmp[1] == ':' && (tmp[2] == '\\' || tmp[2] == '/')) || (n == 2 && tmp[1] == ':')) {
        str_copy(dst, cap, "");
        return true;
    }
    if (n == 0) return false;
    while (n > 1 && (tmp[n - 1] == '\\' || tmp[n - 1] == '/')) tmp[--n] = 0;
    char *s1 = strrchr(tmp, '\\'), *s2 = strrchr(tmp, '/');
    char *s = s1 > s2 ? s1 : s2;
    if (!s) { str_copy(dst, cap, ""); return true; }
    if (s == tmp + 2 && tmp[1] == ':') s[1] = 0;   // keep "C:\"
    else *s = 0;
    str_copy(dst, cap, tmp);
    return true;
#else
    if (n <= 1) return false;
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    char *s = strrchr(tmp, '/');
    if (!s) return false;
    if (s == tmp) tmp[1] = 0; else *s = 0;
    str_copy(dst, cap, tmp);
    return true;
#endif
}

void path_join_remote(char *dst, size_t cap, const char *dir, const char *name) {
    size_t n = strlen(dir);
    char tmp[PLAT_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s%s%s", dir, (n > 0 && dir[n - 1] == '/') ? "" : "/", name);
    str_copy(dst, cap, tmp);
}

bool path_parent_remote(char *dst, size_t cap, const char *path) {
    char tmp[PLAT_PATH_MAX];
    str_copy(tmp, sizeof(tmp), path);
    size_t n = strlen(tmp);
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    if (n <= 1) return false;
    char *s = strrchr(tmp, '/');
    if (!s) return false;
    if (s == tmp) tmp[1] = 0; else *s = 0;
    str_copy(dst, cap, tmp);
    return true;
}

const char *path_basename(const char *path) {
    const char *a = strrchr(path, '/');
    const char *b = strrchr(path, '\\');
    const char *s = a > b ? a : b;
    return s ? s + 1 : path;
}

void path_ext_lower(const char *path, char *buf, size_t cap) {
    const char *base = path_basename(path);
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) { if (cap) buf[0] = 0; return; }
    size_t i = 0;
    for (; dot[i] && i + 1 < cap; i++) buf[i] = (char)tolower((unsigned char)dot[i]);
    buf[i] = 0;
}

bool path_is_inside(const char *path, const char *dir) {
    size_t n = strlen(dir);
    if (!n) return false;
#if defined(_WIN32)
    if (_strnicmp(path, dir, n) != 0) return false;
#else
    if (strncmp(path, dir, n) != 0) return false;
#endif
    return path[n] == 0 || path[n] == '/' || path[n] == '\\';
}

void fmt_size(uint64_t bytes, char *buf, size_t cap) {
    const char *units[] = { "B", _("KB"), _("MB"), _("GB"), _("TB") };
    double v = (double)bytes;
    int u = 0;
    while (v >= 1024.0 && u < 4) { v /= 1024.0; u++; }
    if (u == 0) snprintf(buf, cap, "%llu B", (unsigned long long)bytes);
    else snprintf(buf, cap, v < 10 ? "%.2f %s" : (v < 100 ? "%.1f %s" : "%.0f %s"), v, units[u]);
}

void fmt_speed(double bps, char *buf, size_t cap) {
    char tmp[32];
    fmt_size((uint64_t)(bps < 0 ? 0 : bps), tmp, sizeof(tmp));
    snprintf(buf, cap, "%s/s", tmp);
}

void fmt_time(int64_t t, char *buf, size_t cap) {
    if (t <= 0) { str_copy(buf, cap, ""); return; }
    time_t tt = (time_t)t;
    struct tm tmv;
#if defined(_WIN32)
    if (localtime_s(&tmv, &tt) != 0) { str_copy(buf, cap, ""); return; }
#else
    if (!localtime_r(&tt, &tmv)) { str_copy(buf, cap, ""); return; }
#endif
    strftime(buf, cap, "%Y-%m-%d %H:%M", &tmv);
}

void shell_quote(char *dst, size_t cap, const char *s) {
    size_t o = 0;
    if (o + 1 < cap) dst[o++] = '\'';
    for (; *s && o + 5 < cap; s++) {
        if (*s == '\'') { memcpy(dst + o, "'\\''", 4); o += 4; }
        else dst[o++] = *s;
    }
    if (o + 1 < cap) dst[o++] = '\'';
    dst[o] = 0;
}

void shell_append_arg(char *dst, size_t cap, const char *s) {
    char q[PLAT_PATH_MAX * 2];
    shell_quote(q, sizeof(q), s);
    size_t n = strlen(dst);
    snprintf(dst + n, cap > n ? cap - n : 0, " %s", q);
}

void path_to_file_uri(char *dst, size_t cap, const char *path) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    const char *prefix = "file://";
#if defined(_WIN32)
    prefix = "file:///";
#endif
    for (const char *p = prefix; *p && o + 1 < cap; p++) dst[o++] = *p;
    for (const unsigned char *p = (const unsigned char *)path; *p && o + 4 < cap; p++) {
        unsigned char c = *p;
        if (c == '\\') c = '/';
        if (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~' || c == ':') dst[o++] = (char)c;
        else { dst[o++] = '%'; dst[o++] = hex[c >> 4]; dst[o++] = hex[c & 15]; }
    }
    dst[o] = 0;
}

int parse_phone_volumes(const char *text, PhoneVolume *out, int max) {
    if (max <= 0) return 0;
    int n = 0;
    memset(&out[0], 0, sizeof(out[0]));
    str_copy(out[0].path, sizeof(out[0].path), "/sdcard");
    str_copy(out[0].label, sizeof(out[0].label), _("Internal storage"));
    out[0].kind = VOL_INTERNAL;
    n = 1;
    char internalMount[256] = { 0 };
    bool inSm = false, sawData = false;
    const char *p = text ? text : "";
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        p += len + (eol ? 1 : 0);
        str_trim(line);
        if (!line[0]) continue;
        if (!strcmp(line, "__SM__")) { inSm = true; continue; }
        char *tok[16];
        int nt = 0;
        char *save = NULL;
        for (char *t = strtok_r_compat(line, " \t", &save); t && nt < 16; t = strtok_r_compat(NULL, " \t", &save)) tok[nt++] = t;
        if (inSm) {
            // "public:179,65 mounted 3A21-1F0B"
            if (nt < 3 || strncmp(tok[0], "public:", 7) != 0) continue;
            int major = atoi(tok[0] + 7);
            for (int i = 1; i < n; i++) {
                if (strcmp(path_basename(out[i].path), tok[nt - 1]) != 0) continue;
                out[i].kind = major == 8 ? VOL_USB : VOL_SDCARD;
            }
            continue;
        }
        if (nt < 6 || !strcmp(tok[0], "Filesystem")) continue;
        const char *mount = tok[nt - 1];
        uint64_t total = strtoull(tok[nt - 5], NULL, 10) * 1024ull, avail = strtoull(tok[nt - 3], NULL, 10) * 1024ull;
        if (!sawData) {   // the first row is the file system holding /sdcard
            sawData = true;
            str_copy(internalMount, sizeof(internalMount), mount);
            out[0].total = total;
            out[0].avail = avail;
            continue;
        }
        if (!strcmp(mount, internalMount) || strncmp(mount, "/storage/", 9) != 0) continue;
        const char *vol = mount + 9;
        if (!vol[0] || strchr(vol, '/') || !strcmp(vol, "emulated") || !strcmp(vol, "self")) continue;
        bool dup = false;
        for (int i = 1; i < n; i++) if (!strcmp(out[i].path, mount)) dup = true;
        if (dup || n >= max) continue;
        PhoneVolume *v = &out[n++];
        memset(v, 0, sizeof(*v));
        str_copy(v->path, sizeof(v->path), mount);
        v->kind = VOL_SDCARD;
        v->total = total;
        v->avail = avail;
    }
    // labels: "SD card", "USB drive", numbered when there are several
    for (int i = 1; i < n; i++) {
        int same = 0, idx = 0;
        for (int j = 1; j < n; j++) if (out[j].kind == out[i].kind) { same++; if (j <= i) idx++; }
        const char *base = out[i].kind == VOL_USB ? _("USB drive") : _("SD card");
        if (same > 1) snprintf(out[i].label, sizeof(out[i].label), "%s %d", base, idx);
        else str_copy(out[i].label, sizeof(out[i].label), base);
    }
    return n;
}

void name_numbered(const char *name, bool isDir, int n, char *out, size_t cap) {
    size_t len = strlen(name), stemLen = len;
    if (!isDir) {
        const char *dot = strrchr(name, '.');
        if (dot && dot != name) stemLen = (size_t)(dot - name);
    }
    // strip a trailing " (k)" from the stem
    size_t s = stemLen;
    if (s >= 4 && name[s - 1] == ')') {
        size_t k = s - 2;
        while (k > 0 && name[k] >= '0' && name[k] <= '9') k--;
        if (k + 1 < s - 1 && name[k] == '(' && k >= 1 && name[k - 1] == ' ') s = k - 1;
    }
    if (s == 0) s = stemLen;   // the whole stem was a counter: keep it
    snprintf(out, cap, "%.*s (%d)%s", (int)s, name, n, name + stemLen);
}

bool is_valid_filename(const char *name) {
    if (!name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return false;
    for (const char *p = name; *p; p++) {
        if (*p == '/' || *p == '\\' || *p == 0) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// SHA-1 (FIPS 180-4)
// ---------------------------------------------------------------------------
#define SHA1_ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void sha1_block(Sha1 *c, const unsigned char *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 80; i++) w[i] = SHA1_ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = c->h[0], b = c->h[1], d = c->h[3], e = c->h[4], cc = c->h[2];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & cc) | (~b & d);           k = 0x5A827999u; }
        else if (i < 40) { f = b ^ cc ^ d;                    k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDCu; }
        else             { f = b ^ cc ^ d;                    k = 0xCA62C1D6u; }
        uint32_t t = SHA1_ROL(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = SHA1_ROL(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

void sha1_init(Sha1 *c) {
    static const uint32_t init[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    memcpy(c->h, init, sizeof(init));
    c->len = 0;
    c->used = 0;
}

void sha1_update(Sha1 *c, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    c->len += len;
    while (len) {
        if (c->used == 0 && len >= 64) { sha1_block(c, p); p += 64; len -= 64; continue; }
        size_t n = 64 - c->used;
        if (n > len) n = len;
        memcpy(c->buf + c->used, p, n);
        c->used += n; p += n; len -= n;
        if (c->used == 64) { sha1_block(c, c->buf); c->used = 0; }
    }
}

void sha1_final(Sha1 *c, unsigned char out[20]) {
    uint64_t bits = c->len * 8;
    unsigned char pad = 0x80;
    sha1_update(c, &pad, 1);
    unsigned char zero = 0;
    while (c->used != 56) sha1_update(c, &zero, 1);
    unsigned char lenBytes[8];
    for (int i = 0; i < 8; i++) lenBytes[i] = (unsigned char)(bits >> (56 - 8 * i));
    sha1_update(c, lenBytes, 8);
    for (int i = 0; i < 5; i++) {
        out[i * 4] = (unsigned char)(c->h[i] >> 24); out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8); out[i * 4 + 3] = (unsigned char)c->h[i];
    }
}

bool sha1_file_hex(const char *path, char out[41]) {
    FILE *f = plat_fopen(path, "rb");
    if (!f) return false;
    const size_t cap = 64 * 1024;
    char *buf = (char *)malloc(cap);
    if (!buf) { fclose(f); return false; }
    Sha1 c;
    sha1_init(&c);
    size_t n;
    while ((n = fread(buf, 1, cap, f)) > 0) sha1_update(&c, buf, n);
    bool ok = !ferror(f);
    fclose(f);
    free(buf);
    unsigned char d[20];
    sha1_final(&c, d);
    for (int i = 0; i < 20; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
    return ok;
}
