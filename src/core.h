// ADBuddy - background workers: device polling, remote browsing and the
// transfer / install queue. All functions are safe to call from the UI thread.
#ifndef ADBUDDY_CORE_H
#define ADBUDDY_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include "adb.h"
#include "util.h"

#define CORE_MAX_DEVICES 32
#define CORE_MAX_TASKS   256

typedef enum TaskKind {
    TASK_PUSH,
    TASK_PULL,
    TASK_INSTALL,
    TASK_DRAG_EXPORT,   // pull into a temp folder so the files can be dragged to the OS
} TaskKind;

typedef enum TaskState {
    TS_QUEUED,
    TS_RUNNING,
    TS_DONE,
    TS_FAILED,
    TS_CANCELLED,
} TaskState;

enum {
    INSTALL_REPLACE   = 1 << 0,  // -r
    INSTALL_DOWNGRADE = 1 << 1,  // -d
    INSTALL_GRANT     = 1 << 2,  // -g
    INSTALL_TEST      = 1 << 3,  // -t
};

// What to do when a copied item's name is already taken in the destination folder.
typedef enum ConflictChoice {
    CONFLICT_ASK = 0,       // pause the transfer and ask (TaskView.conflict)
    CONFLICT_REPLACE,       // overwrite the file / merge into the folder
    CONFLICT_RENAME,        // use the name the user typed
    CONFLICT_AUTO_RENAME,   // keep both: "name (1).ext"
    CONFLICT_SKIP,
} ConflictChoice;

typedef struct TaskView {
    int       id;
    TaskKind  kind;
    TaskState state;
    char      serial[128];
    char      title[256];
    char      detail[256];
    char      message[512];
    uint64_t  total;
    uint64_t  done;
    double    bytesPerSec;

    // Name clash waiting for core_resolve_conflict (uploads and downloads)
    bool      conflict;
    bool      conflictSrcDir, conflictDstDir;
    char      conflictName[256];      // the name that is taken
    char      conflictSuggest[256];   // a free "name (n)" for auto-rename
    char      conflictDir[512];       // destination folder
    uint64_t  conflictSrcSize, conflictDstSize;
    int64_t   conflictSrcMtime, conflictDstMtime;
    int       conflictLeft;           // top-level items still to come after this one
} TaskView;

typedef struct DeviceInfo {
    bool valid;
    char manufacturer[64];
    char model[96];
    char android[32];
    char sdk[16];
    char abi[32];
} DeviceInfo;

typedef struct ListResult {
    int       requestId;
    char      path[PLAT_PATH_MAX];
    AdbEntry *entries;          // ownership passes to the caller (free with adb_free_entries)
    int       count;
    bool      ok;
    char      error[ADB_ERR_MAX];
} ListResult;

typedef struct QuickResult {
    bool ok;
    bool refresh;               // remote listing should be refreshed
    char message[ADB_ERR_MAX];
} QuickResult;

void core_init(void);
void core_shutdown(void);

// Devices -------------------------------------------------------------------
// Copies the current device list. Returns count. serverOk=false if adb server is unreachable.
int  core_get_devices(AdbDevice *out, int max, bool *serverOk, char *err, size_t errCap);
bool core_get_device_info(const char *serial, DeviceInfo *out);
// Also makes the device thread try to start the adb server with it right away.
void core_set_adb_path(const char *path);
void core_get_adb_path(char *out, size_t cap);

// Remote browsing -----------------------------------------------------------
int  core_request_list(const char *serial, const char *path);
bool core_take_list_result(int requestId, ListResult *out);
void core_request_mkdir(const char *serial, const char *path);
// Storage volumes of a phone (internal storage, SD cards, USB drives), queried in the
// background; core_get_volumes returns 0 until the first answer arrived.
void core_request_volumes(const char *serial);
int  core_get_volumes(const char *serial, PhoneVolume *out, int max);
void core_request_delete(const char *serial, const char *const *paths, int count);
void core_request_rename(const char *serial, const char *from, const char *to);
bool core_take_quick_result(QuickResult *out);

// Transfers -----------------------------------------------------------------
int  core_add_push(const char *serial, const char *const *localPaths, int count, const char *remoteDir);
int  core_add_pull(const char *serial, const char *const *remotePaths, int count, const char *localDir);
// Like core_add_pull, saving source i as names[i] in localDir (e.g. base.apk -> com.app.apk).
int  core_add_pull_as(const char *serial, const char *const *remotePaths, const char *const *names, int count, const char *localDir, const char *title);
int  core_add_install(const char *serial, const char *packagePath, int flags);
int  core_add_drag_export(const char *serial, const char *const *remotePaths, int count);
// Like a drag export, but into `dstDir` (kept after exit): files opened with the default app.
int  core_add_open_export(const char *serial, const char *remotePath, const char *dstDir);

int  core_snapshot_tasks(TaskView *out, int max);     // newest last
bool core_get_task(int id, TaskView *out);
void core_cancel_task(int id);
// Answers a name clash (TaskView.conflict). newName is used by CONFLICT_RENAME;
// applyToAll repeats REPLACE / AUTO_RENAME / SKIP for the rest of the transfer.
void core_resolve_conflict(int id, ConflictChoice choice, const char *newName, bool applyToAll);
void core_clear_finished(void);
// Increments every time a task finishes (used by the UI to refresh listings).
uint32_t core_finished_counter(void);
// For TASK_DRAG_EXPORT: returns the exported local paths (caller frees each + array).
bool core_take_export_paths(int id, char ***paths, int *count);

#endif
