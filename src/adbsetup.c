// ADBuddy - first-launch setup helper, background part (see adbsetup.h)
#include "adbsetup.h"
#include "util.h"
#include "i18n.h"
#include "miniz.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#if !defined(_WIN32)
#include <sys/utsname.h>
#endif

#if defined(_WIN32)
#define SEP "\\"
#define ADB_EXE "adb.exe"
#define HOST_OS "windows"
#else
#define SEP "/"
#define ADB_EXE "adb"
#define HOST_OS "linux"
#endif

// ---------------------------------------------------------------------------
// Linux package managers
// ---------------------------------------------------------------------------
static const DistroInfo kDistros[DISTRO_COUNT] = {
    { "Ubuntu / Debian / Mint", "sudo apt install adb" },
    { "Fedora",                 "sudo dnf install android-tools" },
    { "Arch / Manjaro",         "sudo pacman -S android-tools" },
    { "openSUSE",               "sudo zypper install android-tools" },
    { "Gentoo",                 "sudo emerge --ask dev-util/android-tools" },
    { "Alpine",                 "doas apk add android-tools" },
};

const DistroInfo *adbsetup_distro(int distro) {
    return distro >= 0 && distro < DISTRO_COUNT ? &kDistros[distro] : NULL;
}

// Value of KEY= in os-release text, without quotes, lower-cased.
static void os_release_value(const char *text, const char *key, char *out, size_t cap) {
    out[0] = 0;
    size_t klen = strlen(key);
    for (const char *line = text; line && *line; ) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > klen && !strncmp(line, key, klen) && line[klen] == '=') {
            const char *v = line + klen + 1;
            size_t vlen = len - klen - 1;
            while (vlen && (v[vlen - 1] == '\r' || v[vlen - 1] == ' ')) vlen--;
            if (vlen >= 2 && (v[0] == '"' || v[0] == '\'') && v[vlen - 1] == v[0]) { v++; vlen -= 2; }
            if (vlen >= cap) vlen = cap - 1;
            for (size_t i = 0; i < vlen; i++) out[i] = (char)tolower((unsigned char)v[i]);
            out[vlen] = 0;
            return;
        }
        line = end ? end + 1 : NULL;
    }
}

static bool has_word(const char *list, const char *word) {
    size_t n = strlen(word);
    for (const char *p = list; (p = strstr(p, word)) != NULL; p += n) {
        bool startOk = p == list || p[-1] == ' ';
        bool endOk = p[n] == 0 || p[n] == ' ';
        if (startOk && endOk) return true;
    }
    return false;
}

int adbsetup_detect_distro(const char *osRelease) {
    if (!osRelease) return DISTRO_UNKNOWN;
    char id[64], like[256];
    os_release_value(osRelease, "ID", id, sizeof(id));
    os_release_value(osRelease, "ID_LIKE", like, sizeof(like));
    static const struct { const char *word; int distro; } map[] = {
        { "debian", DISTRO_DEBIAN }, { "ubuntu", DISTRO_DEBIAN }, { "linuxmint", DISTRO_DEBIAN }, { "pop", DISTRO_DEBIAN },
        { "elementary", DISTRO_DEBIAN }, { "zorin", DISTRO_DEBIAN }, { "kali", DISTRO_DEBIAN }, { "raspbian", DISTRO_DEBIAN },
        { "neon", DISTRO_DEBIAN },
        { "fedora", DISTRO_FEDORA }, { "nobara", DISTRO_FEDORA }, { "ultramarine", DISTRO_FEDORA },
        { "arch", DISTRO_ARCH }, { "manjaro", DISTRO_ARCH }, { "endeavouros", DISTRO_ARCH }, { "garuda", DISTRO_ARCH },
        { "cachyos", DISTRO_ARCH }, { "artix", DISTRO_ARCH },
        { "opensuse", DISTRO_SUSE }, { "opensuse-leap", DISTRO_SUSE }, { "opensuse-tumbleweed", DISTRO_SUSE }, { "suse", DISTRO_SUSE },
        { "gentoo", DISTRO_GENTOO },
        { "alpine", DISTRO_ALPINE },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) if (!strcmp(id, map[i].word)) return map[i].distro;
    if (!strncmp(id, "opensuse", 8)) return DISTRO_SUSE;
    // derivatives: ID_LIKE lists the parents, closest first
    char word[64];
    for (const char *p = like; *p; ) {
        while (*p == ' ') p++;
        size_t n = strcspn(p, " ");
        if (!n) break;
        if (n >= sizeof(word)) n = sizeof(word) - 1;
        memcpy(word, p, n);
        word[n] = 0;
        p += n;
        for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) if (!strcmp(word, map[i].word)) return map[i].distro;
    }
    if (has_word(like, "rhel") || has_word(like, "centos")) return DISTRO_FEDORA;
    return DISTRO_UNKNOWN;
}

int adbsetup_system_distro(void) {
#if defined(_WIN32)
    return DISTRO_UNKNOWN;
#else
    static int cached = -2;
    if (cached != -2) return cached;
    cached = DISTRO_UNKNOWN;
    const char *files[] = { "/etc/os-release", "/usr/lib/os-release" };
    for (int i = 0; i < 2 && cached == DISTRO_UNKNOWN; i++) {
        FILE *f = fopen(files[i], "rb");
        if (!f) continue;
        char buf[4096];
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = 0;
        cached = adbsetup_detect_distro(buf);
    }
    return cached;
#endif
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------
// Text of the first <tag>...</tag> (attributes allowed) between p and end.
static bool xml_text(const char *p, const char *end, const char *tag, char *out, size_t cap) {
    char open[64];
    snprintf(open, sizeof(open), "<%s", tag);
    size_t olen = strlen(open);
    for (const char *s = p; s && s < end; ) {
        s = strstr(s, open);
        if (!s || s >= end) return false;
        char c = s[olen];
        if (c != '>' && c != ' ' && c != '\t' && c != '\n' && c != '\r') { s += olen; continue; }
        const char *gt = strchr(s, '>');
        if (!gt || gt >= end || gt[-1] == '/') return false;
        const char *v = gt + 1;
        const char *close = strstr(v, "</");
        if (!close || close > end) return false;
        while (v < close && isspace((unsigned char)*v)) v++;
        const char *ve = close;
        while (ve > v && isspace((unsigned char)ve[-1])) ve--;
        size_t n = (size_t)(ve - v);
        if (n >= cap) n = cap - 1;
        memcpy(out, v, n);
        out[n] = 0;
        return true;
    }
    return false;
}

static int xml_int(const char *p, const char *end, const char *tag, int def) {
    char buf[32];
    return xml_text(p, end, tag, buf, sizeof(buf)) ? atoi(buf) : def;
}

bool adbsetup_parse_repository(const char *xml, const char *hostOs, PlatformToolsArchive *out) {
    if (!xml || !hostOs || !out) return false;
    memset(out, 0, sizeof(*out));
    bool found = false;
    long best = -1;
    const char *marker = "<remotePackage path=\"platform-tools\"";
    for (const char *pkg = strstr(xml, marker); pkg; pkg = strstr(pkg + 1, marker)) {
        const char *pend = strstr(pkg, "</remotePackage>");
        if (!pend) break;
        // stable channel only (channel-0, or no channel reference at all)
        const char *ch = strstr(pkg, "<channelRef");
        if (ch && ch < pend) {
            const char *ref = strstr(ch, "ref=\"");
            if (!ref || ref > pend || strncmp(ref + 5, "channel-0\"", 10) != 0) continue;
        }
        const char *rev = strstr(pkg, "<revision>");
        const char *revEnd = rev ? strstr(rev, "</revision>") : NULL;
        if (!rev || !revEnd || revEnd > pend) continue;
        char tmp[16];
        if (xml_text(rev, revEnd, "preview", tmp, sizeof(tmp))) continue;
        int major = xml_int(rev, revEnd, "major", -1), minor = xml_int(rev, revEnd, "minor", 0), micro = xml_int(rev, revEnd, "micro", 0);
        if (major < 0) continue;
        long rank = (long)major * 1000000L + (long)minor * 1000L + micro;
        if (rank <= best) continue;
        for (const char *a = strstr(pkg, "<archive>"); a && a < pend; a = strstr(a + 1, "<archive>")) {
            const char *aend = strstr(a, "</archive>");
            if (!aend || aend > pend) break;
            char os[32] = "", arch[32] = "", url[256] = "", sha[64] = "", size[32] = "";
            xml_text(a, aend, "host-os", os, sizeof(os));
            if (strcmp(os, hostOs) != 0) continue;
            if (xml_text(a, aend, "host-arch", arch, sizeof(arch)) && strcmp(arch, "x64") != 0) continue;
            const char *complete = strstr(a, "<complete>");
            const char *cend = complete ? strstr(complete, "</complete>") : NULL;
            if (!complete || !cend || cend > aend) continue;
            if (!xml_text(complete, cend, "url", url, sizeof(url)) || !url[0]) continue;
            xml_text(complete, cend, "checksum", sha, sizeof(sha));
            xml_text(complete, cend, "size", size, sizeof(size));
            if (strlen(sha) != 40) continue;
            bool hex = true;
            for (int i = 0; i < 40; i++) { if (!isxdigit((unsigned char)sha[i])) hex = false; sha[i] = (char)tolower((unsigned char)sha[i]); }
            if (!hex) continue;
            str_copy(out->url, sizeof(out->url), url);
            str_copy(out->sha1, sizeof(out->sha1), sha);
            out->size = strtoull(size, NULL, 10);
            snprintf(out->revision, sizeof(out->revision), "%d.%d.%d", major, minor, micro);
            best = rank;
            found = true;
            break;
        }
    }
    return found;
}

bool adbsetup_parse_version(const char *text, char *version, size_t cap) {
    if (!text || cap == 0) return false;
    // "Android Debug Bridge version 1.0.41\nVersion 36.0.0-13206524\nInstalled as ..."
    const char *best = NULL;
    for (const char *line = text; line && *line; ) {
        if (!strncmp(line, "Version ", 8)) { best = line + 8; break; }
        if (!best && !strncmp(line, "Android Debug Bridge version ", 29)) best = line + 29;
        line = strchr(line, '\n');
        if (line) line++;
    }
    if (!best) return false;
    size_t n = strcspn(best, "\r\n ");
    if (!n) return false;
    if (n >= cap) n = cap - 1;
    memcpy(version, best, n);
    version[n] = 0;
    return true;
}

bool adbsetup_safe_entry(const char *name) {
    static const char prefix[] = "platform-tools/";
    if (!name || strncmp(name, prefix, sizeof(prefix) - 1) != 0) return false;
    const char *rel = name + sizeof(prefix) - 1;
    if (!rel[0]) return false;
    for (const char *p = name; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == '\\' || c == ':') return false;
    }
    // every segment: not empty (no "//"), not "." or ".."
    for (const char *seg = rel; *seg; ) {
        size_t n = strcspn(seg, "/");
        if (n == 0 && seg[0] == '/') return false;
        if ((n == 1 && seg[0] == '.') || (n == 2 && seg[0] == '.' && seg[1] == '.')) return false;
        seg += n;
        if (*seg == '/') seg++;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Locations
// ---------------------------------------------------------------------------
bool adbsetup_can_download(void) {
#if defined(_WIN32)
    return true;
#else
    struct utsname u;
    return uname(&u) == 0 && !strcmp(u.machine, "x86_64");
#endif
}

const char *adbsetup_install_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
#if defined(_WIN32)
    // the portable zip: keep adb with the program, like a hand-made install would
    if (plat_dir_writable(plat_exe_dir())) { str_copy(dir, sizeof(dir), plat_exe_dir()); return dir; }
#endif
    str_copy(dir, sizeof(dir), plat_data_dir());
    return dir;
}

const char *adbsetup_repo_base(void) {
    static char base[512];
    if (base[0]) return base;
    const char *env = getenv("ADBUDDY_SDK_REPO");
    str_copy(base, sizeof(base) - 1, env && env[0] ? env : ADBSETUP_GOOGLE_REPO);
    size_t n = strlen(base);
    if (n && base[n - 1] != '/') { base[n] = '/'; base[n + 1] = 0; }
    return base;
}

// ---------------------------------------------------------------------------
// Worker
// ---------------------------------------------------------------------------
static struct {
    PlatMutex     *mu;
    AdbSetupStatus st;
    bool           busy;
    volatile bool  cancel;
    char           configured[PLAT_PATH_MAX];
} S;

static void ensure_mutex(void) {
    // first use is on the UI thread, before any worker starts
    if (!S.mu) S.mu = plat_mutex_create();
}

static void set_state(int state, const char *error) {
    plat_mutex_lock(S.mu);
    S.st.state = state;
    str_copy(S.st.error, sizeof(S.st.error), error ? error : "");
    plat_mutex_unlock(S.mu);
}

static void set_found(int state, const char *path, const char *version) {
    plat_mutex_lock(S.mu);
    S.st.state = state;
    str_copy(S.st.adbPath, sizeof(S.st.adbPath), path);
    str_copy(S.st.version, sizeof(S.st.version), version);
    S.st.error[0] = 0;
    plat_mutex_unlock(S.mu);
}

static void set_progress(uint64_t done, uint64_t total) {
    plat_mutex_lock(S.mu);
    S.st.done = done;
    S.st.total = total;
    plat_mutex_unlock(S.mu);
}

static bool run_version(const char *adb, char *version, size_t cap, char *err, size_t errCap) {
    const char *args[] = { "version", NULL };
    char out[2048] = "";
    int rc = plat_run_process(adb, args, out, sizeof(out), 10000);
    if (rc == 0 && adbsetup_parse_version(out, version, cap)) return true;
    if (rc == 0) str_copy(version, cap, "?");
    if (rc == 0) return true;
    char first[200];
    str_copy(first, sizeof(first), out);
    first[strcspn(first, "\r\n")] = 0;
    if (rc == -1) snprintf(err, errCap, "%s", _("it could not be started"));
    else if (rc == -2) snprintf(err, errCap, "%s", _("it did not answer"));
    else if (first[0]) snprintf(err, errCap, "%s", first);
    else snprintf(err, errCap, _("exit code %d"), rc);
    return false;
}

static void check_thread(void *arg) {
    (void)arg;
    char path[PLAT_PATH_MAX] = "";
    if (S.configured[0] && plat_exists(S.configured)) str_copy(path, sizeof(path), S.configured);
    else if (!plat_find_adb(path, sizeof(path))) path[0] = 0;
    if (!path[0]) {
        set_state(ADBSETUP_MISSING, NULL);
    } else {
        char version[64], why[256];
        if (run_version(path, version, sizeof(version), why, sizeof(why))) set_found(ADBSETUP_FOUND, path, version);
        else {
            char msg[512 + PLAT_PATH_MAX];
            snprintf(msg, sizeof(msg), _("%s does not work: %s"), path, why);
            set_state(ADBSETUP_MISSING, msg);
        }
    }
    plat_mutex_lock(S.mu);
    S.busy = false;
    plat_mutex_unlock(S.mu);
}

void adbsetup_check(const char *configured) {
    ensure_mutex();
    plat_mutex_lock(S.mu);
    if (S.busy) { plat_mutex_unlock(S.mu); return; }
    S.busy = true;
    S.st.state = ADBSETUP_CHECKING;
    S.st.error[0] = 0;
    str_copy(S.configured, sizeof(S.configured), configured ? configured : "");
    plat_mutex_unlock(S.mu);
    if (!plat_thread_start(check_thread, NULL)) {
        plat_mutex_lock(S.mu);
        S.busy = false;
        S.st.state = ADBSETUP_MISSING;
        plat_mutex_unlock(S.mu);
    }
}

static bool download_progress(void *user, uint64_t done, uint64_t total) {
    (void)user;
    set_progress(done, total);
    return !S.cancel;
}

static char *read_small_file(const char *path, size_t maxBytes) {
    FILE *f = plat_fopen(path, "rb");
    if (!f) return NULL;
    char *buf = (char *)malloc(maxBytes + 1);
    size_t n = buf ? fread(buf, 1, maxBytes, f) : 0;
    fclose(f);
    if (buf) buf[n] = 0;
    return buf;
}

typedef struct UnzipOut { FILE *f; } UnzipOut;
static size_t unzip_write(void *opaque, mz_uint64 ofs, const void *buf, size_t n) {
    (void)ofs;
    if (S.cancel) return 0;
    return fwrite(buf, 1, n, ((UnzipOut *)opaque)->f) == n ? n : 0;
}

// Unpacks the platform-tools/ entries of zipPath into destDir.
static bool unpack(const char *zipPath, const char *destDir, char *err, size_t cap) {
    FILE *zf = plat_fopen(zipPath, "rb");
    if (!zf) { snprintf(err, cap, _("Cannot open %s"), zipPath); return false; }
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_cfile(&zip, zf, 0, 0)) {
        fclose(zf);
        snprintf(err, cap, "%s", _("The download is not a valid zip file"));
        return false;
    }
    bool ok = true;
    mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count && ok; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) { ok = false; snprintf(err, cap, "%s", _("The download is not a valid zip file")); break; }
        char name[512];
        str_copy(name, sizeof(name), st.m_filename);
        size_t len = strlen(name);
        bool isDir = st.m_is_directory || (len && name[len - 1] == '/');
        if (isDir && len) name[len - 1] = 0;
        if (!strcmp(name, "platform-tools")) continue;
        if (!adbsetup_safe_entry(name)) {
            ok = false;
            snprintf(err, cap, _("The download contains an unexpected file: %s"), st.m_filename);
            break;
        }
        char dest[PLAT_PATH_MAX];
        snprintf(dest, sizeof(dest), "%s%s%s", destDir, SEP, name);
#if defined(_WIN32)
        for (char *p = dest; *p; p++) if (*p == '/') *p = '\\';
#endif
        if (isDir) { plat_mkdirs(dest); continue; }
        char parent[PLAT_PATH_MAX];
        str_copy(parent, sizeof(parent), dest);
        char *slash = strrchr(parent, SEP[0]);
        if (slash) { *slash = 0; plat_mkdirs(parent); }
        UnzipOut o = { plat_fopen(dest, "wb") };
        if (!o.f) { ok = false; snprintf(err, cap, _("Cannot write %s"), dest); break; }
        mz_bool done = mz_zip_reader_extract_to_callback(&zip, i, unzip_write, &o, 0);
        bool closed = fclose(o.f) == 0;
        if (!done || !closed) {
            ok = false;
            if (S.cancel) snprintf(err, cap, "%s", _("Cancelled"));
            else snprintf(err, cap, _("Failed to extract %s (%s)"), st.m_filename, mz_zip_get_error_string(mz_zip_get_last_error(&zip)));
            break;
        }
#if !defined(_WIN32)
        // the executables carry Unix permissions; be generous for adb itself either way
        mz_uint32 mode = st.m_external_attr >> 16;
        const char *base = strrchr(name, '/');
        if ((mode & 0111) || (base && !strcmp(base + 1, "adb"))) plat_make_executable(dest);
#endif
        set_progress(i + 1, count);
    }
    mz_zip_reader_end(&zip);
    fclose(zf);
    return ok;
}

static void download_thread(void *arg) {
    (void)arg;
    char err[512] = "";
    const char *base = adbsetup_repo_base();
    char root[PLAT_PATH_MAX], work[PLAT_PATH_MAX], file[PLAT_PATH_MAX], url[1024];
    str_copy(root, sizeof(root), adbsetup_install_dir());
    snprintf(work, sizeof(work), "%s%splatform-tools.download", root, SEP);
    bool ok = false;
    plat_remove_tree(work);
    if (!plat_mkdirs(work)) { snprintf(err, sizeof(err), _("Cannot create the folder %s"), work); goto done; }

    // 1. Google's package index: the newest archive with its size and SHA-1
    PlatformToolsArchive arc;
    bool haveIndex = false;
    snprintf(url, sizeof(url), "%srepository2-3.xml", base);
    snprintf(file, sizeof(file), "%s%srepository.xml", work, SEP);
    set_progress(0, 0);
    if (plat_http_download(url, file, 0, download_progress, NULL, err, sizeof(err))) {
        char *xml = read_small_file(file, 16u << 20);
        haveIndex = xml && adbsetup_parse_repository(xml, HOST_OS, &arc);
        free(xml);
    }
    if (S.cancel) { snprintf(err, sizeof(err), "%s", _("Cancelled")); goto done; }
    err[0] = 0;
    if (haveIndex) {
        if (strstr(arc.url, "://")) str_copy(url, sizeof(url), arc.url);
        else snprintf(url, sizeof(url), "%s%s", base, arc.url);
    } else {
        // no index: the "latest" link Google also publishes (still HTTPS from Google)
        memset(&arc, 0, sizeof(arc));
        snprintf(url, sizeof(url), "%splatform-tools-latest-%s.zip", base, HOST_OS);
    }

    // 2. the archive
    snprintf(file, sizeof(file), "%s%splatform-tools.zip", work, SEP);
    set_progress(0, arc.size);
    if (!plat_http_download(url, file, arc.size, download_progress, NULL, err, sizeof(err))) goto done;
    set_state(ADBSETUP_INSTALLING, NULL);
    set_progress(0, 0);
    if (haveIndex) {
        bool sizeOk = true;
        if (arc.size) {
            bool isDir = false;
            uint64_t size = 0;
            sizeOk = plat_stat(file, &isDir, &size, NULL) && size == arc.size;
        }
        char sha[41];
        if (!sizeOk || !sha1_file_hex(file, sha) || strcmp(sha, arc.sha1) != 0) {
            snprintf(err, sizeof(err), "%s", _("The download is damaged (its checksum does not match Google's). Please try again."));
            goto done;
        }
    }

    // 3. unpack next to the final place, then test the new adb
    char unpacked[PLAT_PATH_MAX], adb[PLAT_PATH_MAX], version[64], why[256];
    snprintf(unpacked, sizeof(unpacked), "%s%sx", work, SEP);
    if (!unpack(file, unpacked, err, sizeof(err))) goto done;
    snprintf(adb, sizeof(adb), "%s%splatform-tools%s%s", unpacked, SEP, SEP, ADB_EXE);
    if (!plat_exists(adb)) { snprintf(err, sizeof(err), "%s", _("The download does not contain adb")); goto done; }
    if (!run_version(adb, version, sizeof(version), why, sizeof(why))) {
        snprintf(err, sizeof(err), _("The downloaded adb does not run on this computer: %s"), why);
        goto done;
    }

    // 4. swap it in: an older copy is moved aside first and removed afterwards
    char from[PLAT_PATH_MAX], dest[PLAT_PATH_MAX], old[PLAT_PATH_MAX];
    snprintf(from, sizeof(from), "%s%splatform-tools", unpacked, SEP);
    snprintf(dest, sizeof(dest), "%s%splatform-tools", root, SEP);
    snprintf(old, sizeof(old), "%s%splatform-tools.old", root, SEP);
    plat_remove_tree(old);
    bool hadOld = plat_exists(dest);
    if (hadOld && !plat_rename(dest, old)) {
        snprintf(err, sizeof(err), _("Cannot replace %s - close programs that use adb from it and try again"), dest);
        goto done;
    }
    if (!plat_rename(from, dest)) {
        if (hadOld) plat_rename(old, dest);
        snprintf(err, sizeof(err), _("Cannot create the folder %s"), dest);
        goto done;
    }
    if (hadOld) plat_remove_tree(old);
    snprintf(adb, sizeof(adb), "%s%s%s", dest, SEP, ADB_EXE);
    set_found(ADBSETUP_INSTALLED, adb, version);
    ok = true;
done:
    plat_remove_tree(work);
    if (!ok && S.cancel) set_state(ADBSETUP_MISSING, NULL);   // the user stopped it: offer the download again
    else if (!ok) set_state(ADBSETUP_FAILED, err[0] ? err : _("The download failed"));
    plat_mutex_lock(S.mu);
    S.busy = false;
    S.cancel = false;
    plat_mutex_unlock(S.mu);
}

void adbsetup_download(void) {
    ensure_mutex();
    plat_mutex_lock(S.mu);
    if (S.busy) { plat_mutex_unlock(S.mu); return; }
    S.busy = true;
    S.cancel = false;
    S.st.state = ADBSETUP_DOWNLOADING;
    S.st.done = S.st.total = 0;
    S.st.error[0] = 0;
    plat_mutex_unlock(S.mu);
    if (!plat_thread_start(download_thread, NULL)) {
        plat_mutex_lock(S.mu);
        S.busy = false;
        S.st.state = ADBSETUP_FAILED;
        str_copy(S.st.error, sizeof(S.st.error), _("The download failed"));
        plat_mutex_unlock(S.mu);
    }
}

void adbsetup_cancel(void) {
    ensure_mutex();
    plat_mutex_lock(S.mu);
    if (S.busy && (S.st.state == ADBSETUP_DOWNLOADING || S.st.state == ADBSETUP_INSTALLING)) S.cancel = true;
    plat_mutex_unlock(S.mu);
}

void adbsetup_get(AdbSetupStatus *out) {
    ensure_mutex();
    plat_mutex_lock(S.mu);
    *out = S.st;
    plat_mutex_unlock(S.mu);
}

bool adbsetup_busy(void) {
    ensure_mutex();
    plat_mutex_lock(S.mu);
    bool b = S.busy;
    plat_mutex_unlock(S.mu);
    return b;
}

void adbsetup_shutdown(void) {
    if (!S.mu) return;
    adbsetup_cancel();
    // the worker notices within ~100 ms (curl / wget poll) or the next network read
    for (int i = 0; i < 30 && adbsetup_busy(); i++) plat_sleep_ms(50);
}
