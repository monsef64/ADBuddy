// ADBuddy - minimal ADB client speaking the adb server wire protocol directly
// (host services + the SYNC file transfer protocol). The adb server itself is
// started by running `adb start-server` once if it is not reachable.
#ifndef ADBUDDY_ADB_H
#define ADBUDDY_ADB_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "platform.h"

#define ADB_ERR_MAX 512

typedef struct AdbDevice {
    char serial[128];
    char state[32];       // device, unauthorized, offline, recovery, sideload ...
    char model[96];
    char product[64];
    char device[64];
    char transportId[16];
} AdbDevice;

typedef struct AdbEntry {
    char    *name;
    uint32_t mode;        // unix mode bits (S_IFDIR = 0040000 ...)
    uint64_t size;
    int64_t  mtime;
    bool     isDir;
    bool     isLink;
} AdbEntry;

typedef struct AdbConn {
    PlatSocket sock;
    bool       lsV2;
    bool       statV2;
    char       err[ADB_ERR_MAX];
} AdbConn;

// Return false from the callback to cancel the transfer.
typedef bool (*AdbProgressFn)(void *userData, uint64_t bytesThisFile);

#define ADB_MODE_DIR  0040000u
#define ADB_MODE_LNK  0120000u
#define ADB_MODE_REG  0100000u
#define ADB_MODE_FMT  0170000u

void adb_set_server(const char *host, int port);
// Quick TCP probe of the configured adb server (no protocol exchange).
bool adb_server_running(int timeoutMs);
void adb_set_executable(const char *path);
const char *adb_get_executable(void);

// Makes sure the adb server is running; starts it with `adb start-server` if needed.
bool adb_ensure_server(char *err, size_t errCap);
// Returns the number of devices (>=0) or -1 on error.
int  adb_list_devices(AdbDevice *out, int max, char *err, size_t errCap);
// Comma separated device feature list (shell_v2, ls_v2, stat_v2, ...).
bool adb_get_features(const char *serial, char *out, size_t cap, char *err, size_t errCap);

// Runs a shell command; output (stdout+stderr merged) is written to out.
// Returns false on transport errors.
bool adb_shell(const char *serial, const char *cmd, char *out, size_t cap, char *err, size_t errCap);
// Runs a shell command and also captures its exit status.
bool adb_shell_rc(const char *serial, const char *cmd, char *out, size_t cap, int *exitCode, char *err, size_t errCap);

// Opens any device service ("shell:...", "exec:...", "localabstract:NAME", ...)
// and returns the raw stream socket, or PLAT_INVALID_SOCKET with err set.
PlatSocket adb_open_service(const char *serial, const char *service, char *err, size_t errCap);

// SYNC protocol
bool adb_sync_open(AdbConn *c, const char *serial, const char *features);
void adb_sync_close(AdbConn *c);
int  adb_sync_list(AdbConn *c, const char *path, AdbEntry **outEntries);  // -1 on error
void adb_free_entries(AdbEntry *entries, int count);
// stat that follows symlinks when supported by the device (stat_v2).
bool adb_sync_stat(AdbConn *c, const char *path, uint32_t *mode, uint64_t *size, int64_t *mtime, bool *exists);
bool adb_sync_push(AdbConn *c, const char *localPath, const char *remotePath, uint32_t mode,
                   int64_t mtime, AdbProgressFn progress, void *ud);
bool adb_sync_pull(AdbConn *c, const char *remotePath, const char *localPath, AdbProgressFn progress, void *ud);

#endif
