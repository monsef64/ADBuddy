// ADBuddy - Win32 implementation of platform.h
#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <process.h>
#include <time.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <wctype.h>

#include "platform.h"
#include "i18n.h"

// ---------------------------------------------------------------------------
// UTF-8 <-> UTF-16 helpers
// ---------------------------------------------------------------------------
static wchar_t *to_wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) n = 1;
    wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)n);
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) w[0] = 0;
    return w;
}

static char *to_utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) n = 1;
    char *s = (char *)malloc((size_t)n);
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL)) s[0] = 0;
    return s;
}

static void to_utf8_buf(const wchar_t *w, char *out, size_t cap) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL)) out[0] = 0;
}

static int64_t filetime_to_unix(FILETIME ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    if (u.QuadPart < 116444736000000000ULL) return 0;
    return (int64_t)((u.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

static FILETIME unix_to_filetime(int64_t t) {
    ULARGE_INTEGER u;
    u.QuadPart = (ULONGLONG)t * 10000000ULL + 116444736000000000ULL;
    FILETIME ft;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    return ft;
}

// ---------------------------------------------------------------------------
// Threads
// ---------------------------------------------------------------------------
struct PlatMutex { CRITICAL_SECTION cs; };
struct PlatCond  { CONDITION_VARIABLE cv; };

PlatMutex *plat_mutex_create(void) {
    PlatMutex *m = (PlatMutex *)calloc(1, sizeof(*m));
    InitializeCriticalSection(&m->cs);
    return m;
}
void plat_mutex_destroy(PlatMutex *m) { if (m) { DeleteCriticalSection(&m->cs); free(m); } }
void plat_mutex_lock(PlatMutex *m) { EnterCriticalSection(&m->cs); }
void plat_mutex_unlock(PlatMutex *m) { LeaveCriticalSection(&m->cs); }

PlatCond *plat_cond_create(void) {
    PlatCond *c = (PlatCond *)calloc(1, sizeof(*c));
    InitializeConditionVariable(&c->cv);
    return c;
}
void plat_cond_destroy(PlatCond *c) { free(c); }
void plat_cond_wait(PlatCond *c, PlatMutex *m, int timeoutMs) {
    SleepConditionVariableCS(&c->cv, &m->cs, (DWORD)timeoutMs);
}
void plat_cond_broadcast(PlatCond *c) { WakeAllConditionVariable(&c->cv); }

typedef struct { PlatThreadFn fn; void *arg; } ThreadStart;
static unsigned __stdcall thread_trampoline(void *p) {
    ThreadStart ts = *(ThreadStart *)p;
    free(p);
    ts.fn(ts.arg);
    return 0;
}
bool plat_thread_start(PlatThreadFn fn, void *arg) {
    ThreadStart *ts = (ThreadStart *)malloc(sizeof(*ts));
    ts->fn = fn; ts->arg = arg;
    uintptr_t h = _beginthreadex(NULL, 0, thread_trampoline, ts, 0, NULL);
    if (!h) { free(ts); return false; }
    CloseHandle((HANDLE)h);
    return true;
}
void plat_sleep_ms(int ms) { Sleep((DWORD)ms); }
uint64_t plat_time_ms(void) { return (uint64_t)GetTickCount64(); }
int64_t plat_unix_time(void) { return (int64_t)time(NULL); }

// ---------------------------------------------------------------------------
// Sockets
// ---------------------------------------------------------------------------
bool plat_net_init(void) {
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
}

PlatSocket plat_tcp_connect(const char *host, int port, int timeoutMs) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char portStr[16];
    snprintf(portStr, sizeof(portStr), "%d", port);
    if (getaddrinfo(host, portStr, &hints, &res) != 0 || !res) return PLAT_INVALID_SOCKET;
    SOCKET fd = INVALID_SOCKET;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == INVALID_SOCKET) continue;
        u_long nb = 1;
        ioctlsocket(fd, FIONBIO, &nb);
        int rc = connect(fd, ai->ai_addr, (int)ai->ai_addrlen);
        if (rc != 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wfds, efds;
            FD_ZERO(&wfds); FD_SET(fd, &wfds);
            FD_ZERO(&efds); FD_SET(fd, &efds);
            struct timeval tv = { timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
            rc = select(0, NULL, &wfds, &efds, &tv);
            rc = (rc == 1 && FD_ISSET(fd, &wfds)) ? 0 : -1;
        }
        if (rc == 0) {
            nb = 0;
            ioctlsocket(fd, FIONBIO, &nb);
            BOOL one = TRUE;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
            break;
        }
        closesocket(fd);
        fd = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    return fd == INVALID_SOCKET ? PLAT_INVALID_SOCKET : (PlatSocket)fd;
}

void plat_sock_set_timeout(PlatSocket s, int ms) {
    DWORD t = (DWORD)ms;
    setsockopt((SOCKET)s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&t, sizeof(t));
    setsockopt((SOCKET)s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&t, sizeof(t));
}

bool plat_sock_send_all(PlatSocket s, const void *data, size_t len) {
    const char *p = (const char *)data;
    while (len > 0) {
        int chunk = len > 0x10000000 ? 0x10000000 : (int)len;
        int n = send((SOCKET)s, p, chunk, 0);
        if (n <= 0) return false;
        p += n; len -= (size_t)n;
    }
    return true;
}

bool plat_sock_recv_all(PlatSocket s, void *data, size_t len) {
    char *p = (char *)data;
    while (len > 0) {
        int chunk = len > 0x10000000 ? 0x10000000 : (int)len;
        int n = recv((SOCKET)s, p, chunk, 0);
        if (n <= 0) return false;
        p += n; len -= (size_t)n;
    }
    return true;
}

int plat_sock_recv_some(PlatSocket s, void *data, size_t cap) {
    return recv((SOCKET)s, (char *)data, (int)(cap > 0x10000000 ? 0x10000000 : cap), 0);
}

void plat_sock_close(PlatSocket s) { if (s != PLAT_INVALID_SOCKET) closesocket((SOCKET)s); }
void plat_sock_shutdown(PlatSocket s) { if (s != PLAT_INVALID_SOCKET) shutdown((SOCKET)s, SD_BOTH); }
void plat_sock_set_nodelay(PlatSocket s, bool on) {
    BOOL v = on ? TRUE : FALSE;
    if (s != PLAT_INVALID_SOCKET) setsockopt((SOCKET)s, IPPROTO_TCP, TCP_NODELAY, (const char *)&v, sizeof(v));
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
    int count = 0, cap = 64;
    PlatDirEntry *arr = (PlatDirEntry *)malloc(sizeof(PlatDirEntry) * (size_t)cap);

    if (!path || !path[0]) {
        // Virtual root: list drive letters
        DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; i++) {
            if (!(mask & (1u << i))) continue;
            char name[4] = { (char)('A' + i), ':', 0, 0 };
            PlatDirEntry *e = &arr[count++];
            e->name = xstrdup(name);
            e->isDir = true;
            e->isLink = false;
            e->size = 0;
            e->mtime = 0;
        }
        *outEntries = arr;
        return count;
    }

    char pattern[PLAT_PATH_MAX];
    size_t plen = strlen(path);
    bool hasSep = plen > 0 && (path[plen - 1] == '\\' || path[plen - 1] == '/');
    snprintf(pattern, sizeof(pattern), "%s%s*", path, hasSep ? "" : "\\");
    wchar_t *wpat = to_wide(pattern);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(wpat, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    free(wpat);
    if (h == INVALID_HANDLE_VALUE) {
        free(arr);
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    }
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (count == cap) {
            cap *= 2;
            arr = (PlatDirEntry *)realloc(arr, sizeof(PlatDirEntry) * (size_t)cap);
        }
        PlatDirEntry *e = &arr[count++];
        e->name = to_utf8(fd.cFileName);
        e->isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e->isLink = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        e->size = e->isDir ? 0 : (((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow);
        e->mtime = filetime_to_unix(fd.ftLastWriteTime);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    *outEntries = arr;
    return count;
}

void plat_free_dir_entries(PlatDirEntry *entries, int count) {
    if (!entries) return;
    for (int i = 0; i < count; i++) free(entries[i].name);
    free(entries);
}

bool plat_stat(const char *path, bool *isDir, uint64_t *size, int64_t *mtime) {
    wchar_t *w = to_wide(path);
    WIN32_FILE_ATTRIBUTE_DATA a;
    BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &a);
    free(w);
    if (!ok) return false;
    if (isDir) *isDir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (size) *size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    if (mtime) *mtime = filetime_to_unix(a.ftLastWriteTime);
    return true;
}

bool plat_exists(const char *path) {
    wchar_t *w = to_wide(path);
    DWORD attr = GetFileAttributesW(w);
    free(w);
    return attr != INVALID_FILE_ATTRIBUTES;
}

FILE *plat_fopen(const char *path, const char *mode) {
    wchar_t *w = to_wide(path);
    wchar_t *wm = to_wide(mode);
    FILE *f = _wfopen(w, wm);
    free(w);
    free(wm);
    return f;
}

bool plat_mkdir(const char *path) {
    wchar_t *w = to_wide(path);
    BOOL ok = CreateDirectoryW(w, NULL);
    DWORD err = GetLastError();
    free(w);
    return ok || err == ERROR_ALREADY_EXISTS;
}

bool plat_mkdirs(const char *path) {
    char tmp[PLAT_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp; *p; p++) if (*p == '/') *p = '\\';
    size_t len = strlen(tmp);
    if (len == 0) return false;
    if (tmp[len - 1] == '\\') tmp[--len] = 0;
    char *start = tmp;
    if (len >= 2 && tmp[1] == ':') start = tmp + 2;              // C:
    else if (tmp[0] == '\\' && tmp[1] == '\\') {                  // \\server\share
        char *p = strchr(tmp + 2, '\\');
        if (p) p = strchr(p + 1, '\\');
        if (!p) return true;
        start = p;
    }
    for (char *p = start + 1; *p; p++) {
        if (*p == '\\') {
            *p = 0;
            if (!plat_mkdir(tmp)) return false;
            *p = '\\';
        }
    }
    return plat_mkdir(tmp);
}

bool plat_remove_file(const char *path) {
    wchar_t *w = to_wide(path);
    BOOL ok = DeleteFileW(w);
    free(w);
    return ok != 0;
}

bool plat_remove_tree(const char *path) {
    wchar_t *w = to_wide(path);
    DWORD attr = GetFileAttributesW(w);
    if (attr == INVALID_FILE_ATTRIBUTES) { free(w); return true; }
    if ((attr & FILE_ATTRIBUTE_DIRECTORY) && !(attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        PlatDirEntry *entries = NULL;
        int n = plat_list_dir(path, &entries);
        for (int i = 0; i < n; i++) {
            char full[PLAT_PATH_MAX];
            snprintf(full, sizeof(full), "%s\\%s", path, entries[i].name);
            plat_remove_tree(full);
        }
        plat_free_dir_entries(entries, n);
        BOOL ok = RemoveDirectoryW(w);
        free(w);
        return ok != 0;
    }
    if (attr & FILE_ATTRIBUTE_DIRECTORY) { BOOL ok = RemoveDirectoryW(w); free(w); return ok != 0; }
    SetFileAttributesW(w, FILE_ATTRIBUTE_NORMAL);
    BOOL ok = DeleteFileW(w);
    free(w);
    return ok != 0;
}

// Recycle Bin. SHFileOperation with FOF_ALLOWUNDO silently deletes permanently on
// drives without a Recycle Bin (USB sticks, network shares), so those are refused
// first: only fixed drives whose Recycle Bin answers SHQueryRecycleBin are used.
bool plat_trash(const char *path, char *err, size_t cap) {
    char tmp[64];
    if (!err) { err = tmp; cap = sizeof(tmp); }
    err[0] = 0;
    wchar_t *w = to_wide(path);
    wchar_t full[32768];
    DWORD n = GetFullPathNameW(w, 32767, full, NULL);
    free(w);
    if (n == 0 || n >= 32767) { snprintf(err, cap, "%s", _("invalid path")); return false; }
    while (n > 3 && (full[n - 1] == L'\\' || full[n - 1] == L'/')) full[--n] = 0;
    if (GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) { snprintf(err, cap, "%s", _("the file does not exist")); return false; }
    wchar_t root[MAX_PATH];
    if (!GetVolumePathNameW(full, root, MAX_PATH)) { snprintf(err, cap, "%s", _("cannot find the drive of this file")); return false; }
    if (!wcscmp(full, root) || (n <= 3 && full[1] == L':')) { snprintf(err, cap, "%s", _("cannot move a whole drive to the Recycle Bin")); return false; }
    UINT type = GetDriveTypeW(root);
    SHQUERYRBINFO q;
    memset(&q, 0, sizeof(q));
    q.cbSize = sizeof(q);
    if (type != DRIVE_FIXED || FAILED(SHQueryRecycleBinW(root, &q))) {
        snprintf(err, cap, "%s", _("this drive has no Recycle Bin"));
        return false;
    }
    // pFrom is a double-NUL-terminated list
    size_t len = wcslen(full);
    wchar_t *from = (wchar_t *)calloc(len + 2, sizeof(wchar_t));
    if (!from) { snprintf(err, cap, "out of memory"); return false; }
    memcpy(from, full, len * sizeof(wchar_t));
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof(op));
    op.wFunc = FO_DELETE;
    op.pFrom = from;
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_NOCONFIRMMKDIR;
    int r = SHFileOperationW(&op);
    free(from);
    if (r != 0 || op.fAnyOperationsAborted) {
        if (r == 0x78 /* DE_ACCESSDENIEDSRC */ || r == ERROR_ACCESS_DENIED) snprintf(err, cap, "%s", _("access denied"));
        else if (r == ERROR_SHARING_VIOLATION || r == 0x20) snprintf(err, cap, "%s", _("it is open in another program"));
        else snprintf(err, cap, _("the Recycle Bin refused it (error 0x%x)"), (unsigned)r);
        return false;
    }
    if (GetFileAttributesW(full) != INVALID_FILE_ATTRIBUTES) { snprintf(err, cap, "%s", _("it is still there (in use?)")); return false; }
    return true;
}

bool plat_set_mtime(const char *path, int64_t mtime) {
    wchar_t *w = to_wide(path);
    HANDLE h = CreateFileW(w, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return false;
    FILETIME ft = unix_to_filetime(mtime);
    BOOL ok = SetFileTime(h, NULL, &ft, &ft);
    CloseHandle(h);
    return ok != 0;
}

int64_t plat_ftell64(FILE *f) { return (int64_t)_ftelli64(f); }
int plat_fseek64(FILE *f, int64_t off, int whence) { return _fseeki64(f, off, whence); }

const char *plat_home_dir(void) {
    static char home[PLAT_PATH_MAX];
    if (home[0]) return home;
    wchar_t w[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, 0, w))) {
        to_utf8_buf(w, home, sizeof(home));
    } else {
        const wchar_t *up = _wgetenv(L"USERPROFILE");
        if (up) to_utf8_buf(up, home, sizeof(home));
        else snprintf(home, sizeof(home), "C:\\");
    }
    return home;
}

const char *plat_app_temp_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
    wchar_t w[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH, w);
    char base[PLAT_PATH_MAX];
    if (n == 0) snprintf(base, sizeof(base), "C:\\Windows\\Temp\\");
    else to_utf8_buf(w, base, sizeof(base));
    size_t bl = strlen(base);
    snprintf(dir, sizeof(dir), "%s%sadbuddy-%lu", base, (bl && base[bl - 1] == '\\') ? "" : "\\", (unsigned long)GetCurrentProcessId());
    plat_mkdirs(dir);
    return dir;
}

const char *plat_exe_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
    wchar_t w[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, w, MAX_PATH * 2);
    if (n == 0) { snprintf(dir, sizeof(dir), "."); return dir; }
    to_utf8_buf(w, dir, sizeof(dir));
    char *slash = strrchr(dir, '\\');
    if (slash) *slash = 0;
    return dir;
}

bool plat_is_root_path(const char *path) { return !path[0]; }

const char *plat_self_exe(void) {
    static char exe[PLAT_PATH_MAX];
    if (exe[0]) return exe;
    wchar_t w[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, w, MAX_PATH * 2);
    if (n == 0) { snprintf(exe, sizeof(exe), "ADBuddy.exe"); return exe; }
    to_utf8_buf(w, exe, sizeof(exe));
    return exe;
}

// ---------------------------------------------------------------------------
// Drives
// ---------------------------------------------------------------------------
int plat_list_drives(PlatDrive *out, int max) {
    int n = 0;
    // never pop up "insert a disk" dialogs for empty card readers / DVD drives
    UINT oldMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    wchar_t sysDir[MAX_PATH] = L"";
    GetWindowsDirectoryW(sysDir, MAX_PATH);
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26 && n < max; i++) {
        if (!(mask & (1u << i))) continue;
        wchar_t root[4] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
        UINT type = GetDriveTypeW(root);
        if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
        PlatDrive *d = &out[n];
        memset(d, 0, sizeof(*d));
        snprintf(d->path, sizeof(d->path), "%c:\\", 'A' + i);
        bool isSystem = sysDir[0] && towupper(sysDir[0]) == (wchar_t)(L'A' + i);
        d->kind = isSystem ? PLAT_DRIVE_SYSTEM : type == DRIVE_REMOVABLE ? PLAT_DRIVE_REMOVABLE : type == DRIVE_REMOTE ? PLAT_DRIVE_NETWORK
                : type == DRIVE_CDROM ? PLAT_DRIVE_OPTICAL : PLAT_DRIVE_FIXED;
        bool hasMedia = true;
        if (type != DRIVE_REMOTE) {   // network drives can block for seconds when the server is gone
            wchar_t label[MAX_PATH + 1] = L"", fs[MAX_PATH + 1] = L"";
            if (GetVolumeInformationW(root, label, MAX_PATH + 1, NULL, NULL, NULL, fs, MAX_PATH + 1)) {
                to_utf8_buf(label, d->label, sizeof(d->label));
                to_utf8_buf(fs, d->fs, sizeof(d->fs));
            } else if (type == DRIVE_REMOVABLE || type == DRIVE_CDROM) {
                hasMedia = false;
            }
            ULARGE_INTEGER avail, total;
            if (hasMedia && GetDiskFreeSpaceExW(root, &avail, &total, NULL)) { d->avail = avail.QuadPart; d->total = total.QuadPart; }
        }
        if (!hasMedia) continue;   // empty card reader / DVD drive
        if (!d->label[0]) {
            const char *name = d->kind == PLAT_DRIVE_SYSTEM ? _("Local Disk") : d->kind == PLAT_DRIVE_REMOVABLE ? _("USB Drive")
                             : d->kind == PLAT_DRIVE_NETWORK ? _("Network Drive") : d->kind == PLAT_DRIVE_OPTICAL ? _("DVD Drive") : _("Local Disk");
            snprintf(d->label, sizeof(d->label), "%s", name);
        }
        n++;
    }
    SetErrorMode(oldMode);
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

// ---------------------------------------------------------------------------
// Child processes
// ---------------------------------------------------------------------------
static void append_quoted(wchar_t *cmd, size_t cap, const wchar_t *arg);
struct PlatProcess { HANDLE h; bool exited; int code; };

PlatProcess *plat_spawn(const char *exe, const char *const *args) {
    wchar_t *wexe = to_wide(exe);
    wchar_t *cmd = (wchar_t *)calloc(32768, sizeof(wchar_t));
    append_quoted(cmd, 32768, wexe);
    for (int i = 0; args && args[i]; i++) {
        wchar_t *wa = to_wide(args[i]);
        wcsncat(cmd, L" ", 32767 - wcslen(cmd));
        append_quoted(cmd, 32768, wa);
        free(wa);
    }
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    BOOL ok = CreateProcessW(wexe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    free(wexe);
    free(cmd);
    if (!ok) return NULL;
    CloseHandle(pi.hThread);
    PlatProcess *p = (PlatProcess *)calloc(1, sizeof(PlatProcess));
    p->h = pi.hProcess;
    return p;
}

bool plat_process_poll(PlatProcess *p, int *exitCode) {
    if (!p) return true;
    if (!p->exited && WaitForSingleObject(p->h, 0) == WAIT_OBJECT_0) {
        DWORD code = 0;
        p->code = GetExitCodeProcess(p->h, &code) ? (int)code : -1;
        p->exited = true;
    }
    if (p->exited && exitCode) *exitCode = p->code;
    return p->exited;
}

void plat_process_kill(PlatProcess *p) {
    if (!p || p->exited) return;
    TerminateProcess(p->h, 1);
    WaitForSingleObject(p->h, 2000);
    plat_process_poll(p, NULL);
}

void plat_process_free(PlatProcess *p) {
    if (!p) return;
    if (p->h) CloseHandle(p->h);
    free(p);
}

void plat_open_path(const char *path) {
    const char *log = getenv("ADBUDDY_OPEN_LOG");   // tests: record instead of launching
    if (log && log[0]) {
        FILE *f = plat_fopen(log, "a");
        if (f) { fprintf(f, "%s\n", path); fclose(f); }
        return;
    }
    wchar_t *w = to_wide(path);
    ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
}

const char *plat_config_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
    wchar_t w[MAX_PATH];
    char base[PLAT_PATH_MAX];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, w))) to_utf8_buf(w, base, sizeof(base));
    else snprintf(base, sizeof(base), "%s", plat_home_dir());
    snprintf(dir, sizeof(dir), "%s\\ADBuddy", base);
    plat_mkdirs(dir);
    return dir;
}

// ---------------------------------------------------------------------------
// Desktop integration
// ---------------------------------------------------------------------------
int plat_system_theme(void) {
    // Settings > Personalization > Colors > "Choose your default app mode"
    DWORD value = 1, size = sizeof(value);
    LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                              L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &value, &size);
    if (st != ERROR_SUCCESS) return -1;   // Windows 7/8 or value missing: unknown
    return value == 0 ? 1 : 0;
}

void plat_window_set_dark(void *nativeWindow, bool dark) {
    // DwmSetWindowAttribute(DWMWA_USE_IMMERSIVE_DARK_MODE) - loaded dynamically so
    // the executable doesn't depend on dwmapi.dll and still runs on older Windows.
    typedef HRESULT (WINAPI *DwmSetWindowAttributeFn)(HWND, DWORD, LPCVOID, DWORD);
    static DwmSetWindowAttributeFn fn;
    static bool tried;
    if (!nativeWindow) return;
    if (!tried) {
        tried = true;
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        if (dwm) fn = (DwmSetWindowAttributeFn)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute");
    }
    if (!fn) return;
    BOOL value = dark ? TRUE : FALSE;
    // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Windows 10 20H1+), 19 on older Windows 10 builds
    if (FAILED(fn((HWND)nativeWindow, 20, &value, sizeof(value)))) fn((HWND)nativeWindow, 19, &value, sizeof(value));
    // make the non-client area repaint with the new colours
    SetWindowPos((HWND)nativeWindow, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
}

// ---------------------------------------------------------------------------
// Processes
// ---------------------------------------------------------------------------
// Appends one argument to a Windows command line using the MSVCRT quoting rules.
static void append_quoted(wchar_t *cmd, size_t cap, const wchar_t *arg) {
    size_t len = wcslen(cmd);
    if (len) { if (len + 1 < cap) { cmd[len++] = L' '; cmd[len] = 0; } }
    bool needQuote = !arg[0] || wcspbrk(arg, L" \t\"") != NULL;
    if (!needQuote) { wcsncat(cmd, arg, cap - len - 1); return; }
    if (len + 1 < cap) { cmd[len++] = L'"'; }
    for (const wchar_t *p = arg;; p++) {
        int backslashes = 0;
        while (*p == L'\\') { backslashes++; p++; }
        if (!*p) {
            for (int i = 0; i < backslashes * 2 && len + 1 < cap; i++) cmd[len++] = L'\\';
            break;
        } else if (*p == L'"') {
            for (int i = 0; i < backslashes * 2 + 1 && len + 1 < cap; i++) cmd[len++] = L'\\';
            if (len + 1 < cap) cmd[len++] = L'"';
        } else {
            for (int i = 0; i < backslashes && len + 1 < cap; i++) cmd[len++] = L'\\';
            if (len + 1 < cap) cmd[len++] = *p;
        }
    }
    if (len + 1 < cap) cmd[len++] = L'"';
    cmd[len] = 0;
}

int plat_run_process(const char *exe, const char *const *args, char *out, size_t outCap, int timeoutMs) {
    static wchar_t cmd[32768];
    cmd[0] = 0;
    wchar_t *wexe = to_wide(exe);
    append_quoted(cmd, 32768, wexe);
    for (int i = 0; args && args[i]; i++) {
        wchar_t *wa = to_wide(args[i]);
        append_quoted(cmd, 32768, wa);
        free(wa);
    }

    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE rd = NULL, wr = NULL;
    if (out && outCap) {
        out[0] = 0;
        if (!CreatePipe(&rd, &wr, &sa, 0)) { free(wexe); return -1; }
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    }
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = NULL;
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    BOOL ok = CreateProcessW(wexe, cmd, NULL, NULL, wr ? TRUE : FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    free(wexe);
    if (wr) CloseHandle(wr);
    if (!ok) { if (rd) CloseHandle(rd); return -1; }

    size_t used = 0;
    uint64_t start = plat_time_ms();
    bool timedOut = false;
    for (;;) {
        if (rd) {
            DWORD avail = 0;
            while (PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) && avail > 0) {
                char buf[4096];
                DWORD got = 0;
                if (!ReadFile(rd, buf, sizeof(buf) < avail ? sizeof(buf) : avail, &got, NULL) || got == 0) break;
                size_t copy = got;
                if (used + copy >= outCap) copy = outCap - 1 - used;
                memcpy(out + used, buf, copy);
                used += copy;
                out[used] = 0;
            }
        }
        DWORD w = WaitForSingleObject(pi.hProcess, 30);
        if (w == WAIT_OBJECT_0) break;
        if (timeoutMs > 0 && plat_time_ms() - start > (uint64_t)timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            timedOut = true;
            break;
        }
    }
    if (rd) {
        DWORD avail = 0;
        while (PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) && avail > 0) {
            char buf[4096];
            DWORD got = 0;
            if (!ReadFile(rd, buf, sizeof(buf) < avail ? sizeof(buf) : avail, &got, NULL) || got == 0) break;
            size_t copy = got;
            if (used + copy >= outCap) copy = outCap - 1 - used;
            memcpy(out + used, buf, copy);
            used += copy;
            out[used] = 0;
        }
        CloseHandle(rd);
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return timedOut ? -2 : (int)code;
}

static bool file_exists_w(const wchar_t *p) {
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool try_candidate(const char *cand, char *out, size_t cap) {
    wchar_t *w = to_wide(cand);
    bool ok = file_exists_w(w);
    free(w);
    if (ok) snprintf(out, cap, "%s", cand);
    return ok;
}

const char *plat_data_dir(void) {
    static char dir[PLAT_PATH_MAX];
    if (dir[0]) return dir;
    wchar_t w[MAX_PATH];
    char base[PLAT_PATH_MAX];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, w))) to_utf8_buf(w, base, sizeof(base));
    else snprintf(base, sizeof(base), "%s", plat_home_dir());
    snprintf(dir, sizeof(dir), "%s\\ADBuddy", base);
    return dir;
}

bool plat_rename(const char *from, const char *to) {
    wchar_t *wf = to_wide(from), *wt = to_wide(to);
    BOOL ok = MoveFileExW(wf, wt, 0);
    free(wf);
    free(wt);
    return ok != 0;
}

void plat_make_executable(const char *path) { (void)path; }

bool plat_dir_writable(const char *dir) {
    char probe[PLAT_PATH_MAX];
    snprintf(probe, sizeof(probe), "%s\\.adbuddy-write-test-%lu", dir, (unsigned long)GetCurrentProcessId());
    wchar_t *w = to_wide(probe);
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

static void winhttp_error(DWORD code, const wchar_t *host, char *err, size_t cap) {
    char h[256];
    to_utf8_buf(host ? host : L"", h, sizeof(h));
    switch (code) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: snprintf(err, cap, _("Could not find %s - check the internet connection"), h); break;
    case ERROR_WINHTTP_CANNOT_CONNECT:    snprintf(err, cap, _("Could not connect to %s"), h); break;
    case ERROR_WINHTTP_TIMEOUT:           snprintf(err, cap, "%s", _("The connection timed out")); break;
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
        snprintf(err, cap, _("Secure connection to %s failed (error %lu)"), h, (unsigned long)code); break;
    default: snprintf(err, cap, _("Network error %lu"), (unsigned long)code); break;
    }
}

bool plat_http_download(const char *url, const char *destPath, uint64_t expectedSize,
                        PlatHttpProgress progress, void *user, char *err, size_t errCap) {
    bool ok = false;
    HINTERNET ses = NULL, con = NULL, req = NULL;
    FILE *f = NULL;
    wchar_t *wurl = to_wide(url);
    wchar_t host[256] = L"", path[4096] = L"";
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = (DWORD)-1;
    uc.dwUrlPathLength = (DWORD)-1;
    uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc) || uc.dwHostNameLength >= 256 || uc.dwUrlPathLength + uc.dwExtraInfoLength >= 4096) {
        snprintf(err, errCap, _("Invalid address %s"), url);
        goto done;
    }
    wmemcpy(host, uc.lpszHostName, uc.dwHostNameLength);
    host[uc.dwHostNameLength] = 0;
    wmemcpy(path, uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength) wmemcpy(path + uc.dwUrlPathLength, uc.lpszExtraInfo, uc.dwExtraInfoLength);
    path[uc.dwUrlPathLength + uc.dwExtraInfoLength] = 0;
    if (!path[0]) wcscpy(path, L"/");

    ses = WinHttpOpen(L"ADBuddy", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) ses = WinHttpOpen(L"ADBuddy", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { winhttp_error(GetLastError(), host, err, errCap); goto done; }
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(ses, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;   // Windows before 11 / Server 2022
        WinHttpSetOption(ses, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    WinHttpSetTimeouts(ses, 20000, 20000, 30000, 60000);
    con = WinHttpConnect(ses, host, uc.nPort, 0);
    if (!con) { winhttp_error(GetLastError(), host, err, errCap); goto done; }
    req = WinHttpOpenRequest(con, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                             uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!req) { winhttp_error(GetLastError(), host, err, errCap); goto done; }
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, NULL)) {
        winhttp_error(GetLastError(), host, err, errCap);
        goto done;
    }
    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) { snprintf(err, errCap, _("The server answered with HTTP status %lu"), (unsigned long)status); goto done; }
    DWORD clen = 0;
    len = sizeof(clen);
    uint64_t total = expectedSize;
    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &clen, &len, WINHTTP_NO_HEADER_INDEX) && clen)
        total = clen;
    f = plat_fopen(destPath, "wb");
    if (!f) { snprintf(err, errCap, _("Cannot write %s"), destPath); goto done; }
    static char buf[64 * 1024];   // only one download runs at a time
    uint64_t got = 0;
    if (progress && !progress(user, 0, total)) { snprintf(err, errCap, "%s", _("Cancelled")); goto done; }
    for (;;) {
        DWORD n = 0;
        if (!WinHttpReadData(req, buf, sizeof(buf), &n)) { winhttp_error(GetLastError(), host, err, errCap); goto done; }
        if (n == 0) break;
        if (fwrite(buf, 1, n, f) != n) { snprintf(err, errCap, _("Cannot write %s"), destPath); goto done; }
        got += n;
        if (progress && !progress(user, got, total)) { snprintf(err, errCap, "%s", _("Cancelled")); goto done; }
    }
    if (fclose(f) != 0) { f = NULL; snprintf(err, errCap, _("Cannot write %s"), destPath); goto done; }
    f = NULL;
    ok = true;
done:
    if (f) fclose(f);
    if (!ok) plat_remove_file(destPath);
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    free(wurl);
    return ok;
}

bool plat_find_adb(char *out, size_t cap) {
    char cand[PLAT_PATH_MAX];
    const wchar_t *env = _wgetenv(L"ADB");
    if (env && env[0]) {
        to_utf8_buf(env, cand, sizeof(cand));
        if (try_candidate(cand, out, cap)) return true;
    }
    snprintf(cand, sizeof(cand), "%s\\adb.exe", plat_exe_dir());
    if (try_candidate(cand, out, cap)) return true;
    snprintf(cand, sizeof(cand), "%s\\platform-tools\\adb.exe", plat_exe_dir());
    if (try_candidate(cand, out, cap)) return true;
    snprintf(cand, sizeof(cand), "%s\\platform-tools\\adb.exe", plat_data_dir());
    if (try_candidate(cand, out, cap)) return true;

    wchar_t found[MAX_PATH * 2];
    if (SearchPathW(NULL, L"adb.exe", NULL, MAX_PATH * 2, found, NULL) > 0) {
        to_utf8_buf(found, out, cap);
        return true;
    }
    const wchar_t *vars[] = { L"ANDROID_HOME", L"ANDROID_SDK_ROOT" };
    for (int i = 0; i < 2; i++) {
        const wchar_t *v = _wgetenv(vars[i]);
        if (v && v[0]) {
            char base[PLAT_PATH_MAX];
            to_utf8_buf(v, base, sizeof(base));
            snprintf(cand, sizeof(cand), "%s\\platform-tools\\adb.exe", base);
            if (try_candidate(cand, out, cap)) return true;
        }
    }
    const wchar_t *lad = _wgetenv(L"LOCALAPPDATA");
    if (lad) {
        char base[PLAT_PATH_MAX];
        to_utf8_buf(lad, base, sizeof(base));
        snprintf(cand, sizeof(cand), "%s\\Android\\Sdk\\platform-tools\\adb.exe", base);
        if (try_candidate(cand, out, cap)) return true;
        snprintf(cand, sizeof(cand), "%s\\Microsoft\\WinGet\\Links\\adb.exe", base);
        if (try_candidate(cand, out, cap)) return true;
    }
    const char *fixed[] = {
        "C:\\platform-tools\\adb.exe",
        "C:\\adb\\adb.exe",
        "C:\\Android\\platform-tools\\adb.exe",
        "C:\\Program Files (x86)\\Android\\android-sdk\\platform-tools\\adb.exe",
        "C:\\ProgramData\\chocolatey\\bin\\adb.exe",
    };
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) {
        if (try_candidate(fixed[i], out, cap)) return true;
    }
    snprintf(cand, sizeof(cand), "%s\\scoop\\shims\\adb.exe", plat_home_dir());
    if (try_candidate(cand, out, cap)) return true;
    return false;
}

#endif // _WIN32
