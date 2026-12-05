// ADBuddy - POSIX (Linux) implementation of platform.h
#if !defined(_WIN32)

#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "platform.h"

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

void plat_open_path(const char *path) {
    const char *args[] = { path, NULL };
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) { dup2(devnull, 0); dup2(devnull, 1); dup2(devnull, 2); }
        execlp("xdg-open", "xdg-open", args[0], (char *)NULL);
        _exit(127);
    }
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

bool plat_find_adb(char *out, size_t cap) {
    const char *env = getenv("ADB");
    if (env && env[0] && is_executable(env)) { snprintf(out, cap, "%s", env); return true; }

    char cand[PLAT_PATH_MAX];
    snprintf(cand, sizeof(cand), "%s/adb", plat_exe_dir());
    if (is_executable(cand)) { snprintf(out, cap, "%s", cand); return true; }
    snprintf(cand, sizeof(cand), "%s/platform-tools/adb", plat_exe_dir());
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
