// ADBuddy - POSIX (Linux) implementation of platform.h
#if !defined(_WIN32)

#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "platform.h"
#include "i18n.h"

#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <signal.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <pwd.h>
#include <limits.h>
#include <sys/statvfs.h>

// ---------------------------------------------------------------------------
// Threads
// ---------------------------------------------------------------------------
struct PlatMutex { pthread_mutex_t m; };
struct PlatCond  { pthread_cond_t c; };

PlatMutex *plat_mutex_create(void) {
    PlatMutex *m = (PlatMutex *)calloc(1, sizeof(*m));
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&m->m, &attr);
    pthread_mutexattr_destroy(&attr);
    return m;
}
void plat_mutex_destroy(PlatMutex *m) { if (m) { pthread_mutex_destroy(&m->m); free(m); } }
void plat_mutex_lock(PlatMutex *m) { pthread_mutex_lock(&m->m); }
void plat_mutex_unlock(PlatMutex *m) { pthread_mutex_unlock(&m->m); }

PlatCond *plat_cond_create(void) {
    PlatCond *c = (PlatCond *)calloc(1, sizeof(*c));
    pthread_cond_init(&c->c, NULL);
    return c;
}
void plat_cond_destroy(PlatCond *c) { if (c) { pthread_cond_destroy(&c->c); free(c); } }
void plat_cond_wait(PlatCond *c, PlatMutex *m, int timeoutMs) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeoutMs / 1000;
    ts.tv_nsec += (long)(timeoutMs % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(&c->c, &m->m, &ts);
}
void plat_cond_broadcast(PlatCond *c) { pthread_cond_broadcast(&c->c); }

typedef struct { PlatThreadFn fn; void *arg; } ThreadStart;
static void *thread_trampoline(void *p) {
    ThreadStart ts = *(ThreadStart *)p;
    free(p);
    ts.fn(ts.arg);
    return NULL;
}
bool plat_thread_start(PlatThreadFn fn, void *arg) {
    ThreadStart *ts = (ThreadStart *)malloc(sizeof(*ts));
    ts->fn = fn; ts->arg = arg;
    pthread_t t;
    if (pthread_create(&t, NULL, thread_trampoline, ts) != 0) { free(ts); return false; }
    pthread_detach(t);
    return true;
}
void plat_sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {}
}
uint64_t plat_time_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}
int64_t plat_unix_time(void) { return (int64_t)time(NULL); }

// ---------------------------------------------------------------------------
// Sockets
// ---------------------------------------------------------------------------
bool plat_net_init(void) {
    signal(SIGPIPE, SIG_IGN);
    return true;
}

PlatSocket plat_tcp_connect(const char *host, int port, int timeoutMs) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char portStr[16];
    snprintf(portStr, sizeof(portStr), "%d", port);
    if (getaddrinfo(host, portStr, &hints, &res) != 0 || !res) return PLAT_INVALID_SOCKET;
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;
        int fl = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            struct pollfd pfd = { fd, POLLOUT, 0 };
            rc = poll(&pfd, 1, timeoutMs) == 1 ? 0 : -1;
            if (rc == 0) {
                int err = 0; socklen_t len = sizeof(err);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
                if (err != 0) rc = -1;
            }
        }
        if (rc == 0) {
            fcntl(fd, F_SETFL, fl);
            int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd < 0 ? PLAT_INVALID_SOCKET : (PlatSocket)fd;
}

void plat_sock_set_timeout(PlatSocket s, int ms) {
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    setsockopt((int)s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt((int)s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

bool plat_sock_send_all(PlatSocket s, const void *data, size_t len) {
    const char *p = (const char *)data;
    while (len > 0) {
        ssize_t n = send((int)s, p, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n; len -= (size_t)n;
    }
    return true;
}

bool plat_sock_recv_all(PlatSocket s, void *data, size_t len) {
    char *p = (char *)data;
    while (len > 0) {
        ssize_t n = recv((int)s, p, len, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n; len -= (size_t)n;
    }
    return true;
}

int plat_sock_recv_some(PlatSocket s, void *data, size_t cap) {
    for (;;) {
        ssize_t n = recv((int)s, data, cap, 0);
        if (n < 0 && errno == EINTR) continue;
        return (int)n;
    }
}

void plat_sock_close(PlatSocket s) { if (s != PLAT_INVALID_SOCKET) close((int)s); }
void plat_sock_shutdown(PlatSocket s) { if (s != PLAT_INVALID_SOCKET) shutdown((int)s, SHUT_RDWR); }
void plat_sock_set_nodelay(PlatSocket s, bool on) {
    int v = on ? 1 : 0;
    if (s != PLAT_INVALID_SOCKET) setsockopt((int)s, IPPROTO_TCP, TCP_NODELAY, &v, sizeof(v));
}

// ---------------------------------------------------------------------------
// Filesystem
// ---------------------------------------------------------------------------
static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    memcpy(d, s, n);
    return d;
}

int plat_list_dir(const char *path, PlatDirEntry **outEntries) {
    *outEntries = NULL;
    if (!path || !path[0]) path = "/";
    DIR *d = opendir(path);
    if (!d) return -1;
    int count = 0, cap = 64;
    PlatDirEntry *arr = (PlatDirEntry *)malloc(sizeof(PlatDirEntry) * (size_t)cap);
    struct dirent *de;
    char full[PLAT_PATH_MAX];
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(full, sizeof(full), "%s%s%s", path, (path[strlen(path) - 1] == '/') ? "" : "/", de->d_name);
        struct stat st, lst;
        bool isLink = false;
        if (lstat(full, &lst) == 0 && S_ISLNK(lst.st_mode)) isLink = true;
        if (stat(full, &st) != 0) {
            if (isLink) st = lst; else continue;
        }
        if (count == cap) {
            cap *= 2;
            arr = (PlatDirEntry *)realloc(arr, sizeof(PlatDirEntry) * (size_t)cap);
        }
        PlatDirEntry *e = &arr[count++];
        e->name = xstrdup(de->d_name);
        e->isDir = S_ISDIR(st.st_mode);
        e->isLink = isLink;
        e->size = e->isDir ? 0 : (uint64_t)st.st_size;
        e->mtime = (int64_t)st.st_mtime;
    }
    closedir(d);
    *outEntries = arr;
    return count;
}

void plat_free_dir_entries(PlatDirEntry *entries, int count) {
    if (!entries) return;
    for (int i = 0; i < count; i++) free(entries[i].name);
    free(entries);
}

bool plat_stat(const char *path, bool *isDir, uint64_t *size, int64_t *mtime) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    if (isDir) *isDir = S_ISDIR(st.st_mode);
    if (size) *size = (uint64_t)st.st_size;
    if (mtime) *mtime = (int64_t)st.st_mtime;
    return true;
}

bool plat_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }

bool plat_mkdir(const char *path) {
    if (mkdir(path, 0755) == 0) return true;
    return errno == EEXIST;
}

bool plat_mkdirs(const char *path) {
    char tmp[PLAT_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return false;
    if (tmp[len - 1] == '/') tmp[len - 1] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (!plat_mkdir(tmp)) return false;
            *p = '/';
        }
    }
    return plat_mkdir(tmp);
}

bool plat_remove_file(const char *path) { return unlink(path) == 0; }

bool plat_remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return true;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *de;
            char full[PLAT_PATH_MAX];
            while ((de = readdir(d)) != NULL) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
                plat_remove_tree(full);
            }
            closedir(d);
        }
        return rmdir(path) == 0;
    }
    return unlink(path) == 0;
}

static bool path_under(const char *path, const char *dir);

// ---------------------------------------------------------------------------
// Trash (https://specifications.freedesktop.org/trash-spec/latest/)
// ---------------------------------------------------------------------------
static bool trash_mkdir(const char *path) {
    return mkdir(path, 0700) == 0 || errno == EEXIST;
}

// <trash>/files and <trash>/info exist (created with mode 0700 when missing).
static bool trash_prepare(const char *trash) {
    char sub[PLAT_PATH_MAX];
    if (!trash_mkdir(trash)) return false;
    snprintf(sub, sizeof(sub), "%s/files", trash);
    if (!trash_mkdir(sub)) return false;
    snprintf(sub, sizeof(sub), "%s/info", trash);
    return trash_mkdir(sub);
}

// Percent-encodes everything except unreserved characters and '/' (the spec
// stores paths like URIs).
static void trash_encode(const char *in, char *out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 4 < cap; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
            *p == '/' || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            out[o++] = (char)*p;
        } else {
            out[o++] = '%';
            out[o++] = hex[*p >> 4];
            out[o++] = hex[*p & 15];
        }
    }
    out[o] = 0;
}

// The mount point holding `path` (walks up while the device stays the same).
static void trash_topdir(const char *path, dev_t dev, char *out, size_t cap) {
    snprintf(out, cap, "%s", path);
    for (;;) {
        char *slash = strrchr(out, '/');
        if (!slash) { snprintf(out, cap, "/"); return; }
        char parent[PLAT_PATH_MAX];
        if (slash == out) snprintf(parent, sizeof(parent), "/");
        else snprintf(parent, sizeof(parent), "%.*s", (int)(slash - out), out);
        struct stat st;
        if (stat(parent, &st) != 0 || st.st_dev != dev) return;
        if (!strcmp(parent, "/")) { snprintf(out, cap, "/"); return; }
        snprintf(out, cap, "%s", parent);
    }
}

// Moves `abs` into `trash`; `stored` is the path written to the .trashinfo file.
static bool trash_move(const char *abs, const char *trash, const char *stored, char *err, size_t cap) {
    if (!trash_prepare(trash)) { snprintf(err, cap, _("cannot create %s: %s"), trash, strerror(errno)); return false; }
    const char *base = strrchr(abs, '/');
    base = base ? base + 1 : abs;
    char name[512], info[PLAT_PATH_MAX], dest[PLAT_PATH_MAX];
    int fd = -1;
    for (int i = 1; i < 10000 && fd < 0; i++) {
        if (i == 1) snprintf(name, sizeof(name), "%s", base);
        else {
            // "photo.jpg" -> "photo.2.jpg"; folders and dot files get the number at the end
            const char *dot = strrchr(base, '.');
            if (dot && dot != base) snprintf(name, sizeof(name), "%.*s.%d%s", (int)(dot - base), base, i, dot);
            else snprintf(name, sizeof(name), "%s.%d", base, i);
        }
        snprintf(info, sizeof(info), "%s/info/%s.trashinfo", trash, name);
        snprintf(dest, sizeof(dest), "%s/files/%s", trash, name);
        struct stat st;
        if (lstat(dest, &st) == 0) continue;
        fd = open(info, O_WRONLY | O_CREAT | O_EXCL, 0600);   // reserves the name atomically
        if (fd < 0 && errno != EEXIST) { snprintf(err, cap, _("cannot write to %s: %s"), trash, strerror(errno)); return false; }
    }
    if (fd < 0) { snprintf(err, cap, "%s", _("too many items with this name in the Trash")); return false; }
    char enc[PLAT_PATH_MAX * 3], when[32], body[PLAT_PATH_MAX * 3 + 96];
    trash_encode(stored, enc, sizeof(enc));
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%S", &tmv);
    int n = snprintf(body, sizeof(body), "[Trash Info]\nPath=%s\nDeletionDate=%s\n", enc, when);
    bool wrote = n > 0 && write(fd, body, (size_t)n) == (ssize_t)n;
    close(fd);
    if (!wrote) { unlink(info); snprintf(err, cap, _("cannot write to %s"), trash); return false; }
    if (rename(abs, dest) != 0) {
        int e = errno;
        unlink(info);
        snprintf(err, cap, "%s", e == EXDEV ? _("it is on another drive") : strerror(e));
        errno = e;
        return false;
    }
    return true;
}

bool plat_trash(const char *path, char *err, size_t cap) {
    char tmp[64];
    if (!err) { err = tmp; cap = sizeof(tmp); }
    err[0] = 0;
    char abs[PLAT_PATH_MAX];
    if (path[0] == '/') snprintf(abs, sizeof(abs), "%s", path);
    else {
        char cwd[PLAT_PATH_MAX];
        if (!getcwd(cwd, sizeof(cwd))) { snprintf(err, cap, "%s", strerror(errno)); return false; }
        snprintf(abs, sizeof(abs), "%s/%s", cwd, path);
    }
    size_t len = strlen(abs);
    while (len > 1 && abs[len - 1] == '/') abs[--len] = 0;
    struct stat st;
    if (lstat(abs, &st) != 0) { snprintf(err, cap, "%s", strerror(errno)); return false; }
    if (!strcmp(abs, "/")) { snprintf(err, cap, "%s", _("cannot move the root folder to the Trash")); return false; }

    // 1. the home trash, when the file is on the same drive
    char home[PLAT_PATH_MAX], trash[PLAT_PATH_MAX];
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0] == '/') snprintf(home, sizeof(home), "%s", xdg);
    else snprintf(home, sizeof(home), "%s/.local/share", plat_home_dir());
    plat_mkdirs(home);
    snprintf(trash, sizeof(trash), "%s/Trash", home);
    if (path_under(trash, abs)) { snprintf(err, cap, "%s", _("it contains the Trash")); return false; }
    if (path_under(abs, trash)) { snprintf(err, cap, "%s", _("it is already in the Trash")); return false; }
    struct stat hs;
    if (stat(home, &hs) == 0 && hs.st_dev == st.st_dev) return trash_move(abs, trash, abs, err, cap);

    // 2. a trash at the top of the file's drive: $top/.Trash/$uid (if the admin made
    //    a sticky .Trash), else $top/.Trash-$uid. Paths in it are relative to $top.
    char top[PLAT_PATH_MAX];
    trash_topdir(abs, st.st_dev, top, sizeof(top));
    const char *rel = abs + strlen(top);
    while (*rel == '/') rel++;
    unsigned uid = (unsigned)getuid();
    char shared[PLAT_PATH_MAX];
    snprintf(shared, sizeof(shared), "%s/.Trash", strcmp(top, "/") ? top : "");
    struct stat ss;
    if (lstat(shared, &ss) == 0 && S_ISDIR(ss.st_mode) && (ss.st_mode & S_ISVTX)) {
        snprintf(trash, sizeof(trash), "%s/%u", shared, uid);
        char e2[256];
        if (trash_move(abs, trash, rel, e2, sizeof(e2))) return true;
    }
    snprintf(trash, sizeof(trash), "%s/.Trash-%u", strcmp(top, "/") ? top : "", uid);
    char e3[256];
    if (trash_move(abs, trash, rel, e3, sizeof(e3))) return true;
    snprintf(err, cap, _("this drive has no Trash (%s)"), e3);
    return false;
}

bool plat_set_mtime(const char *path, int64_t mtime) {
    struct timespec times[2];
    times[0].tv_sec = (time_t)mtime; times[0].tv_nsec = 0;
    times[1].tv_sec = (time_t)mtime; times[1].tv_nsec = 0;
    return utimensat(AT_FDCWD, path, times, 0) == 0;
}

int64_t plat_ftell64(FILE *f) { return (int64_t)ftello(f); }
int plat_fseek64(FILE *f, int64_t off, int whence) { return fseeko(f, (off_t)off, whence); }

const char *plat_home_dir(void) {
    static char home[PLAT_PATH_MAX];
    if (home[0]) return home;
    const char *h = getenv("HOME");
    if (!h || !h[0]) {
        struct passwd *pw = getpwuid(getuid());
        h = pw ? pw->pw_dir : "/";
    }
    snprintf(home, sizeof(home), "%s", h);
    return home;
}

const char *plat_app_temp_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
    const char *t = getenv("TMPDIR");
    if (!t || !t[0]) t = "/tmp";
    snprintf(dir, sizeof(dir), "%s/adbuddy-%d", t, (int)getpid());
    plat_mkdirs(dir);
    return dir;
}

const char *plat_exe_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
    ssize_t n = readlink("/proc/self/exe", dir, sizeof(dir) - 1);
    if (n <= 0) { snprintf(dir, sizeof(dir), "."); return dir; }
    dir[n] = 0;
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) *slash = 0;
    return dir;
}

bool plat_is_root_path(const char *path) { return !path[0] || !strcmp(path, "/"); }

const char *plat_self_exe(void) {
    static char exe[PLAT_PATH_MAX];
    if (exe[0]) return exe;
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) { snprintf(exe, sizeof(exe), "adbuddy"); return exe; }
    exe[n] = 0;
    return exe;
}

// ---------------------------------------------------------------------------
// Drives (mounted file systems)
// ---------------------------------------------------------------------------
// /proc/mounts escapes space, tab, newline and backslash as \ooo octal.
static void unescape_mount_field(char *s) {
    char *w = s;
    for (char *r = s; *r; r++) {
        if (r[0] == '\\' && r[1] >= '0' && r[1] <= '3' && r[2] >= '0' && r[2] <= '7' && r[3] >= '0' && r[3] <= '7') {
            *w++ = (char)(((r[1] - '0') << 6) | ((r[2] - '0') << 3) | (r[3] - '0'));
            r += 3;
        } else {
            *w++ = *r;
        }
    }
    *w = 0;
}

static bool starts_with(const char *s, const char *prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

static bool path_under(const char *path, const char *dir) {
    size_t n = strlen(dir);
    return !strncmp(path, dir, n) && (path[n] == 0 || path[n] == '/');
}

static bool is_network_fs(const char *fs) {
    static const char *const net[] = { "nfs", "nfs4", "cifs", "smb3", "smbfs", "fuse.sshfs", "sshfs", "fuse.rclone", "afs", "ceph", "glusterfs", "fuse.glusterfs", "davfs", "fuse.davfs2", "9p", NULL };
    for (int i = 0; net[i]; i++) if (!strcmp(fs, net[i])) return true;
    return false;
}

int plat_drives_from_mounts(const char *text, const char *user, PlatDrive *out, int max) {
    // Pseudo / system file systems that are never interesting to browse.
    static const char *const skipFs[] = {
        "proc", "sysfs", "devtmpfs", "devpts", "tmpfs", "cgroup", "cgroup2", "pstore", "bpf", "tracefs", "debugfs",
        "securityfs", "mqueue", "hugetlbfs", "configfs", "fusectl", "autofs", "squashfs", "binfmt_misc", "efivarfs",
        "ramfs", "nsfs", "rpc_pipefs", "fuse.portal", "fuse.gvfsd-fuse", "fuse.snapfuse", "selinuxfs", "overlay", "nfsd",
        "fuse.lxcfs", "fuse.appimage", "fuse.AppImage", "devfs", "zram", "swap", NULL };
    // System locations: real partitions mounted here are not user drives.
    static const char *const skipDirs[] = { "/boot", "/efi", "/snap", "/var", "/usr", "/nix", "/gnu", "/tmp", "/proc", "/sys",
                                            "/dev", "/recovery", "/opt", "/srv", "/swap", NULL };
    int n = 0;
    char userMedia[256] = "", userRunMedia[256] = "";
    if (user && user[0]) {
        snprintf(userMedia, sizeof(userMedia), "/media/%s", user);
        snprintf(userRunMedia, sizeof(userRunMedia), "/run/media/%s", user);
    }
    const char *line = text;
    while (line && *line && n < max) {
        const char *eol = strchr(line, '\n');
        size_t len = eol ? (size_t)(eol - line) : strlen(line);
        char buf[1536];
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, line, len);
        buf[len] = 0;
        line = eol ? eol + 1 : NULL;

        char src[512], mnt[512], fs[64];
        if (sscanf(buf, "%511s %511s %63s", src, mnt, fs) != 3) continue;
        unescape_mount_field(src);
        unescape_mount_field(mnt);
        bool skip = false;
        for (int i = 0; skipFs[i]; i++) if (!strcmp(fs, skipFs[i])) skip = true;
        if (skip && strcmp(mnt, "/") != 0) continue;   // e.g. overlay root in containers stays

        bool root = !strcmp(mnt, "/");
        bool media = starts_with(mnt, "/media/") || starts_with(mnt, "/run/media/");
        bool mntDir = starts_with(mnt, "/mnt/");
        bool net = is_network_fs(fs);
        bool device = starts_with(src, "/dev/");
        if (!root) {
            if (starts_with(mnt, "/run/") && !starts_with(mnt, "/run/media/")) continue;
            for (int i = 0; skipDirs[i]; i++) if (path_under(mnt, skipDirs[i])) skip = true;
            if (skip) continue;
            if (!(media || mntDir || net || device)) continue;
            if (!strcmp(mnt, "/media") || !strcmp(mnt, "/mnt") || !strcmp(mnt, userMedia) || !strcmp(mnt, userRunMedia)) continue;
        }
        bool dup = false;
        for (int i = 0; i < n; i++) if (!strcmp(out[i].path, mnt)) dup = true;   // stacked mounts: keep the first
        if (dup) continue;

        PlatDrive *d = &out[n++];
        memset(d, 0, sizeof(*d));
        snprintf(d->path, sizeof(d->path), "%s", mnt);
        snprintf(d->fs, sizeof(d->fs), "%s", fs);
        if (root) {
            d->kind = PLAT_DRIVE_SYSTEM;
            snprintf(d->label, sizeof(d->label), "%s", _("File system"));
        } else {
            const char *base = strrchr(mnt, '/');
            base = base && base[1] ? base + 1 : mnt;
            snprintf(d->label, sizeof(d->label), "%s", base);
            if (net) d->kind = PLAT_DRIVE_NETWORK;
            else if (!strcmp(fs, "iso9660") || !strcmp(fs, "udf")) d->kind = PLAT_DRIVE_OPTICAL;
            else if (media) d->kind = PLAT_DRIVE_REMOVABLE;
            else d->kind = PLAT_DRIVE_FIXED;
        }
    }
    // system drive first, the rest in mount order
    for (int i = 1; i < n; i++) {
        if (out[i].kind == PLAT_DRIVE_SYSTEM) {
            PlatDrive t = out[i];
            memmove(&out[1], &out[0], sizeof(PlatDrive) * (size_t)i);
            out[0] = t;
            break;
        }
    }
    return n;
}

// Reads the whole of a /proc file (their size is reported as 0, so no fstat).
static char *read_proc_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    size_t cap = 16384, used = 0;
    char *buf = (char *)malloc(cap);
    for (;;) {
        if (used + 4096 + 1 > cap) { cap *= 2; buf = (char *)realloc(buf, cap); }
        size_t r = fread(buf + used, 1, 4096, f);
        used += r;
        if (r == 0) break;
    }
    fclose(f);
    buf[used] = 0;
    return buf;
}

int plat_list_drives(PlatDrive *out, int max) {
    const char *fake = getenv("ADBUDDY_MOUNTS");   // tests: a mount table in /proc/mounts format
    char *text = read_proc_file(fake && fake[0] ? fake : "/proc/self/mounts");
    if (!text) text = read_proc_file("/proc/mounts");
    if (!text) {
        if (max <= 0) return 0;
        memset(out, 0, sizeof(*out));
        snprintf(out->path, sizeof(out->path), "/");
        snprintf(out->label, sizeof(out->label), "%s", _("File system"));
        out->kind = PLAT_DRIVE_SYSTEM;
        return 1;
    }
    const char *user = getenv("USER");
    struct passwd *pw = getpwuid(getuid());
    if (pw && pw->pw_name) user = pw->pw_name;
    int n = plat_drives_from_mounts(text, user, out, max);
    free(text);
    for (int i = 0; i < n; i++) {
        if (out[i].kind == PLAT_DRIVE_NETWORK) continue;   // statvfs can block on a dead server
        struct statvfs sv;
        if (statvfs(out[i].path, &sv) == 0) {
            out[i].total = (uint64_t)sv.f_blocks * sv.f_frsize;
            out[i].avail = (uint64_t)sv.f_bavail * sv.f_frsize;
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// Child processes
// ---------------------------------------------------------------------------
struct PlatProcess { pid_t pid; bool exited; int code; };

PlatProcess *plat_spawn(const char *exe, const char *const *args) {
    const char *argv[64];
    int argc = 0;
    argv[argc++] = exe;
    for (int i = 0; args && args[i] && argc < 62; i++) argv[argc++] = args[i];
    argv[argc] = NULL;
    pid_t pid = fork();
    if (pid < 0) return NULL;
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) dup2(devnull, 0);
        long maxfd = sysconf(_SC_OPEN_MAX);
        for (long fd = 3; fd < (maxfd > 0 ? maxfd : 1024) && fd < 4096; fd++) close((int)fd);
        execv(exe, (char *const *)argv);
        _exit(127);
    }
    PlatProcess *p = (PlatProcess *)calloc(1, sizeof(PlatProcess));
    p->pid = pid;
    return p;
}

bool plat_process_poll(PlatProcess *p, int *exitCode) {
    if (!p) return true;
    if (!p->exited) {
        int status = 0;
        pid_t r = waitpid(p->pid, &status, WNOHANG);
        if (r == p->pid || (r < 0 && errno == ECHILD)) {
            p->exited = true;
            p->code = (r == p->pid && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
        }
    }
    if (p->exited && exitCode) *exitCode = p->code;
    return p->exited;
}

void plat_process_kill(PlatProcess *p) {
    if (!p || p->exited) return;
    kill(p->pid, SIGTERM);
    for (int i = 0; i < 40 && !plat_process_poll(p, NULL); i++) plat_sleep_ms(25);
    if (!p->exited) { kill(p->pid, SIGKILL); plat_process_poll(p, NULL); if (!p->exited) { waitpid(p->pid, NULL, 0); p->exited = true; p->code = -1; } }
}

void plat_process_free(PlatProcess *p) { free(p); }

// Tests: ADBUDDY_OPEN_LOG=FILE records the paths instead of launching apps.
static bool open_log(const char *path) {
    const char *log = getenv("ADBUDDY_OPEN_LOG");
    if (!log || !log[0]) return false;
    FILE *f = fopen(log, "a");
    if (f) { fprintf(f, "%s\n", path); fclose(f); }
    return true;
}

void plat_open_path(const char *path) {
    if (open_log(path)) return;
    // double fork: the default app is re-parented to init, so no zombie is left
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() != 0) _exit(0);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) { dup2(devnull, 0); dup2(devnull, 1); dup2(devnull, 2); }
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execlp("xdg-open", "xdg-open", path, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, NULL, 0);
}

const char *plat_config_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
    const char *x = getenv("XDG_CONFIG_HOME");
    if (x && x[0] == '/') snprintf(dir, sizeof(dir), "%s/adbuddy", x);
    else snprintf(dir, sizeof(dir), "%s/.config/adbuddy", plat_home_dir());
    plat_mkdirs(dir);
    return dir;
}

// ---------------------------------------------------------------------------
// Desktop integration: system colour scheme
// ---------------------------------------------------------------------------
static bool contains_ci(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && (hay[i] | 0x20) == (needle[i] | 0x20)) i++;
        if (i == n) return true;
    }
    return false;
}

// Reads "key=value" from an ini-style file, optionally inside [section].
static bool ini_get(const char *path, const char *section, const char *key, char *out, size_t cap) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[1024];
    bool inSection = section == NULL, found = false;
    size_t kl = strlen(key);
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '[') {
            if (section) {
                char *e = strchr(s, ']');
                inSection = e && (size_t)(e - s - 1) == strlen(section) && !strncmp(s + 1, section, strlen(section));
            }
            continue;
        }
        if (!inSection || strncmp(s, key, kl) != 0) continue;
        char *p = s + kl;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '=') continue;
        p++;
        while (*p == ' ' || *p == '\t') p++;
        size_t len = strcspn(p, "\r\n");
        while (len && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
        if (len >= cap) len = cap - 1;
        memcpy(out, p, len);
        out[len] = 0;
        found = true;
        break;
    }
    fclose(f);
    return found;
}

static bool session_bus_available(void) {
    const char *addr = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (addr && addr[0]) return true;
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (!rt || !rt[0]) return false;
    char bus[PLAT_PATH_MAX];
    snprintf(bus, sizeof(bus), "%s/bus", rt);
    return plat_exists(bus);
}

// XDG desktop portal (GNOME 42+, KDE Plasma 5.24+, most modern desktops).
static int theme_from_portal(void) {
    if (!session_bus_available()) return -1;
    const char *args[] = { "call", "--session", "--timeout", "1", "--dest", "org.freedesktop.portal.Desktop",
                           "--object-path", "/org/freedesktop/portal/desktop",
                           "--method", "org.freedesktop.portal.Settings.Read",
                           "org.freedesktop.appearance", "color-scheme", NULL };
    char out[512];
    if (plat_run_process("gdbus", args, out, sizeof(out), 1500) != 0) return -1;
    const char *u = strstr(out, "uint32 ");
    if (!u) return -1;
    int v = atoi(u + 7);
    return v == 1 ? 1 : v == 2 ? 0 : -1;   // 0 = "no preference"
}

static int theme_from_gsettings(void) {
    if (!session_bus_available()) return -1;
    char out[256];
    const char *a1[] = { "get", "org.gnome.desktop.interface", "color-scheme", NULL };
    if (plat_run_process("gsettings", a1, out, sizeof(out), 1500) == 0) {
        if (strstr(out, "prefer-dark")) return 1;
        if (strstr(out, "prefer-light")) return 0;
    }
    const char *a2[] = { "get", "org.gnome.desktop.interface", "gtk-theme", NULL };
    if (plat_run_process("gsettings", a2, out, sizeof(out), 1500) == 0 && strchr(out, '\'')) return contains_ci(out, "dark") ? 1 : 0;
    return -1;
}

static int theme_from_kde(void) {
    char path[PLAT_PATH_MAX], v[256];
    const char *x = getenv("XDG_CONFIG_HOME");
    if (x && x[0] == '/') snprintf(path, sizeof(path), "%s/kdeglobals", x);
    else snprintf(path, sizeof(path), "%s/.config/kdeglobals", plat_home_dir());
    if (ini_get(path, "Colors:Window", "BackgroundNormal", v, sizeof(v))) {
        int r = 0, g = 0, b = 0;
        if (sscanf(v, "%d,%d,%d", &r, &g, &b) == 3) return (0.299 * r + 0.587 * g + 0.114 * b) < 128 ? 1 : 0;
    }
    if (ini_get(path, "General", "ColorScheme", v, sizeof(v))) return contains_ci(v, "dark") ? 1 : 0;
    return -1;
}

static int theme_from_gtk_ini(void) {
    static const char *files[] = { "gtk-4.0/settings.ini", "gtk-3.0/settings.ini" };
    const char *x = getenv("XDG_CONFIG_HOME");
    for (int i = 0; i < 2; i++) {
        char path[PLAT_PATH_MAX], v[256];
        if (x && x[0] == '/') snprintf(path, sizeof(path), "%s/%s", x, files[i]);
        else snprintf(path, sizeof(path), "%s/.config/%s", plat_home_dir(), files[i]);
        if (ini_get(path, "Settings", "gtk-application-prefer-dark-theme", v, sizeof(v)) && (!strcmp(v, "1") || contains_ci(v, "true"))) return 1;
        if (ini_get(path, "Settings", "gtk-theme-name", v, sizeof(v))) return contains_ci(v, "dark") ? 1 : 0;
    }
    return -1;
}

int plat_system_theme(void) {
    int t = theme_from_portal();
    if (t >= 0) return t;
    const char *desk = getenv("XDG_CURRENT_DESKTOP");
    bool kde = desk && contains_ci(desk, "kde");
    if (kde && (t = theme_from_kde()) >= 0) return t;
    if (!kde && (t = theme_from_gsettings()) >= 0) return t;
    if ((t = theme_from_gtk_ini()) >= 0) return t;
    if (!kde && (t = theme_from_kde()) >= 0) return t;
    const char *gt = getenv("GTK_THEME");
    if (gt && gt[0]) return contains_ci(gt, "dark") ? 1 : 0;
    return -1;
}

// ---------------------------------------------------------------------------
// Processes
// ---------------------------------------------------------------------------
int plat_run_process(const char *exe, const char *const *args, char *out, size_t outCap, int timeoutMs) {
    int pipefd[2] = { -1, -1 };
    if (out && outCap) { if (pipe(pipefd) != 0) return -1; out[0] = 0; }

    const char *argv[64];
    int argc = 0;
    argv[argc++] = exe;
    for (int i = 0; args && args[i] && argc < 62; i++) argv[argc++] = args[i];
    argv[argc] = NULL;

    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) dup2(devnull, 0);
        if (pipefd[1] >= 0) {
            dup2(pipefd[1], 1);
            dup2(pipefd[1], 2);
            close(pipefd[0]);
            close(pipefd[1]);
        } else if (devnull >= 0) {
            dup2(devnull, 1);
            dup2(devnull, 2);
        }
        // close every other fd so daemons spawned by adb don't keep our pipe open
        long maxfd = sysconf(_SC_OPEN_MAX);
        for (long fd = 3; fd < (maxfd > 0 ? maxfd : 1024) && fd < 4096; fd++) close((int)fd);
        execvp(exe, (char *const *)argv);
        _exit(127);
    }

    size_t used = 0;
    uint64_t start = plat_time_ms();
    if (pipefd[1] >= 0) close(pipefd[1]);
    int status = 0;
    bool exited = false;
    for (;;) {
        if (pipefd[0] >= 0) {
            struct pollfd pfd = { pipefd[0], POLLIN, 0 };
            int pr = poll(&pfd, 1, 50);
            if (pr > 0) {
                char buf[4096];
                ssize_t n = read(pipefd[0], buf, sizeof(buf));
                if (n > 0) {
                    size_t copy = (size_t)n;
                    if (used + copy >= outCap) copy = outCap - 1 - used;
                    memcpy(out + used, buf, copy);
                    used += copy;
                    out[used] = 0;
                } else {
                    close(pipefd[0]);
                    pipefd[0] = -1;
                }
            }
        } else {
            plat_sleep_ms(20);
        }
        if (!exited) {
            pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid) exited = true;
        }
        if (exited && pipefd[0] < 0) break;
        // adb start-server leaves a daemon that may inherit nothing, but be safe:
        if (exited && plat_time_ms() - start > 500 && pipefd[0] >= 0) { close(pipefd[0]); pipefd[0] = -1; break; }
        if (timeoutMs > 0 && plat_time_ms() - start > (uint64_t)timeoutMs) {
            if (!exited) { kill(pid, SIGKILL); waitpid(pid, &status, 0); }
            if (pipefd[0] >= 0) close(pipefd[0]);
            return -2;
        }
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

static bool is_executable(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode) && access(p, X_OK) == 0;
}

const char *plat_data_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
    const char *x = getenv("XDG_DATA_HOME");
    if (x && x[0] == '/') snprintf(dir, sizeof(dir), "%s/adbuddy", x);
    else snprintf(dir, sizeof(dir), "%s/.local/share/adbuddy", plat_home_dir());
    return dir;
}

bool plat_rename(const char *from, const char *to) {
    struct stat st;
    if (lstat(to, &st) == 0) { errno = EEXIST; return false; }
    return rename(from, to) == 0;
}

void plat_make_executable(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return;
    mode_t m = st.st_mode & 07777;
    if (m & S_IRUSR) m |= S_IXUSR;
    if (m & S_IRGRP) m |= S_IXGRP;
    if (m & S_IROTH) m |= S_IXOTH;
    chmod(path, m);
}

bool plat_dir_writable(const char *dir) {
    return access(dir, W_OK | X_OK) == 0;
}

// Finds a program on PATH.
static bool find_in_path(const char *name, char *out, size_t cap) {
    const char *path = getenv("PATH");
    if (!path || !path[0]) path = "/usr/local/bin:/usr/bin:/bin";
    char buf[8192];
    snprintf(buf, sizeof(buf), "%s", path);
    char *save = NULL;
    for (char *dir = strtok_r(buf, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
        char cand[PLAT_PATH_MAX];
        snprintf(cand, sizeof(cand), "%s/%s", dir[0] ? dir : ".", name);
        if (is_executable(cand)) { snprintf(out, cap, "%s", cand); return true; }
    }
    return false;
}

// The last non-empty line of a small text file (curl / wget error output).
static void last_line_of(const char *file, char *out, size_t cap) {
    out[0] = 0;
    FILE *f = fopen(file, "rb");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        if (n) snprintf(out, cap, "%s", line);
    }
    fclose(f);
}

bool plat_http_download(const char *url, const char *destPath, uint64_t expectedSize,
                        PlatHttpProgress progress, void *user, char *err, size_t errCap) {
    char tool[PLAT_PATH_MAX];
    bool curl = find_in_path("curl", tool, sizeof(tool));
    if (!curl && !find_in_path("wget", tool, sizeof(tool))) {
        snprintf(err, errCap, "%s", _("curl or wget is needed to download files - install one of them with your package manager"));
        return false;
    }
    char errFile[PLAT_PATH_MAX];
    snprintf(errFile, sizeof(errFile), "%s.log", destPath);
    unlink(destPath);
    const char *argv[16];
    int argc = 0;
    argv[argc++] = tool;
    if (curl) {
        const char *a[] = { "-fsSL", "--retry", "2", "--connect-timeout", "20", "-o", destPath, url };
        for (size_t i = 0; i < sizeof(a) / sizeof(a[0]); i++) argv[argc++] = a[i];
    } else {
        const char *a[] = { "-q", "-T", "30", "-O", destPath, url };
        for (size_t i = 0; i < sizeof(a) / sizeof(a[0]); i++) argv[argc++] = a[i];
    }
    argv[argc] = NULL;

    pid_t pid = fork();
    if (pid < 0) { snprintf(err, errCap, "%s", strerror(errno)); return false; }
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        int ef = open(errFile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (devnull >= 0) { dup2(devnull, 0); dup2(devnull, 1); }
        if (ef >= 0) dup2(ef, 2);
        long maxfd = sysconf(_SC_OPEN_MAX);
        for (long fd = 3; fd < (maxfd > 0 ? maxfd : 1024) && fd < 4096; fd++) close((int)fd);
        execv(tool, (char *const *)argv);
        _exit(127);
    }
    int status = 0;
    bool cancelled = false;
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid || (r < 0 && errno != EINTR)) break;
        struct stat st;
        uint64_t done = stat(destPath, &st) == 0 ? (uint64_t)st.st_size : 0;
        if (progress && !progress(user, done, expectedSize)) {
            cancelled = true;
            kill(pid, SIGTERM);
            waitpid(pid, &status, 0);
            break;
        }
        usleep(100 * 1000);
    }
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    bool ok = !cancelled && code == 0;
    if (!ok) {
        if (cancelled) snprintf(err, errCap, "%s", _("Cancelled"));
        else {
            char line[512];
            last_line_of(errFile, line, sizeof(line));
            const char *name = curl ? "curl" : "wget";
            if (line[0]) snprintf(err, errCap, "%s", line);
            else snprintf(err, errCap, _("%s failed with exit code %d"), name, code);
        }
        unlink(destPath);
    } else if (progress) {
        struct stat st;
        if (stat(destPath, &st) == 0) progress(user, (uint64_t)st.st_size, (uint64_t)st.st_size);
    }
    unlink(errFile);
    return ok;
}

bool plat_find_adb(char *out, size_t cap) {
    const char *env = getenv("ADB");
    if (env && env[0] && is_executable(env)) { snprintf(out, cap, "%s", env); return true; }

    char cand[PLAT_PATH_MAX];
    snprintf(cand, sizeof(cand), "%s/adb", plat_exe_dir());
    if (is_executable(cand)) { snprintf(out, cap, "%s", cand); return true; }
    snprintf(cand, sizeof(cand), "%s/platform-tools/adb", plat_exe_dir());
    if (is_executable(cand)) { snprintf(out, cap, "%s", cand); return true; }
    snprintf(cand, sizeof(cand), "%s/platform-tools/adb", plat_data_dir());
    if (is_executable(cand)) { snprintf(out, cap, "%s", cand); return true; }

    const char *path = getenv("PATH");
    if (path) {
        char buf[8192];
        snprintf(buf, sizeof(buf), "%s", path);
        char *save = NULL;
        for (char *dir = strtok_r(buf, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
            snprintf(cand, sizeof(cand), "%s/adb", dir);
            if (is_executable(cand)) { snprintf(out, cap, "%s", cand); return true; }
        }
    }

    const char *sdkVars[] = { "ANDROID_HOME", "ANDROID_SDK_ROOT" };
    for (int i = 0; i < 2; i++) {
        const char *sdk = getenv(sdkVars[i]);
        if (sdk && sdk[0]) {
            snprintf(cand, sizeof(cand), "%s/platform-tools/adb", sdk);
            if (is_executable(cand)) { snprintf(out, cap, "%s", cand); return true; }
        }
    }
    const char *guesses[] = { "%s/Android/Sdk/platform-tools/adb", "%s/android-sdk/platform-tools/adb", "%s/.local/bin/adb" };
    for (int i = 0; i < 3; i++) {
        snprintf(cand, sizeof(cand), guesses[i], plat_home_dir());
        if (is_executable(cand)) { snprintf(out, cap, "%s", cand); return true; }
    }
    const char *fixed[] = { "/usr/bin/adb", "/usr/local/bin/adb", "/opt/android-sdk/platform-tools/adb", "/snap/bin/adb" };
    for (int i = 0; i < 4; i++) {
        if (is_executable(fixed[i])) { snprintf(out, cap, "%s", fixed[i]); return true; }
    }
    return false;
}

#endif // !_WIN32
