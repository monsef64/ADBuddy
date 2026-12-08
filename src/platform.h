// ADBuddy - platform abstraction layer (threads, sockets, filesystem, processes)
//
// Everything in this header uses UTF-8 encoded paths. The Windows backend
// converts to UTF-16 internally, the POSIX backend passes paths through.
//
// NOTE: this header must stay free of <windows.h> and <raylib.h> so that it can
// be included from every translation unit (raylib and windows.h clash).
#ifndef ADBUDDY_PLATFORM_H
#define ADBUDDY_PLATFORM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#if defined(_WIN32)
  #define PLAT_SEP '\\'
  #define PLAT_SEP_STR "\\"
#else
  #define PLAT_SEP '/'
  #define PLAT_SEP_STR "/"
#endif

#define PLAT_PATH_MAX 2048

// ---------------------------------------------------------------------------
// Threads & synchronisation
// ---------------------------------------------------------------------------
typedef struct PlatMutex PlatMutex;
typedef struct PlatCond PlatCond;
typedef void (*PlatThreadFn)(void *arg);

PlatMutex *plat_mutex_create(void);
void       plat_mutex_destroy(PlatMutex *m);
void       plat_mutex_lock(PlatMutex *m);
void       plat_mutex_unlock(PlatMutex *m);

PlatCond  *plat_cond_create(void);
void       plat_cond_destroy(PlatCond *c);
// Waits until signalled or timeoutMs elapsed. Mutex must be locked.
void       plat_cond_wait(PlatCond *c, PlatMutex *m, int timeoutMs);
void       plat_cond_broadcast(PlatCond *c);

// Starts a detached thread. Returns false on failure.
bool       plat_thread_start(PlatThreadFn fn, void *arg);
void       plat_sleep_ms(int ms);
uint64_t   plat_time_ms(void);          // monotonic milliseconds
int64_t    plat_unix_time(void);        // wall clock seconds since epoch

// ---------------------------------------------------------------------------
// TCP sockets (only what the ADB client needs)
// ---------------------------------------------------------------------------
typedef intptr_t PlatSocket;
#define PLAT_INVALID_SOCKET ((PlatSocket)-1)

bool       plat_net_init(void);
PlatSocket plat_tcp_connect(const char *host, int port, int timeoutMs);
void       plat_sock_set_timeout(PlatSocket s, int ms);
bool       plat_sock_send_all(PlatSocket s, const void *data, size_t len);
bool       plat_sock_recv_all(PlatSocket s, void *data, size_t len);  // exactly len bytes
int        plat_sock_recv_some(PlatSocket s, void *data, size_t cap); // <=0 on EOF/error
void       plat_sock_close(PlatSocket s);
// Unblocks threads waiting in send/recv on s (the socket stays open until closed).
void       plat_sock_shutdown(PlatSocket s);
void       plat_sock_set_nodelay(PlatSocket s, bool on);

// ---------------------------------------------------------------------------
// Filesystem
// ---------------------------------------------------------------------------
typedef struct PlatDirEntry {
    char    *name;      // heap allocated UTF-8 name (no directory part)
    bool     isDir;
    bool     isLink;
    uint64_t size;
    int64_t  mtime;     // unix seconds
} PlatDirEntry;

// Lists a directory. Returns number of entries (>=0) or -1 on error.
// "." and ".." are skipped. On Windows, an empty path lists drive letters.
int   plat_list_dir(const char *path, PlatDirEntry **outEntries);
void  plat_free_dir_entries(PlatDirEntry *entries, int count);

bool  plat_stat(const char *path, bool *isDir, uint64_t *size, int64_t *mtime);
bool  plat_exists(const char *path);
FILE *plat_fopen(const char *path, const char *mode);
bool  plat_mkdir(const char *path);           // single level, true if exists
bool  plat_mkdirs(const char *path);          // recursive
bool  plat_remove_file(const char *path);
bool  plat_remove_tree(const char *path);     // permanent, recursive; symlinks are removed, not followed
// Moves a file or folder to the Recycle Bin (Windows) or the Trash (freedesktop.org
// spec: ~/.local/share/Trash, or .Trash-UID at the top of other drives). Never
// deletes permanently: fails with a message when the location has no trash.
bool  plat_trash(const char *path, char *err, size_t cap);
// TRASHS(windowsText, otherText): picks the message that names this platform's trash
// (both are translated, so the translations can use the right grammar for each).
#if defined(_WIN32)
#define PLAT_TRASH_NAME "Recycle Bin"
#define TRASHS(win, other) (win)
#else
#define PLAT_TRASH_NAME "Trash"
#define TRASHS(win, other) (other)
#endif
bool  plat_set_mtime(const char *path, int64_t mtime);
int64_t plat_ftell64(FILE *f);
int   plat_fseek64(FILE *f, int64_t off, int whence);

const char *plat_home_dir(void);              // user home directory
const char *plat_app_temp_dir(void);          // per-process temp dir (created on demand)
const char *plat_exe_dir(void);               // directory containing the executable
bool  plat_is_root_path(const char *path);    // "/" or "" (Windows: drive list) etc.

// Opens a folder (or file) with the system file manager.
void  plat_open_path(const char *path);

// Per-user configuration directory for ADBuddy (created on demand):
// Windows %APPDATA%\ADBuddy, elsewhere $XDG_CONFIG_HOME/adbuddy or ~/.config/adbuddy.
const char *plat_config_dir(void);

// Per-user folder for files ADBuddy downloads (adb from Google's platform-tools):
// Windows %LOCALAPPDATA%\ADBuddy, elsewhere $XDG_DATA_HOME/adbuddy or
// ~/.local/share/adbuddy. Not created here.
const char *plat_data_dir(void);

// Renames a file or folder (same drive). Fails if `to` exists.
bool  plat_rename(const char *from, const char *to);
// Marks a file executable for everyone who can read it (no-op on Windows).
void  plat_make_executable(const char *path);
// True if new files can be created in the folder.
bool  plat_dir_writable(const char *dir);

// Downloads url (http or https) into destPath, replacing it. progress(user, done,
// total) is called as data arrives (total 0 = unknown size); returning false cancels.
// Windows uses WinHTTP; Linux runs curl, or wget when curl is missing.
typedef bool (*PlatHttpProgress)(void *user, uint64_t done, uint64_t total);
bool  plat_http_download(const char *url, const char *destPath, uint64_t expectedSize,
                         PlatHttpProgress progress, void *user, char *err, size_t errCap);

// Mounted drives / volumes, for the drive picker of the computer panel.
typedef enum PlatDriveKind {
    PLAT_DRIVE_SYSTEM,      // "/" or the Windows system drive
    PLAT_DRIVE_FIXED,       // other internal disks / partitions
    PLAT_DRIVE_REMOVABLE,   // USB sticks, SD cards, external disks
    PLAT_DRIVE_NETWORK,     // NFS / SMB / sshfs / mapped network drives
    PLAT_DRIVE_OPTICAL,     // CD / DVD
} PlatDriveKind;

typedef struct PlatDrive {
    char     path[512];     // mount point ("/media/me/USB") or drive root ("D:\\")
    char     label[128];    // volume label or a readable name
    char     fs[32];        // file system type (ext4, ntfs, vfat, NTFS ...), may be empty
    int      kind;          // PlatDriveKind
    uint64_t total, avail;  // bytes; 0 if unknown
} PlatDrive;

// Returns the number of drives written to out (system drive first).
int   plat_list_drives(PlatDrive *out, int max);
#if !defined(_WIN32)
// The filtering part of plat_list_drives on Linux: picks user-relevant mounts
// from /proc/self/mounts text (no size information). Exposed for unit tests.
int   plat_drives_from_mounts(const char *mountsText, const char *user, PlatDrive *out, int max);
#endif

// ---------------------------------------------------------------------------
// Desktop integration
// ---------------------------------------------------------------------------
// System colour scheme: 1 = dark, 0 = light, -1 = could not be detected.
// Windows: AppsUseLightTheme registry value. Linux: XDG desktop portal,
// GNOME/GTK settings, KDE kdeglobals, GTK_THEME.
int   plat_system_theme(void);
// Asks the window manager to draw the title bar in dark/light style.
void  plat_window_set_dark(void *nativeWindow, bool dark);

// ---------------------------------------------------------------------------
// Processes
// ---------------------------------------------------------------------------
// Runs `exe` with args (NULL terminated, args[0] is NOT the program name).
// Captures combined stdout/stderr into out (optional). Returns exit code,
// or -1 if the process could not be started, -2 on timeout.
int   plat_run_process(const char *exe, const char *const *args,
                       char *out, size_t outCap, int timeoutMs);

// Starts a child process without waiting for it (the separate mirror window).
// args as for plat_run_process. stdin is /dev/null, stdout/stderr are inherited.
typedef struct PlatProcess PlatProcess;
PlatProcess *plat_spawn(const char *exe, const char *const *args);
// True once the process has exited (exit code in *exitCode, -1 if it crashed).
bool  plat_process_poll(PlatProcess *p, int *exitCode);
void  plat_process_kill(PlatProcess *p);
void  plat_process_free(PlatProcess *p);       // does not kill a running process
const char *plat_self_exe(void);               // full path of the running executable

// Locates the adb executable. Order: $ADB, next to our executable,
// platform-tools next to our executable, platform-tools in plat_data_dir() (both
// where the setup helper puts the copy it downloads), PATH, Android SDK default
// locations.
bool  plat_find_adb(char *out, size_t cap);

#endif
