// ADBuddy - small string / path helpers
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#include "util.h"
#include "platform.h"

#include <string.h>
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
    const char *units[] = { "B", "KB", "MB", "GB", "TB" };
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

bool is_valid_filename(const char *name) {
    if (!name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return false;
    for (const char *p = name; *p; p++) {
        if (*p == '/' || *p == '\\' || *p == 0) return false;
    }
    return true;
}
