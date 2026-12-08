// ADBuddy - parsing the phone's app list. See applist.h.
#include "applist.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

bool applist_valid_package(const char *pkg) {
    if (!pkg || !pkg[0] || strlen(pkg) >= sizeof(((AppEntry *)0)->pkg)) return false;
    for (const char *p = pkg; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '.')) return false;
    }
    return true;
}

static int cmp_pkg(const void *a, const void *b) {
    return strcmp(((const AppEntry *)a)->pkg, ((const AppEntry *)b)->pkg);
}

int applist_find(const AppEntry *items, int count, const char *pkg) {
    int lo = 0, hi = count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(items[mid].pkg, pkg);
        if (c == 0) return mid;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

// "package:NAME" or "package:/path/base.apk=NAME" (the path may contain '=').
// Trailing " versionCode:N" / " uid:N" fields are ignored.
static bool parse_package_line(const char *line, char *pkg, size_t pkgCap, char *apk, size_t apkCap) {
    if (strncmp(line, "package:", 8) != 0) return false;
    const char *s = line + 8;
    const char *end = s + strlen(s);
    const char *sp = strchr(s, ' ');   // package names and APK paths have no spaces... usually
    if (sp && (strstr(sp, " versionCode:") == sp || strstr(sp, " uid:") == sp)) end = sp;
    const char *eq = NULL;
    for (const char *p = s; p < end; p++) if (*p == '=') eq = p;
    const char *name = eq ? eq + 1 : s;
    size_t n = (size_t)(end - name);
    if (n == 0 || n >= pkgCap) return false;
    memcpy(pkg, name, n);
    pkg[n] = 0;
    apk[0] = 0;
    if (eq) {
        size_t an = (size_t)(eq - s);
        if (an >= apkCap) an = apkCap - 1;
        memcpy(apk, s, an);
        apk[an] = 0;
    }
    return applist_valid_package(pkg);
}

int applist_parse_packages(const char *text, AppEntry **out) {
    *out = NULL;
    if (!text) return -1;
    int cap = 256, count = 0, section = 0;   // 0 = all, 1 = system, 2 = disabled
    AppEntry *items = (AppEntry *)malloc(sizeof(AppEntry) * (size_t)cap);
    if (!items) return -1;
    bool sorted = false;
    bool any = false;
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[1024];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        str_trim(line);
        p = nl ? nl + 1 : p + strlen(p);
        if (!strcmp(line, APPLIST_SYSTEM_MARK)) { section = 1; continue; }
        if (!strcmp(line, APPLIST_DISABLED_MARK)) { section = 2; continue; }
        char pkg[192], apk[512];
        if (!parse_package_line(line, pkg, sizeof(pkg), apk, sizeof(apk))) continue;
        any = true;
        if (section == 0) {
            if (count == cap) {
                cap *= 2;
                AppEntry *grown = (AppEntry *)realloc(items, sizeof(AppEntry) * (size_t)cap);
                if (!grown) break;
                items = grown;
            }
            AppEntry *e = &items[count++];
            memset(e, 0, sizeof(*e));
            str_copy(e->pkg, sizeof(e->pkg), pkg);
            str_copy(e->apk, sizeof(e->apk), apk);
            continue;
        }
        if (!sorted) {
            qsort(items, (size_t)count, sizeof(AppEntry), cmp_pkg);
            // drop duplicates (multi-user devices can list a package twice)
            int w = 0;
            for (int i = 0; i < count; i++) if (w == 0 || strcmp(items[w - 1].pkg, items[i].pkg)) items[w++] = items[i];
            count = w;
            sorted = true;
        }
        int i = applist_find(items, count, pkg);
        if (i < 0) continue;
        if (section == 1) items[i].system = true;
        else items[i].disabled = true;
    }
    if (!any) { free(items); return -1; }
    if (!sorted) {
        qsort(items, (size_t)count, sizeof(AppEntry), cmp_pkg);
        int w = 0;
        for (int i = 0; i < count; i++) if (w == 0 || strcmp(items[w - 1].pkg, items[i].pkg)) items[w++] = items[i];
        count = w;
    }
    if (count == 0) { free(items); return 0; }
    *out = items;
    return count;
}

// scrcpy (LogUtils.buildAppListMessage):
//   [server] INFO: List of apps:
//    * Camera                         com.android.camera2
//    - A name of thirty characters or more
//                                     com.example.longname
// '*' = system app, '-' = user app. Names shorter than 30 characters are padded
// to column 30; longer ones put the package on the next line.
// Copies the line starting at p (without '\n' / trailing spaces) into buf; returns the next line or NULL.
static const char *take_line(const char *p, char *buf, size_t cap) {
    const char *nl = strchr(p, '\n');
    size_t len = nl ? (size_t)(nl - p) : strlen(p);
    if (len >= cap) len = cap - 1;
    memcpy(buf, p, len);
    buf[len] = 0;
    while (len && (buf[len - 1] == '\r' || buf[len - 1] == ' ')) buf[--len] = 0;
    return nl ? nl + 1 : NULL;
}

// The second line of a long entry: deep indentation, then only the package.
static const char *continuation_package(const char *line) {
    const char *q = line;
    while (*q == ' ') q++;
    return (q - line >= 20 && applist_valid_package(q)) ? q : NULL;
}

int applist_parse_labels(const char *text, AppLabelFn cb, void *ud) {
    if (!text) return 0;
    const char *start = strstr(text, "List of apps:");
    if (!start) return 0;
    const char *p = strchr(start, '\n');
    if (p) p++;
    int found = 0;
    char line[1024], next[1024];
    while (p && *p) {
        p = take_line(p, line, sizeof(line));
        size_t n = strlen(line);
        if (n == 0) continue;
        if (line[0] != ' ') break;   // the next log message
        if (n < 4 || (line[1] != '*' && line[1] != '-') || line[2] != ' ') continue;
        bool system = line[1] == '*';
        char *rest = line + 3;
        char name[160];
        const char *pkg = NULL;
        const char *after = p ? take_line(p, next, sizeof(next)) : NULL;
        if (p && (pkg = continuation_package(next)) != NULL) {
            str_copy(name, sizeof(name), rest);   // a name of 30 characters or more
            p = after;
        } else {
            // padded to column 30, so at least two spaces before the package
            char *sep = strstr(rest, "  ");
            char *lastSpace = strrchr(rest, ' ');
            if (!sep || !lastSpace || !applist_valid_package(lastSpace + 1)) continue;
            pkg = lastSpace + 1;
            *lastSpace = 0;
            str_copy(name, sizeof(name), rest);
        }
        str_trim(name);
        if (!name[0]) continue;
        cb(pkg, name, system, ud);
        found++;
    }
    return found;
}

const char *applist_display_name(const AppEntry *e) {
    return e->label[0] ? e->label : e->pkg;
}

static bool contains_ci(const char *hay, const char *needle) {
    size_t nl = strlen(needle);
    if (nl == 0) return true;
    for (const char *h = hay; *h; h++) {
        size_t i = 0;
        while (i < nl && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return true;
    }
    return false;
}

bool applist_matches(const AppEntry *e, const char *query) {
    if (!query || !query[0]) return true;
    return contains_ci(e->label, query) || contains_ci(e->pkg, query);
}

static int strcmp_ci(const char *a, const char *b) {
    for (;; a++, b++) {
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb || !ca) return ca - cb;
    }
}

int applist_cmp(const AppEntry *a, const AppEntry *b) {
    // named apps first (people look for those), then the bare packages
    bool na = a->label[0] != 0, nb = b->label[0] != 0;
    if (na != nb) return na ? -1 : 1;
    int c = strcmp_ci(applist_display_name(a), applist_display_name(b));
    return c ? c : strcmp(a->pkg, b->pkg);
}
