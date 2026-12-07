// ADBuddy - system font lookup, see fontfind.h
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE   // popen
#endif
#include "fontfind.h"
#include "platform.h"
#include "external/stb_truetype.h"   // declarations only; compiled in stbtt_impl.c

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

bool fontfind_has_glyph(const unsigned char *data, int len, int index, uint32_t cp) {
    if (!data || len < 12) return false;
    int off = stbtt_GetFontOffsetForIndex(data, index < 0 ? 0 : index);
    if (off < 0 || off >= len) return false;
    stbtt_fontinfo info;
    if (!stbtt_InitFont(&info, data, off)) return false;
    return stbtt_FindGlyphIndex(&info, (int)cp) != 0;
}

static unsigned char *read_whole(const char *path, int *len) {
    FILE *f = plat_fopen(path, "rb");
    if (!f) return NULL;
    unsigned char *d = NULL;
    if (fseek(f, 0, SEEK_END) == 0) {
        long n = ftell(f);
        if (n > 12 && n < (96L << 20) && fseek(f, 0, SEEK_SET) == 0) {
            d = (unsigned char *)malloc((size_t)n);
            if (d && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
            if (d) *len = (int)n;
        }
    }
    fclose(f);
    return d;
}

// Maps the font file read-only. System CJK fonts are 10-20 MB, but only the pages of
// the glyphs actually drawn (plus the tables) are ever read, and those are file-backed
// memory the OS can drop, instead of a private heap copy of the whole file.
static unsigned char *map_whole(const char *path, int *len) {
#ifdef _WIN32
    WCHAR wpath[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024)) return NULL;
    HANDLE f = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER size;
    unsigned char *d = NULL;
    if (GetFileSizeEx(f, &size) && size.QuadPart > 12 && size.QuadPart < (96LL << 20)) {
        HANDLE m = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL);
        if (m) {
            d = (unsigned char *)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(m);   // the view keeps the mapping alive
        }
        if (d) *len = (int)size.QuadPart;
    }
    CloseHandle(f);
    return d;
#else
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    unsigned char *d = NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 12 && st.st_size < (96L << 20)) {
        void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (p != MAP_FAILED) { d = (unsigned char *)p; *len = (int)st.st_size; }
    }
    close(fd);
    return d;
#endif
}

static void unmap_whole(unsigned char *d, int len) {
#ifdef _WIN32
    (void)len;
    UnmapViewOfFile(d);
#else
    munmap(d, (size_t)len);
#endif
}

void fontfind_release(FontFile *f) {
    if (!f || !f->data) return;
    if (f->mapped) unmap_whole(f->data, f->len);
    else free(f->data);
    f->data = NULL;
    f->len = 0;
}

// Opens `path` and checks it has `cp`; fills *out on success.
static bool try_file(const char *path, int index, uint32_t cp, bool (*skip)(void *, const char *, int), void *user, FontFile *out) {
    if (skip && skip(user, path, index)) return false;
    int len = 0;
    bool mapped = true;
    unsigned char *d = map_whole(path, &len);
    if (!d) { mapped = false; d = read_whole(path, &len); }   // e.g. a file system without mmap
    if (!d) return false;
    if (!fontfind_has_glyph(d, len, index, cp)) {
        FontFile tmp = { d, len, index, mapped, "" };
        fontfind_release(&tmp);
        return false;
    }
    out->data = d;
    out->len = len;
    out->index = index;
    out->mapped = mapped;
    snprintf(out->path, sizeof(out->path), "%s", path);
    return true;
}

typedef enum Script { SC_HAN, SC_HANGUL, SC_INDIC, SC_THAI, SC_ETHIOPIC_TIFINAGH, SC_SYMBOL, SC_OTHER } Script;

static Script script_of(uint32_t c) {
    if ((c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F) || (c >= 0xAC00 && c <= 0xD7AF)) return SC_HANGUL;
    if ((c >= 0x2E80 && c <= 0x2FDF) || (c >= 0x3000 && c <= 0x30FF) || (c >= 0x3190 && c <= 0x9FFF) ||
        (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFFEF) ||
        (c >= 0x20000 && c <= 0x3FFFF)) return SC_HAN;
    if (c >= 0x0900 && c <= 0x0DFF) return SC_INDIC;
    if (c >= 0x0E00 && c <= 0x0EFF) return SC_THAI;
    if ((c >= 0x1780 && c <= 0x17FF) || (c >= 0x19E0 && c <= 0x19FF)) return SC_THAI;   // Khmer: same fonts on Windows
    if ((c >= 0x1200 && c <= 0x139F) || (c >= 0x2D30 && c <= 0x2DDF) || (c >= 0xAB00 && c <= 0xAB2F)) return SC_ETHIOPIC_TIFINAGH;
    if ((c >= 0x2190 && c <= 0x2BFF) || (c >= 0x1F000 && c <= 0x1FAFF)) return SC_SYMBOL;
    return SC_OTHER;
}

typedef enum CjkPref { CJK_SC, CJK_TC, CJK_JA, CJK_KO } CjkPref;
static CjkPref cjk_pref(const char *lang, Script s) {
    if (s == SC_HANGUL) return CJK_KO;
    if (!lang) return CJK_SC;
    if (!strncmp(lang, "ja", 2)) return CJK_JA;
    if (!strncmp(lang, "ko", 2)) return CJK_KO;
    if (!strcmp(lang, "zh-TW") || !strcmp(lang, "zh-HK")) return CJK_TC;
    return CJK_SC;
}

#ifdef _WIN32
bool fontfind_for_char(uint32_t cp, const char *lang, bool (*skip)(void *, const char *, int), void *user, FontFile *out) {
    WCHAR wdir[MAX_PATH];
    char dir[MAX_PATH * 3];
    UINT n = GetWindowsDirectoryW(wdir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH || WideCharToMultiByte(CP_UTF8, 0, wdir, -1, dir, sizeof(dir), NULL, NULL) <= 0)
        snprintf(dir, sizeof(dir), "C:\\Windows");
    static const char *const kSc[] = { "msyh.ttc", "simsun.ttc", "msjh.ttc", "meiryo.ttc", "YuGothR.ttc", "malgun.ttf", NULL };
    static const char *const kTc[] = { "msjh.ttc", "mingliu.ttc", "msyh.ttc", "meiryo.ttc", "malgun.ttf", NULL };
    static const char *const kJa[] = { "meiryo.ttc", "YuGothR.ttc", "msgothic.ttc", "msyh.ttc", "malgun.ttf", NULL };
    static const char *const kKo[] = { "malgun.ttf", "gulim.ttc", "msyh.ttc", "meiryo.ttc", NULL };
    static const char *const kIndic[] = { "Nirmala.ttc", "Nirmala.ttf", "NirmalaUI.ttf", "mangal.ttf", "vrinda.ttf", "latha.ttf",
                                          "gautami.ttf", "tunga.ttf", "kartika.ttf", "shruti.ttf", "raavi.ttf", "kalinga.ttf",
                                          "iskpota.ttf", NULL };
    static const char *const kThai[] = { "LeelawUI.ttf", "leelawad.ttf", "LeelUIsl.ttf", "tahoma.ttf", "KhmerUI.ttf", "daunpenh.ttf", NULL };
    static const char *const kEthi[] = { "ebrima.ttf", "nyala.ttf", NULL };
    static const char *const kSym[] = { "seguisym.ttf", "seguiemj.ttf", "segoeui.ttf", "arial.ttf", NULL };
    static const char *const kAny[] = { "segoeui.ttf", "seguisym.ttf", "Nirmala.ttc", "Nirmala.ttf", "ebrima.ttf", "LeelawUI.ttf",
                                        "gadugi.ttf", "mmrtext.ttf", "himalaya.ttf", "sylfaen.ttf", "monbaiti.ttf", "estre.ttf",
                                        "mvboli.ttf", "seguihis.ttf", "javatext.ttf", "phagspa.ttf", "taile.ttf", "ntailu.ttf",
                                        "msyh.ttc", "malgun.ttf", "arial.ttf", "seguiemj.ttf", NULL };
    Script s = script_of(cp);
    const char *const *lists[3] = { NULL, NULL, kAny };
    switch (s) {
    case SC_HAN: case SC_HANGUL: {
        CjkPref p = cjk_pref(lang, s);
        lists[0] = p == CJK_JA ? kJa : p == CJK_KO ? kKo : p == CJK_TC ? kTc : kSc;
    } break;
    case SC_INDIC: lists[0] = kIndic; break;
    case SC_THAI: lists[0] = kThai; break;
    case SC_ETHIOPIC_TIFINAGH: lists[0] = kEthi; break;
    case SC_SYMBOL: lists[0] = kSym; break;
    default: break;
    }
    char path[MAX_PATH * 3 + 64];
    for (int l = 0; l < 3; l++) {
        if (!lists[l]) continue;
        for (int i = 0; lists[l][i]; i++) {
            snprintf(path, sizeof(path), "%s\\Fonts\\%s", dir, lists[l][i]);
            if (try_file(path, 0, cp, skip, user, out)) return true;
        }
    }
    return false;
}
#else
static bool fc_match(uint32_t cp, const char *lang, bool (*skip)(void *, const char *, int), void *user, FontFile *out) {
    char cmd[256];
    const char *fcLang = NULL;
    Script s = script_of(cp);
    if (s == SC_HAN || s == SC_HANGUL) {
        CjkPref p = cjk_pref(lang, s);
        fcLang = p == CJK_JA ? "ja" : p == CJK_KO ? "ko" : p == CJK_TC ? "zh-tw" : "zh-cn";
    }
    snprintf(cmd, sizeof(cmd), "fc-match -s -f '%%{file}\\t%%{index}\\n' 'sans-serif:charset=%x%s%s' 2>/dev/null",
             (unsigned)cp, fcLang ? ":lang=" : "", fcLang ? fcLang : "");
    FILE *p = popen(cmd, "r");
    if (!p) return false;
    char line[1024];
    bool found = false;
    for (int tries = 0; !found && tries < 6 && fgets(line, sizeof(line), p); tries++) {
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        int index = atoi(tab + 1);
        found = try_file(line, index, cp, skip, user, out);
    }
    pclose(p);
    return found;
}

static int cjk_index(const char *path, CjkPref p) {
    // NotoSansCJK-*.ttc / SourceHanSans-*.ttc: JP, KR, SC, TC, HK
    if (!strstr(path, ".ttc") || (!strstr(path, "CJK") && !strstr(path, "SourceHan"))) return 0;
    return p == CJK_JA ? 0 : p == CJK_KO ? 1 : p == CJK_TC ? 3 : 2;
}

bool fontfind_for_char(uint32_t cp, const char *lang, bool (*skip)(void *, const char *, int), void *user, FontFile *out) {
    static int haveFc = -1;   // fc-match missing: don't run the shell again
    if (haveFc != 0) {
        if (fc_match(cp, lang, skip, user, out)) { haveFc = 1; return true; }
        if (haveFc < 0) {
            FILE *p = popen("command -v fc-match 2>/dev/null", "r");
            char buf[256] = "";
            if (p) { if (!fgets(buf, sizeof(buf), p)) buf[0] = 0; pclose(p); }
            haveFc = buf[0] ? 1 : 0;
            if (haveFc) return false;   // fontconfig knows no font for it
        } else return false;
    }
    Script s = script_of(cp);
    CjkPref pref = cjk_pref(lang, s);
    static const char *const kFiles[] = {
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
        "/usr/share/fonts/wenquanyi/wqy-microhei/wqy-microhei.ttc",
        "/usr/share/fonts/wenquanyi/wqy-zenhei/wqy-zenhei.ttc",
        "/usr/share/fonts/wqy-microhei/wqy-microhei.ttc",
        "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
        "/usr/share/fonts/google-droid/DroidSansFallbackFull.ttf",
        "/usr/share/fonts/truetype/unfonts-core/UnDotum.ttf",
        "/usr/share/fonts/truetype/nanum/NanumGothic.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/freefont/FreeSans.ttf",
        "/usr/share/fonts/gnu-free/FreeSans.ttf",
        NULL };
    for (int i = 0; kFiles[i]; i++)
        if (try_file(kFiles[i], cjk_index(kFiles[i], pref), cp, skip, user, out)) return true;
    // per-script Noto fonts (NotoSansEthiopic-Regular.ttf, ...)
    static const char *const kDirs[] = { "/usr/share/fonts/truetype/noto", "/usr/share/fonts/noto", "/usr/share/fonts/google-noto",
                                         "/usr/share/fonts/google-noto-vf", "/usr/share/fonts/opentype/noto", NULL };
    int tried = 0;
    for (int d = 0; kDirs[d] && tried < 120; d++) {
        DIR *dir = opendir(kDirs[d]);
        if (!dir) continue;
        struct dirent *e;
        while ((e = readdir(dir)) && tried < 120) {
            if (!strstr(e->d_name, "Regular") || strstr(e->d_name, "Serif") || strstr(e->d_name, "Mono")) continue;
            char path[600];
            snprintf(path, sizeof(path), "%s/%s", kDirs[d], e->d_name);
            tried++;
            if (try_file(path, cjk_index(path, pref), cp, skip, user, out)) { closedir(dir); return true; }
        }
        closedir(dir);
    }
    return false;
}
#endif
