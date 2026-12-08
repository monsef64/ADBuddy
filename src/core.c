// ADBuddy - background workers (device polling, remote browsing, transfers)
#include "core.h"
#include "install.h"
#include "util.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

// ---------------------------------------------------------------------------
// Internal types
// ---------------------------------------------------------------------------
typedef enum QuickOpKind { QOP_LIST, QOP_MKDIR, QOP_DELETE, QOP_RENAME, QOP_VOLUMES } QuickOpKind;

typedef struct QuickOp {
    QuickOpKind kind;
    int   requestId;
    char  serial[128];
    char  path[PLAT_PATH_MAX];
    char  path2[PLAT_PATH_MAX];
    char **paths;
    int   pathCount;
} QuickOp;

typedef struct Task {
    TaskView v;
    char  **srcs;
    int     srcCount;
    char  **names;            // optional destination name per source (downloads)
    char    dst[PLAT_PATH_MAX];
    int     flags;
    volatile bool cancel;
    char  **outPaths;
    int     outCount;
    uint64_t speedMs;
    uint64_t speedBytes;
    // name clashes: standing choice ("apply to all") and the answer being waited for
    int      policy;                  // ConflictChoice, CONFLICT_ASK until "apply to all"
    volatile int decision;            // 0 while waiting
    char     decisionName[256];
} Task;

typedef struct DevCache {
    char       serial[128];
    char       features[1024];
    bool       haveFeatures;
    DeviceInfo info;
    PhoneVolume volumes[PHONE_VOLUMES_MAX];
    int        volumeCount;   // 0 until the first query finished
} DevCache;

#define MAX_QUICK 64
#define MAX_LIST_RESULTS 8
#define MAX_QUICK_RESULTS 16

static struct {
    PlatMutex *mu;
    PlatCond  *cv;
    volatile bool quit;
    volatile bool retryServer;   // core_set_adb_path: try the (new) adb right away

    AdbDevice devices[CORE_MAX_DEVICES];
    int       deviceCount;
    bool      serverOk;
    char      adbErr[ADB_ERR_MAX];
    DevCache  cache[CORE_MAX_DEVICES];
    int       cacheCount;

    QuickOp   quick[MAX_QUICK];
    int       quickCount;
    ListResult listResults[MAX_LIST_RESULTS];
    int       listResultCount;
    QuickResult quickResults[MAX_QUICK_RESULTS];
    int       quickResultCount;
    int       nextRequestId;

    Task     *tasks[CORE_MAX_TASKS];
    int       taskCount;
    int       nextTaskId;
    uint32_t  finishedCounter;
} G;

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    memcpy(d, s, n);
    return d;
}

static char **dup_paths(const char *const *paths, int count) {
    char **out = (char **)calloc((size_t)(count > 0 ? count : 1), sizeof(char *));
    for (int i = 0; i < count; i++) out[i] = xstrdup(paths[i]);
    return out;
}

static void free_paths(char **paths, int count) {
    if (!paths) return;
    for (int i = 0; i < count; i++) free(paths[i]);
    free(paths);
}

// ---------------------------------------------------------------------------
// Device cache (features + info)
// ---------------------------------------------------------------------------
static DevCache *cache_find_locked(const char *serial) {
    for (int i = 0; i < G.cacheCount; i++)
        if (!strcmp(G.cache[i].serial, serial)) return &G.cache[i];
    return NULL;
}

static DevCache *cache_get_or_add_locked(const char *serial) {
    DevCache *c = cache_find_locked(serial);
    if (c) return c;
    if (G.cacheCount == CORE_MAX_DEVICES) {
        memmove(&G.cache[0], &G.cache[1], sizeof(DevCache) * (CORE_MAX_DEVICES - 1));
        G.cacheCount--;
    }
    c = &G.cache[G.cacheCount++];
    memset(c, 0, sizeof(*c));
    str_copy(c->serial, sizeof(c->serial), serial);
    return c;
}

// Returns the device's feature string (fetching it once if necessary).
static void get_features(const char *serial, char *out, size_t cap) {
    plat_mutex_lock(G.mu);
    DevCache *c = cache_find_locked(serial);
    if (c && c->haveFeatures) {
        str_copy(out, cap, c->features);
        plat_mutex_unlock(G.mu);
        return;
    }
    plat_mutex_unlock(G.mu);

    char feats[1024] = { 0 }, err[ADB_ERR_MAX];
    bool ok = adb_get_features(serial, feats, sizeof(feats), err, sizeof(err));
    plat_mutex_lock(G.mu);
    c = cache_get_or_add_locked(serial);
    if (ok) { str_copy(c->features, sizeof(c->features), feats); c->haveFeatures = true; }
    str_copy(out, cap, c->features);
    plat_mutex_unlock(G.mu);
}

static void fetch_device_info(const char *serial) {
    char out[2048], err[ADB_ERR_MAX];
    DeviceInfo info;
    memset(&info, 0, sizeof(info));
    if (adb_shell(serial, "getprop ro.product.manufacturer; getprop ro.product.model; getprop ro.build.version.release; getprop ro.build.version.sdk; getprop ro.product.cpu.abi",
                  out, sizeof(out), err, sizeof(err))) {
        char *save = NULL;
        char *fields[5] = { 0 };
        int i = 0;
        // keep empty lines: split manually
        char *p = out;
        while (i < 5 && p) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = 0;
            fields[i++] = p;
            p = nl ? nl + 1 : NULL;
        }
        (void)save;
        if (fields[0]) { str_trim(fields[0]); str_copy(info.manufacturer, sizeof(info.manufacturer), fields[0]); }
        if (fields[1]) { str_trim(fields[1]); str_copy(info.model, sizeof(info.model), fields[1]); }
        if (fields[2]) { str_trim(fields[2]); str_copy(info.android, sizeof(info.android), fields[2]); }
        if (fields[3]) { str_trim(fields[3]); str_copy(info.sdk, sizeof(info.sdk), fields[3]); }
        if (fields[4]) { str_trim(fields[4]); str_copy(info.abi, sizeof(info.abi), fields[4]); }
        info.valid = true;
    }
    plat_mutex_lock(G.mu);
    DevCache *c = cache_get_or_add_locked(serial);
    c->info = info;
    plat_mutex_unlock(G.mu);
}

// ---------------------------------------------------------------------------
// Device polling thread
// ---------------------------------------------------------------------------
static void device_thread(void *arg) {
    (void)arg;
    uint64_t lastServerAttempt = 0;
    while (!G.quit) {
        char err[ADB_ERR_MAX] = { 0 };
        AdbDevice devs[CORE_MAX_DEVICES];
        int n = -1;

        bool serverOk = true;
        if (!adb_server_running(400)) {
            serverOk = false;
            uint64_t now = plat_time_ms();
            if (now - lastServerAttempt > 8000 || lastServerAttempt == 0 || G.retryServer) {
                lastServerAttempt = now;
                G.retryServer = false;
                serverOk = adb_ensure_server(err, sizeof(err));
            } else {
                str_copy(err, sizeof(err), _("adb server is not running"));
            }
        }
        if (serverOk) n = adb_list_devices(devs, CORE_MAX_DEVICES, err, sizeof(err));

        // find devices that need their info fetched
        char needInfo[CORE_MAX_DEVICES][128];
        int needCount = 0;

        plat_mutex_lock(G.mu);
        G.serverOk = serverOk && n >= 0;
        str_copy(G.adbErr, sizeof(G.adbErr), err);
        if (n >= 0) {
            memcpy(G.devices, devs, sizeof(AdbDevice) * (size_t)n);
            G.deviceCount = n;
            for (int i = 0; i < n; i++) {
                if (strcmp(devs[i].state, "device") != 0) continue;
                DevCache *c = cache_find_locked(devs[i].serial);
                if (!c || !c->info.valid) str_copy(needInfo[needCount++], 128, devs[i].serial);
            }
        } else {
            G.deviceCount = 0;
        }
        plat_mutex_unlock(G.mu);

        for (int i = 0; i < needCount && !G.quit; i++) {
            char feats[1024];
            get_features(needInfo[i], feats, sizeof(feats));
            fetch_device_info(needInfo[i]);
        }

        plat_mutex_lock(G.mu);
        if (!G.quit) plat_cond_wait(G.cv, G.mu, serverOk ? 1500 : 3000);
        plat_mutex_unlock(G.mu);
    }
}

// ---------------------------------------------------------------------------
// Remote browsing (quick operations)
// ---------------------------------------------------------------------------
static int entry_cmp(const void *a, const void *b) {
    const AdbEntry *x = (const AdbEntry *)a, *y = (const AdbEntry *)b;
    if (x->isDir != y->isDir) return x->isDir ? -1 : 1;
    return str_cmp_natural_ci(x->name, y->name);
}

static void push_quick_result(bool ok, bool refresh, const char *msg) {
    plat_mutex_lock(G.mu);
    if (G.quickResultCount == MAX_QUICK_RESULTS) {
        memmove(&G.quickResults[0], &G.quickResults[1], sizeof(QuickResult) * (MAX_QUICK_RESULTS - 1));
        G.quickResultCount--;
    }
    QuickResult *r = &G.quickResults[G.quickResultCount++];
    r->ok = ok;
    r->refresh = refresh;
    str_copy(r->message, sizeof(r->message), msg);
    plat_mutex_unlock(G.mu);
}

static void do_list(QuickOp *op) {
    ListResult res;
    memset(&res, 0, sizeof(res));
    res.requestId = op->requestId;
    str_copy(res.path, sizeof(res.path), op->path);

    char feats[1024];
    get_features(op->serial, feats, sizeof(feats));
    AdbConn c;
    if (!adb_sync_open(&c, op->serial, feats)) {
        str_copy(res.error, sizeof(res.error), c.err);
    } else {
        // make sure the path exists and is a directory
        uint32_t mode = 0; bool exists = false;
        char listPath[PLAT_PATH_MAX];
        str_copy(listPath, sizeof(listPath), op->path);
        if (adb_sync_stat(&c, op->path, &mode, NULL, NULL, &exists) && exists &&
            (mode & ADB_MODE_FMT) != ADB_MODE_DIR && (mode & ADB_MODE_FMT) != ADB_MODE_LNK) {
            snprintf(res.error, sizeof(res.error), _("Not a directory: %s"), op->path);
        } else if (c.sock != PLAT_INVALID_SOCKET && c.statV2 && !exists) {
            snprintf(res.error, sizeof(res.error), _("No such directory (or permission denied): %s"), op->path);
        } else {
            // symlinked dirs (e.g. /sdcard) must be listed with a trailing slash
            size_t L = strlen(listPath);
            if (L > 1 && listPath[L - 1] != '/' && L + 1 < sizeof(listPath)) { listPath[L] = '/'; listPath[L + 1] = 0; }
            int n = adb_sync_list(&c, listPath, &res.entries);
            if (n < 0) {
                str_copy(res.error, sizeof(res.error), c.err);
            } else {
                res.count = n;
                res.ok = true;
                // resolve symlinks so that links to directories are navigable
                for (int i = 0; i < n && c.sock != PLAT_INVALID_SOCKET; i++) {
                    if (!res.entries[i].isLink) continue;
                    char full[PLAT_PATH_MAX];
                    path_join_remote(full, sizeof(full), op->path, res.entries[i].name);
                    uint32_t m = 0; uint64_t sz = 0; bool ex = false;
                    if (c.statV2) {
                        if (adb_sync_stat(&c, full, &m, &sz, NULL, &ex) && ex) {
                            res.entries[i].isDir = (m & ADB_MODE_FMT) == ADB_MODE_DIR;
                            if (!res.entries[i].isDir) res.entries[i].size = sz;
                        }
                    } else {
                        // Without stat_v2 we cannot follow links; assume links are directories
                        // (true for the common /sdcard, /etc ... cases). Opening a file link will
                        // simply show an error.
                        res.entries[i].isDir = true;
                    }
                }
                qsort(res.entries, (size_t)n, sizeof(AdbEntry), entry_cmp);
                if (n == 0 && !exists && !c.statV2) {
                    // v1 stat could not tell; an empty listing of a missing dir is fine
                }
            }
        }
        adb_sync_close(&c);
    }
    if (!res.ok && !res.error[0]) str_copy(res.error, sizeof(res.error), _("Failed to list directory"));

    plat_mutex_lock(G.mu);
    if (G.listResultCount == MAX_LIST_RESULTS) {
        adb_free_entries(G.listResults[0].entries, G.listResults[0].count);
        memmove(&G.listResults[0], &G.listResults[1], sizeof(ListResult) * (MAX_LIST_RESULTS - 1));
        G.listResultCount--;
    }
    G.listResults[G.listResultCount++] = res;
    plat_mutex_unlock(G.mu);
}

static void do_quick(QuickOp *op) {
    char cmd[16384], out[4096], err[ADB_ERR_MAX];
    int rc = -1;
    switch (op->kind) {
    case QOP_LIST:
        do_list(op);
        return;
    case QOP_VOLUMES: {
        char vout[8192];
        PhoneVolume vols[PHONE_VOLUMES_MAX];
        int n = parse_phone_volumes(adb_shell(op->serial, PHONE_VOLUMES_CMD, vout, sizeof(vout), err, sizeof(err)) ? vout : "", vols,
                                    PHONE_VOLUMES_MAX);
        plat_mutex_lock(G.mu);
        DevCache *dc = cache_get_or_add_locked(op->serial);
        if (dc) { memcpy(dc->volumes, vols, sizeof(PhoneVolume) * (size_t)n); dc->volumeCount = n; }
        plat_mutex_unlock(G.mu);
        return;
    }
    case QOP_MKDIR:
        str_copy(cmd, sizeof(cmd), "mkdir -p");
        shell_append_arg(cmd, sizeof(cmd), op->path);
        if (!adb_shell_rc(op->serial, cmd, out, sizeof(out), &rc, err, sizeof(err))) { push_quick_result(false, false, err); return; }
        if (rc != 0) { char m[ADB_ERR_MAX]; snprintf(m, sizeof(m), _("Create folder failed: %s"), out[0] ? out : _("unknown error")); push_quick_result(false, true, m); return; }
        { char m[ADB_ERR_MAX]; snprintf(m, sizeof(m), _("Created folder %s"), path_basename(op->path)); push_quick_result(true, true, m); }
        return;
    case QOP_RENAME:
        str_copy(cmd, sizeof(cmd), "mv");
        shell_append_arg(cmd, sizeof(cmd), op->path);
        shell_append_arg(cmd, sizeof(cmd), op->path2);
        if (!adb_shell_rc(op->serial, cmd, out, sizeof(out), &rc, err, sizeof(err))) { push_quick_result(false, false, err); return; }
        if (rc != 0) { char m[ADB_ERR_MAX]; snprintf(m, sizeof(m), _("Rename failed: %s"), out[0] ? out : _("unknown error")); push_quick_result(false, true, m); return; }
        push_quick_result(true, true, _("Renamed"));
        return;
    case QOP_DELETE: {
        int failed = 0;
        char lastErr[1024] = { 0 };
        int i = 0;
        while (i < op->pathCount) {
            str_copy(cmd, sizeof(cmd), "rm -rf");
            int batch = 0;
            while (i < op->pathCount && strlen(cmd) + strlen(op->paths[i]) + 8 < sizeof(cmd) - 64 && batch < 64) {
                shell_append_arg(cmd, sizeof(cmd), op->paths[i]);
                i++; batch++;
            }
            if (batch == 0) { i++; failed++; continue; }
            if (!adb_shell_rc(op->serial, cmd, out, sizeof(out), &rc, err, sizeof(err))) { str_copy(lastErr, sizeof(lastErr), err); failed += batch; continue; }
            if (rc != 0) { str_copy(lastErr, sizeof(lastErr), out); failed += batch; }
        }
        char m[ADB_ERR_MAX];
        if (failed) snprintf(m, sizeof(m), _("Delete failed: %s"), lastErr[0] ? lastErr : _("unknown error"));
        else snprintf(m, sizeof(m), _n("Deleted %d item", "Deleted %d items", op->pathCount), op->pathCount);
        push_quick_result(failed == 0, true, m);
        return;
    }
    }
}

static void quick_thread(void *arg) {
    (void)arg;
    while (!G.quit) {
        QuickOp op;
        bool have = false;
        plat_mutex_lock(G.mu);
        while (!G.quit && G.quickCount == 0) plat_cond_wait(G.cv, G.mu, 500);
        if (G.quickCount > 0) {
            // Collapse multiple pending LIST requests: keep only the newest one.
            op = G.quick[0];
            memmove(&G.quick[0], &G.quick[1], sizeof(QuickOp) * (size_t)(G.quickCount - 1));
            G.quickCount--;
            have = true;
            if (op.kind == QOP_LIST) {
                for (int i = 0; i < G.quickCount; i++) {
                    if (G.quick[i].kind == QOP_LIST && !strcmp(G.quick[i].serial, op.serial)) { have = false; break; }
                }
            }
        }
        plat_mutex_unlock(G.mu);
        if (!have) continue;
        do_quick(&op);
        free_paths(op.paths, op.pathCount);
    }
}

static int enqueue_quick(QuickOp *op) {
    plat_mutex_lock(G.mu);
    op->requestId = ++G.nextRequestId;
    if (G.quickCount == MAX_QUICK) {
        free_paths(G.quick[0].paths, G.quick[0].pathCount);
        memmove(&G.quick[0], &G.quick[1], sizeof(QuickOp) * (MAX_QUICK - 1));
        G.quickCount--;
    }
    G.quick[G.quickCount++] = *op;
    int id = op->requestId;
    plat_cond_broadcast(G.cv);
    plat_mutex_unlock(G.mu);
    return id;
}

// ---------------------------------------------------------------------------
// Transfers
// ---------------------------------------------------------------------------
typedef struct XferItem {
    char    *local;
    char    *remote;
    uint64_t size;
    int64_t  mtime;
    bool     isDir;
} XferItem;

typedef struct XferList {
    XferItem *items;
    int       count, cap;
    uint64_t  totalBytes;
    int       fileCount;
} XferList;

static void xl_add(XferList *l, const char *local, const char *remote, uint64_t size, int64_t mtime, bool isDir) {
    if (l->count == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->items = (XferItem *)realloc(l->items, sizeof(XferItem) * (size_t)l->cap);
    }
    XferItem *it = &l->items[l->count++];
    it->local = xstrdup(local);
    it->remote = xstrdup(remote);
    it->size = size;
    it->mtime = mtime;
    it->isDir = isDir;
    if (!isDir) { l->totalBytes += size; l->fileCount++; }
}

static void xl_free(XferList *l) {
    for (int i = 0; i < l->count; i++) { free(l->items[i].local); free(l->items[i].remote); }
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static void task_set_detail(Task *t, const char *detail) {
    plat_mutex_lock(G.mu);
    str_copy(t->v.detail, sizeof(t->v.detail), detail);
    plat_mutex_unlock(G.mu);
}

static void task_set_progress(Task *t, uint64_t done, uint64_t total) {
    plat_mutex_lock(G.mu);
    uint64_t now = plat_time_ms();
    t->v.done = done;
    if (total) t->v.total = total;
    if (t->speedMs == 0) { t->speedMs = now; t->speedBytes = done; }
    else if (now - t->speedMs >= 500) {
        double inst = (double)(done - t->speedBytes) * 1000.0 / (double)(now - t->speedMs);
        if (done < t->speedBytes) inst = 0;
        t->v.bytesPerSec = t->v.bytesPerSec <= 0 ? inst : t->v.bytesPerSec * 0.6 + inst * 0.4;
        t->speedMs = now;
        t->speedBytes = done;
    }
    plat_mutex_unlock(G.mu);
}

typedef struct ProgressCtx { Task *t; uint64_t base; } ProgressCtx;

static bool progress_cb(void *ud, uint64_t bytesThisFile) {
    ProgressCtx *p = (ProgressCtx *)ud;
    task_set_progress(p->t, p->base + bytesThisFile, 0);
    return !p->t->cancel;
}

static void collect_local(XferList *l, const char *local, const char *remote, int depth) {
    bool isDir = false; uint64_t size = 0; int64_t mtime = 0;
    if (!plat_stat(local, &isDir, &size, &mtime)) return;
    if (!isDir) { xl_add(l, local, remote, size, mtime, false); return; }
    xl_add(l, local, remote, 0, mtime, true);
    if (depth > 48) return;
    PlatDirEntry *entries = NULL;
    int n = plat_list_dir(local, &entries);
    for (int i = 0; i < n; i++) {
        char cl[PLAT_PATH_MAX], cr[PLAT_PATH_MAX];
        path_join_local(cl, sizeof(cl), local, entries[i].name);
        path_join_remote(cr, sizeof(cr), remote, entries[i].name);
        if (entries[i].isDir && entries[i].isLink) continue;   // don't follow directory links
        collect_local(l, cl, cr, depth + 1);
    }
    plat_free_dir_entries(entries, n);
}

static bool reopen_if_needed(AdbConn *c, const char *serial, const char *feats) {
    if (c->sock != PLAT_INVALID_SOCKET) return true;
    return adb_sync_open(c, serial, feats);
}

static void finish_task(Task *t, TaskState st, const char *msg) {
    plat_mutex_lock(G.mu);
    t->v.state = st;
    str_copy(t->v.message, sizeof(t->v.message), msg);
    t->v.detail[0] = 0;
    G.finishedCounter++;
    plat_mutex_unlock(G.mu);
}

// ---------------------------------------------------------------------------
// Name clashes
// ---------------------------------------------------------------------------
typedef struct DstProbe {
    AdbConn *conn;      // remote destination (uploads); NULL = local folder
} DstProbe;

static bool dst_stat(DstProbe *pr, const char *path, bool *isDir, uint64_t *size, int64_t *mtime) {
    *isDir = false; *size = 0; *mtime = 0;
    if (!pr->conn) return plat_stat(path, isDir, size, mtime);
    if (pr->conn->sock == PLAT_INVALID_SOCKET) return false;
    uint32_t mode = 0; bool exists = false;
    if (!adb_sync_stat(pr->conn, path, &mode, size, mtime, &exists) || !exists) return false;
    *isDir = (mode & ADB_MODE_FMT) == ADB_MODE_DIR;
    if ((mode & ADB_MODE_FMT) == ADB_MODE_LNK) *isDir = true;   // v1 stat: /sdcard-style links are folders
    return true;
}

static void dst_join(const DstProbe *pr, char *out, size_t cap, const char *dir, const char *name) {
    if (pr->conn) path_join_remote(out, cap, dir, name);
    else path_join_local(out, cap, dir, name);
}

// Picks the name a top-level item is written under in `dir`. Returns false to skip it
// (or when the task was cancelled while asking).
static bool settle_name(Task *t, DstProbe *pr, const char *dir, const char *name, bool srcIsDir, uint64_t srcSize,
                        int64_t srcMtime, int left, char *out, size_t cap) {
    str_copy(out, cap, name);
    for (int round = 0; round < 32 && !t->cancel; round++) {
        char full[PLAT_PATH_MAX];
        dst_join(pr, full, sizeof(full), dir, out);
        bool dIsDir; uint64_t dSize; int64_t dMtime;
        if (!dst_stat(pr, full, &dIsDir, &dSize, &dMtime)) return true;   // free
        char suggest[256] = { 0 };
        for (int n = 1; n < 1000; n++) {
            char cand[256], cf[PLAT_PATH_MAX];
            bool cd; uint64_t cs; int64_t cm;
            name_numbered(out, srcIsDir, n, cand, sizeof(cand));
            dst_join(pr, cf, sizeof(cf), dir, cand);
            if (!dst_stat(pr, cf, &cd, &cs, &cm)) { str_copy(suggest, sizeof(suggest), cand); break; }
        }
        bool typeClash = dIsDir != srcIsDir;
        int choice = t->policy;
        char typed[256] = { 0 };
        if (choice == CONFLICT_ASK) {
            plat_mutex_lock(G.mu);
            TaskView *v = &t->v;
            v->conflict = true;
            v->conflictSrcDir = srcIsDir;
            v->conflictDstDir = dIsDir;
            str_copy(v->conflictName, sizeof(v->conflictName), out);
            str_copy(v->conflictSuggest, sizeof(v->conflictSuggest), suggest);
            str_copy(v->conflictDir, sizeof(v->conflictDir), dir);
            v->conflictSrcSize = srcSize; v->conflictDstSize = dSize;
            v->conflictSrcMtime = srcMtime; v->conflictDstMtime = dMtime;
            v->conflictLeft = left;
            str_copy(v->detail, sizeof(v->detail), _("Waiting for your choice: the name is already taken"));
            t->decision = 0;
            plat_mutex_unlock(G.mu);
            while (!t->cancel && !G.quit && t->decision == 0) plat_sleep_ms(20);
            plat_mutex_lock(G.mu);
            v->conflict = false;
            v->detail[0] = 0;
            choice = t->decision;
            str_copy(typed, sizeof(typed), t->decisionName);
            plat_mutex_unlock(G.mu);
            if (t->cancel || G.quit) return false;
        }
        if (choice == CONFLICT_REPLACE && typeClash) choice = CONFLICT_AUTO_RENAME;   // a file can't replace a folder
        switch (choice) {
        case CONFLICT_REPLACE: return true;
        case CONFLICT_AUTO_RENAME:
            if (!suggest[0]) return false;
            str_copy(out, cap, suggest);
            return true;
        case CONFLICT_RENAME:
            if (!is_valid_filename(typed)) return false;
            str_copy(out, cap, typed);
            break;   // check the new name too
        default: return false;   // skip
        }
    }
    return false;
}

static void append_skipped(char *msg, size_t cap, int skipped) {
    if (!skipped) return;
    size_t n = strlen(msg);
    if (n) snprintf(msg + n, cap - n, _n(", skipped %d existing item", ", skipped %d existing items", skipped), skipped);
    else snprintf(msg, cap, _n("Nothing copied: skipped %d existing item", "Nothing copied: skipped %d existing items", skipped), skipped);
}

static void run_push(Task *t) {
    char feats[1024];
    get_features(t->v.serial, feats, sizeof(feats));
    task_set_detail(t, _("Scanning files..."));
    XferList l;
    memset(&l, 0, sizeof(l));
    AdbConn sc;   // checks for names that are already taken on the phone
    bool scOk = adb_sync_open(&sc, t->v.serial, feats);
    DstProbe probe = { &sc };
    int skipped = 0;
    for (int i = 0; i < t->srcCount && !t->cancel; i++) {
        char remote[PLAT_PATH_MAX], name[256];
        bool isDir = false; uint64_t size = 0; int64_t mtime = 0;
        if (!plat_stat(t->srcs[i], &isDir, &size, &mtime)) continue;
        if (scOk && !settle_name(t, &probe, t->dst, path_basename(t->srcs[i]), isDir, size, mtime, t->srcCount - i - 1, name, sizeof(name))) {
            skipped++;
            continue;
        }
        if (!scOk) str_copy(name, sizeof(name), path_basename(t->srcs[i]));
        path_join_remote(remote, sizeof(remote), t->dst, name);
        collect_local(&l, t->srcs[i], remote, 0);
    }
    if (scOk) adb_sync_close(&sc);
    task_set_progress(t, 0, l.totalBytes ? l.totalBytes : 1);

    // create directories (needed for empty folders; SEND creates parents itself)
    char cmd[8192], out[2048], err[ADB_ERR_MAX];
    int dirIdx = 0;
    while (dirIdx < l.count) {
        str_copy(cmd, sizeof(cmd), "mkdir -p");
        int batch = 0;
        while (dirIdx < l.count) {
            XferItem *it = &l.items[dirIdx];
            if (!it->isDir) { dirIdx++; continue; }
            if (strlen(cmd) + strlen(it->remote) + 8 >= sizeof(cmd) - 64) break;
            shell_append_arg(cmd, sizeof(cmd), it->remote);
            dirIdx++; batch++;
        }
        if (batch) { int rc; adb_shell_rc(t->v.serial, cmd, out, sizeof(out), &rc, err, sizeof(err)); }
        else break;
    }

    AdbConn c;
    memset(&c, 0, sizeof(c));
    c.sock = PLAT_INVALID_SOCKET;
    uint64_t base = 0;
    int failed = 0, doneFiles = 0;
    char firstErr[ADB_ERR_MAX] = { 0 };
    for (int i = 0; i < l.count && !t->cancel; i++) {
        XferItem *it = &l.items[i];
        if (it->isDir) continue;
        char detail[256];
        snprintf(detail, sizeof(detail), "%s  (%d/%d)", path_basename(it->local), doneFiles + 1, l.fileCount);
        task_set_detail(t, detail);
        if (!reopen_if_needed(&c, t->v.serial, feats)) {
            if (!firstErr[0]) str_copy(firstErr, sizeof(firstErr), c.err);
            failed++;
            base += it->size;
            continue;
        }
        ProgressCtx pc = { t, base };
        if (!adb_sync_push(&c, it->local, it->remote, 0100644, it->mtime, progress_cb, &pc)) {
            if (t->cancel) break;
            if (!firstErr[0]) snprintf(firstErr, sizeof(firstErr), "%s: %s", path_basename(it->local), c.err);
            failed++;
        }
        base += it->size;
        doneFiles++;
        task_set_progress(t, base, 0);
    }
    adb_sync_close(&c);

    char msg[512];
    if (t->cancel) finish_task(t, TS_CANCELLED, _("Cancelled"));
    else if (failed) { snprintf(msg, sizeof(msg), _n("%d of %d file failed - %s", "%d of %d files failed - %s", l.fileCount), failed, l.fileCount, firstErr); finish_task(t, TS_FAILED, msg); }
    else {
        char sz[32];
        fmt_size(l.totalBytes, sz, sizeof(sz));
        msg[0] = 0;
        if (l.count || !skipped) snprintf(msg, sizeof(msg), _n("Copied %d file (%s) to %s", "Copied %d files (%s) to %s", l.fileCount), l.fileCount, sz, t->dst);
        append_skipped(msg, sizeof(msg), skipped);
        finish_task(t, TS_DONE, msg);
    }
    xl_free(&l);
}

static void collect_remote(AdbConn *c, XferList *l, const char *remote, const char *local, int depth) {
    xl_add(l, local, remote, 0, 0, true);
    if (depth > 32 || c->sock == PLAT_INVALID_SOCKET) return;
    char listPath[PLAT_PATH_MAX];
    snprintf(listPath, sizeof(listPath), "%s/", remote);
    AdbEntry *entries = NULL;
    int n = adb_sync_list(c, listPath, &entries);
    for (int i = 0; i < n; i++) {
        char cr[PLAT_PATH_MAX], cl[PLAT_PATH_MAX];
        path_join_remote(cr, sizeof(cr), remote, entries[i].name);
        path_join_local(cl, sizeof(cl), local, entries[i].name);
        bool isDir = entries[i].isDir;
        uint64_t size = entries[i].size;
        if (entries[i].isLink) {
            // copy what the link points to, but don't descend into linked directories (loops)
            uint32_t m = 0; uint64_t sz = 0; bool ex = false;
            if (c->statV2 && adb_sync_stat(c, cr, &m, &sz, NULL, &ex) && ex) {
                if ((m & ADB_MODE_FMT) == ADB_MODE_DIR) continue;
                size = sz;
            } else continue;
        }
        if (isDir) collect_remote(c, l, cr, cl, depth + 1);
        else xl_add(l, cl, cr, size, entries[i].mtime, false);
    }
    adb_free_entries(entries, n);
}

static void run_pull(Task *t, bool exportForDrag) {
    char feats[1024];
    get_features(t->v.serial, feats, sizeof(feats));
    task_set_detail(t, _("Scanning files..."));

    char dstDir[PLAT_PATH_MAX];
    if (exportForDrag && t->dst[0]) {
        // "open with the default app": a folder that outlives this process
        str_copy(dstDir, sizeof(dstDir), t->dst);
        plat_mkdirs(dstDir);
    } else if (exportForDrag) {
        snprintf(dstDir, sizeof(dstDir), "%s%sdrag-%d", plat_app_temp_dir(), PLAT_SEP_STR, t->v.id);
        plat_remove_tree(dstDir);
        plat_mkdirs(dstDir);
    } else {
        str_copy(dstDir, sizeof(dstDir), t->dst);
    }

    AdbConn c;
    if (!adb_sync_open(&c, t->v.serial, feats)) { finish_task(t, TS_FAILED, c.err); return; }

    XferList l;
    memset(&l, 0, sizeof(l));
    char **tops = (char **)calloc((size_t)t->srcCount + 1, sizeof(char *));
    int topCount = 0, skipped = 0;
    DstProbe localDst = { NULL };   // local destination
    for (int i = 0; i < t->srcCount && !t->cancel; i++) {
        const char *src = t->srcs[i];
        char local[PLAT_PATH_MAX];
        uint32_t mode = 0; uint64_t size = 0; int64_t mtime = 0; bool exists = false;
        if (!reopen_if_needed(&c, t->v.serial, feats)) break;
        if (!adb_sync_stat(&c, src, &mode, &size, &mtime, &exists) || !exists) {
            // v1 STAT is lstat: links show as links. Try listing it as a directory.
            if (!exists) continue;
        }
        bool isDir = (mode & ADB_MODE_FMT) == ADB_MODE_DIR;
        if ((mode & ADB_MODE_FMT) == ADB_MODE_LNK) {
            AdbEntry *probe = NULL;
            char lp[PLAT_PATH_MAX];
            snprintf(lp, sizeof(lp), "%s/", src);
            int n = adb_sync_list(&c, lp, &probe);
            isDir = n > 0;
            adb_free_entries(probe, n);
        }
        char name[256];
        const char *want = t->names && t->names[i] ? t->names[i] : path_basename(src);
        str_copy(name, sizeof(name), want);
        if (!exportForDrag && !settle_name(t, &localDst, dstDir, want, isDir, size, mtime, t->srcCount - i - 1, name, sizeof(name))) {
            skipped++;
            continue;
        }
        path_join_local(local, sizeof(local), dstDir, name);
        if (isDir) collect_remote(&c, &l, src, local, 0);
        else xl_add(&l, local, src, size, mtime, false);
        tops[topCount++] = xstrdup(local);
    }
    task_set_progress(t, 0, l.totalBytes ? l.totalBytes : 1);

    uint64_t base = 0;
    int failed = 0, doneFiles = 0;
    char firstErr[ADB_ERR_MAX] = { 0 };
    for (int i = 0; i < l.count && !t->cancel; i++) {
        XferItem *it = &l.items[i];
        if (it->isDir) { plat_mkdirs(it->local); continue; }
        char detail[256];
        snprintf(detail, sizeof(detail), "%s  (%d/%d)", path_basename(it->remote), doneFiles + 1, l.fileCount);
        task_set_detail(t, detail);
        if (!reopen_if_needed(&c, t->v.serial, feats)) {
            if (!firstErr[0]) str_copy(firstErr, sizeof(firstErr), c.err);
            failed++;
            base += it->size;
            continue;
        }
        ProgressCtx pc = { t, base };
        if (!adb_sync_pull(&c, it->remote, it->local, progress_cb, &pc)) {
            if (t->cancel) break;
            if (!firstErr[0]) snprintf(firstErr, sizeof(firstErr), "%s: %s", path_basename(it->remote), c.err);
            failed++;
        } else if (it->mtime > 0) {
            plat_set_mtime(it->local, it->mtime);
        }
        base += it->size;
        doneFiles++;
        task_set_progress(t, base, 0);
    }
    adb_sync_close(&c);

    char msg[512];
    if (t->cancel) {
        finish_task(t, TS_CANCELLED, _("Cancelled"));
        free_paths(tops, topCount);
    } else if (failed) {
        snprintf(msg, sizeof(msg), _n("%d of %d file failed - %s", "%d of %d files failed - %s", l.fileCount), failed, l.fileCount, firstErr);
        finish_task(t, TS_FAILED, msg);
        free_paths(tops, topCount);
    } else {
        char sz[32];
        fmt_size(l.totalBytes, sz, sizeof(sz));
        if (exportForDrag) snprintf(msg, sizeof(msg), _n("Ready to drop: %d file (%s)", "Ready to drop: %d files (%s)", l.fileCount), l.fileCount, sz);
        else {
            msg[0] = 0;
            if (l.count || !skipped) snprintf(msg, sizeof(msg), _n("Copied %d file (%s) to %s", "Copied %d files (%s) to %s", l.fileCount), l.fileCount, sz, dstDir);
            append_skipped(msg, sizeof(msg), skipped);
        }
        plat_mutex_lock(G.mu);
        if (exportForDrag) { t->outPaths = tops; t->outCount = topCount; tops = NULL; }
        plat_mutex_unlock(G.mu);
        if (tops) free_paths(tops, topCount);
        finish_task(t, TS_DONE, msg);
    }
    xl_free(&l);
}

static void inst_set_detail(void *ud, const char *d) { task_set_detail((Task *)ud, d); }
static void inst_set_progress(void *ud, uint64_t done, uint64_t total) { task_set_progress((Task *)ud, done, total); }
static bool inst_cancelled(void *ud) { return ((Task *)ud)->cancel; }

static void run_install(Task *t) {
    char feats[1024];
    get_features(t->v.serial, feats, sizeof(feats));
    InstallCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.taskId = t->v.id;
    ctx.serial = t->v.serial;
    ctx.features = feats;
    ctx.path = t->srcs[0];
    ctx.flags = t->flags;
    ctx.set_detail = inst_set_detail;
    ctx.set_progress = inst_set_progress;
    ctx.is_cancelled = inst_cancelled;
    ctx.ud = t;
    bool ok = install_run(&ctx);
    if (t->cancel) finish_task(t, TS_CANCELLED, ctx.message[0] ? ctx.message : _("Cancelled"));
    else finish_task(t, ok ? TS_DONE : TS_FAILED, ctx.message);
}

static void transfer_thread(void *arg) {
    (void)arg;
    while (!G.quit) {
        Task *t = NULL;
        plat_mutex_lock(G.mu);
        for (int i = 0; i < G.taskCount; i++) {
            if (G.tasks[i]->v.state == TS_QUEUED) { t = G.tasks[i]; break; }
        }
        if (!t) {
            plat_cond_wait(G.cv, G.mu, 500);
            plat_mutex_unlock(G.mu);
            continue;
        }
        if (t->cancel) {
            t->v.state = TS_CANCELLED;
            str_copy(t->v.message, sizeof(t->v.message), _("Cancelled"));
            G.finishedCounter++;
            plat_mutex_unlock(G.mu);
            continue;
        }
        t->v.state = TS_RUNNING;
        plat_mutex_unlock(G.mu);

        switch (t->v.kind) {
        case TASK_PUSH: run_push(t); break;
        case TASK_PULL: run_pull(t, false); break;
        case TASK_DRAG_EXPORT: run_pull(t, true); break;
        case TASK_INSTALL: run_install(t); break;
        }
    }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void core_init(void) {
    memset(&G, 0, sizeof(G));
    G.mu = plat_mutex_create();
    G.cv = plat_cond_create();
    plat_net_init();
    plat_thread_start(device_thread, NULL);
    plat_thread_start(quick_thread, NULL);
    plat_thread_start(transfer_thread, NULL);
}

void core_shutdown(void) {
    plat_mutex_lock(G.mu);
    G.quit = true;
    for (int i = 0; i < G.taskCount; i++) G.tasks[i]->cancel = true;
    plat_cond_broadcast(G.cv);
    plat_mutex_unlock(G.mu);
    // give workers a moment to notice; the temp folder is removed regardless
    plat_sleep_ms(100);
    plat_remove_tree(plat_app_temp_dir());
}

int core_get_devices(AdbDevice *out, int max, bool *serverOk, char *err, size_t errCap) {
    plat_mutex_lock(G.mu);
    int n = G.deviceCount < max ? G.deviceCount : max;
    memcpy(out, G.devices, sizeof(AdbDevice) * (size_t)n);
    if (serverOk) *serverOk = G.serverOk;
    if (err) str_copy(err, errCap, G.adbErr);
    plat_mutex_unlock(G.mu);
    return n;
}

bool core_get_device_info(const char *serial, DeviceInfo *out) {
    plat_mutex_lock(G.mu);
    DevCache *c = cache_find_locked(serial);
    bool ok = c && c->info.valid;
    if (ok) *out = c->info;
    plat_mutex_unlock(G.mu);
    return ok;
}

void core_set_adb_path(const char *path) {
    if (!G.mu) { adb_set_executable(path); return; }   // before core_init()
    plat_mutex_lock(G.mu);
    adb_set_executable(path);
    G.retryServer = true;
    plat_mutex_unlock(G.mu);
}

void core_get_adb_path(char *out, size_t cap) {
    plat_mutex_lock(G.mu);
    str_copy(out, cap, adb_get_executable());
    plat_mutex_unlock(G.mu);
}

int core_request_list(const char *serial, const char *path) {
    QuickOp op;
    memset(&op, 0, sizeof(op));
    op.kind = QOP_LIST;
    str_copy(op.serial, sizeof(op.serial), serial);
    str_copy(op.path, sizeof(op.path), path);
    return enqueue_quick(&op);
}

bool core_take_list_result(int requestId, ListResult *out) {
    bool found = false;
    plat_mutex_lock(G.mu);
    for (int i = 0; i < G.listResultCount; i++) {
        if (G.listResults[i].requestId == requestId) {
            *out = G.listResults[i];
            memmove(&G.listResults[i], &G.listResults[i + 1], sizeof(ListResult) * (size_t)(G.listResultCount - i - 1));
            G.listResultCount--;
            found = true;
            break;
        }
    }
    // drop stale results older than the requested one
    for (int i = 0; i < G.listResultCount;) {
        if (G.listResults[i].requestId < requestId) {
            adb_free_entries(G.listResults[i].entries, G.listResults[i].count);
            memmove(&G.listResults[i], &G.listResults[i + 1], sizeof(ListResult) * (size_t)(G.listResultCount - i - 1));
            G.listResultCount--;
        } else i++;
    }
    plat_mutex_unlock(G.mu);
    return found;
}

void core_request_volumes(const char *serial) {
    QuickOp op;
    memset(&op, 0, sizeof(op));
    op.kind = QOP_VOLUMES;
    str_copy(op.serial, sizeof(op.serial), serial);
    enqueue_quick(&op);
}

int core_get_volumes(const char *serial, PhoneVolume *out, int max) {
    int n = 0;
    plat_mutex_lock(G.mu);
    DevCache *dc = cache_find_locked(serial);
    if (dc) {
        n = dc->volumeCount < max ? dc->volumeCount : max;
        memcpy(out, dc->volumes, sizeof(PhoneVolume) * (size_t)n);
    }
    plat_mutex_unlock(G.mu);
    return n;
}

void core_request_mkdir(const char *serial, const char *path) {
    QuickOp op;
    memset(&op, 0, sizeof(op));
    op.kind = QOP_MKDIR;
    str_copy(op.serial, sizeof(op.serial), serial);
    str_copy(op.path, sizeof(op.path), path);
    enqueue_quick(&op);
}

void core_request_delete(const char *serial, const char *const *paths, int count) {
    QuickOp op;
    memset(&op, 0, sizeof(op));
    op.kind = QOP_DELETE;
    str_copy(op.serial, sizeof(op.serial), serial);
    op.paths = dup_paths(paths, count);
    op.pathCount = count;
    enqueue_quick(&op);
}

void core_request_rename(const char *serial, const char *from, const char *to) {
    QuickOp op;
    memset(&op, 0, sizeof(op));
    op.kind = QOP_RENAME;
    str_copy(op.serial, sizeof(op.serial), serial);
    str_copy(op.path, sizeof(op.path), from);
    str_copy(op.path2, sizeof(op.path2), to);
    enqueue_quick(&op);
}

bool core_take_quick_result(QuickResult *out) {
    bool found = false;
    plat_mutex_lock(G.mu);
    if (G.quickResultCount > 0) {
        *out = G.quickResults[0];
        memmove(&G.quickResults[0], &G.quickResults[1], sizeof(QuickResult) * (size_t)(G.quickResultCount - 1));
        G.quickResultCount--;
        found = true;
    }
    plat_mutex_unlock(G.mu);
    return found;
}

static int add_task_named(TaskKind kind, const char *serial, const char *const *srcs, const char *const *names, int count, const char *dst, int flags, const char *title) {
    Task *t = (Task *)calloc(1, sizeof(Task));
    if (names) t->names = dup_paths(names, count);
    t->v.kind = kind;
    t->v.state = TS_QUEUED;
    str_copy(t->v.serial, sizeof(t->v.serial), serial);
    str_copy(t->v.title, sizeof(t->v.title), title);
    t->srcs = dup_paths(srcs, count);
    t->srcCount = count;
    str_copy(t->dst, sizeof(t->dst), dst ? dst : "");
    t->flags = flags;

    plat_mutex_lock(G.mu);
    t->v.id = ++G.nextTaskId;
    if (G.taskCount == CORE_MAX_TASKS) {
        // evict the oldest finished task
        for (int i = 0; i < G.taskCount; i++) {
            Task *o = G.tasks[i];
            if (o->v.state >= TS_DONE) {
                free_paths(o->srcs, o->srcCount);
                free_paths(o->names, o->srcCount);
                free_paths(o->outPaths, o->outCount);
                free(o);
                memmove(&G.tasks[i], &G.tasks[i + 1], sizeof(Task *) * (size_t)(G.taskCount - i - 1));
                G.taskCount--;
                break;
            }
        }
    }
    int id = -1;
    if (G.taskCount < CORE_MAX_TASKS) {
        G.tasks[G.taskCount++] = t;
        id = t->v.id;
    } else {
        free_paths(t->srcs, t->srcCount);
        free_paths(t->names, t->srcCount);
        free(t);
    }
    plat_cond_broadcast(G.cv);
    plat_mutex_unlock(G.mu);
    return id;
}

static int add_task(TaskKind kind, const char *serial, const char *const *srcs, int count, const char *dst, int flags, const char *title) {
    return add_task_named(kind, serial, srcs, NULL, count, dst, flags, title);
}

int core_add_push(const char *serial, const char *const *localPaths, int count, const char *remoteDir) {
    char title[256];
    if (count == 1) snprintf(title, sizeof(title), _("Upload %s"), path_basename(localPaths[0]));
    else snprintf(title, sizeof(title), _n("Upload %d item", "Upload %d items", count), count);
    return add_task(TASK_PUSH, serial, localPaths, count, remoteDir, 0, title);
}

int core_add_pull(const char *serial, const char *const *remotePaths, int count, const char *localDir) {
    char title[256];
    if (count == 1) snprintf(title, sizeof(title), _("Download %s"), path_basename(remotePaths[0]));
    else snprintf(title, sizeof(title), _n("Download %d item", "Download %d items", count), count);
    return add_task(TASK_PULL, serial, remotePaths, count, localDir, 0, title);
}

int core_add_pull_as(const char *serial, const char *const *remotePaths, const char *const *names, int count, const char *localDir, const char *title) {
    return add_task_named(TASK_PULL, serial, remotePaths, names, count, localDir, 0, title);
}

int core_add_install(const char *serial, const char *packagePath, int flags) {
    char title[256];
    snprintf(title, sizeof(title), _("Install %s"), path_basename(packagePath));
    const char *srcs[1] = { packagePath };
    return add_task(TASK_INSTALL, serial, srcs, 1, NULL, flags, title);
}

static int add_export(const char *serial, const char *const *remotePaths, int count, const char *dstDir, const char *title);

int core_add_open_export(const char *serial, const char *remotePath, const char *dstDir) {
    char title[256];
    snprintf(title, sizeof(title), _("Open %s"), path_basename(remotePath));
    const char *paths[1] = { remotePath };
    return add_export(serial, paths, 1, dstDir, title);
}

int core_add_drag_export(const char *serial, const char *const *remotePaths, int count) {
    char title[256];
    if (count == 1) snprintf(title, sizeof(title), _("Prepare %s for drag"), path_basename(remotePaths[0]));
    else snprintf(title, sizeof(title), _n("Prepare %d item for drag", "Prepare %d items for drag", count), count);
    return add_export(serial, remotePaths, count, NULL, title);
}

static int add_export(const char *serial, const char *const *remotePaths, int count, const char *dstDir, const char *title) {
    // Exports jump the queue: the user is holding the mouse button or waiting for a file to open.
    int id = add_task(TASK_DRAG_EXPORT, serial, remotePaths, count, dstDir, 0, title);
    plat_mutex_lock(G.mu);
    for (int i = 0; i < G.taskCount; i++) {
        if (G.tasks[i]->v.id == id && i > 0) {
            Task *t = G.tasks[i];
            // move before the first queued task
            int j = 0;
            while (j < i && G.tasks[j]->v.state != TS_QUEUED) j++;
            memmove(&G.tasks[j + 1], &G.tasks[j], sizeof(Task *) * (size_t)(i - j));
            G.tasks[j] = t;
            break;
        }
    }
    plat_mutex_unlock(G.mu);
    return id;
}

int core_snapshot_tasks(TaskView *out, int max) {
    plat_mutex_lock(G.mu);
    int n = 0;
    for (int i = 0; i < G.taskCount && n < max; i++) {
        if (G.tasks[i]->v.kind == TASK_DRAG_EXPORT && G.tasks[i]->v.state == TS_DONE) continue;
        out[n++] = G.tasks[i]->v;
    }
    plat_mutex_unlock(G.mu);
    return n;
}

bool core_get_task(int id, TaskView *out) {
    bool found = false;
    plat_mutex_lock(G.mu);
    for (int i = 0; i < G.taskCount; i++) {
        if (G.tasks[i]->v.id == id) { *out = G.tasks[i]->v; found = true; break; }
    }
    plat_mutex_unlock(G.mu);
    return found;
}

void core_cancel_task(int id) {
    plat_mutex_lock(G.mu);
    for (int i = 0; i < G.taskCount; i++) {
        if (G.tasks[i]->v.id == id) {
            G.tasks[i]->cancel = true;
            if (G.tasks[i]->v.state == TS_QUEUED) {
                G.tasks[i]->v.state = TS_CANCELLED;
                str_copy(G.tasks[i]->v.message, sizeof(G.tasks[i]->v.message), _("Cancelled"));
                G.finishedCounter++;
            }
        }
    }
    plat_mutex_unlock(G.mu);
}

void core_resolve_conflict(int id, ConflictChoice choice, const char *newName, bool applyToAll) {
    plat_mutex_lock(G.mu);
    for (int i = 0; i < G.taskCount; i++) {
        Task *t = G.tasks[i];
        if (t->v.id != id || !t->v.conflict) continue;
        str_copy(t->decisionName, sizeof(t->decisionName), newName ? newName : "");
        if (applyToAll && choice != CONFLICT_RENAME) t->policy = choice;
        t->v.conflict = false;   // the UI must not ask twice while the worker wakes up
        t->decision = choice == CONFLICT_ASK ? CONFLICT_SKIP : (int)choice;
    }
    plat_mutex_unlock(G.mu);
}

void core_clear_finished(void) {
    plat_mutex_lock(G.mu);
    int w = 0;
    for (int i = 0; i < G.taskCount; i++) {
        Task *t = G.tasks[i];
        if (t->v.state >= TS_DONE && (t->v.kind != TASK_DRAG_EXPORT || !t->outPaths)) {
            free_paths(t->srcs, t->srcCount);
            free_paths(t->names, t->srcCount);
            free_paths(t->outPaths, t->outCount);
            free(t);
        } else {
            G.tasks[w++] = t;
        }
    }
    G.taskCount = w;
    plat_mutex_unlock(G.mu);
}

uint32_t core_finished_counter(void) {
    plat_mutex_lock(G.mu);
    uint32_t v = G.finishedCounter;
    plat_mutex_unlock(G.mu);
    return v;
}

bool core_take_export_paths(int id, char ***paths, int *count) {
    bool ok = false;
    plat_mutex_lock(G.mu);
    for (int i = 0; i < G.taskCount; i++) {
        Task *t = G.tasks[i];
        if (t->v.id == id && t->v.state == TS_DONE && t->outPaths) {
            *paths = t->outPaths;
            *count = t->outCount;
            t->outPaths = NULL;
            t->outCount = 0;
            ok = true;
            break;
        }
    }
    plat_mutex_unlock(G.mu);
    return ok;
}
