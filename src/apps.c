// ADBuddy - the phone's installed apps. See apps.h.
//
// The package list comes from `pm list packages` (fast, every package); the names
// people know apps by come from the scrcpy server ADBuddy already ships for the
// phone screen (list_apps=true, a few seconds, launchable apps only). The list is
// shown as soon as the packages arrive and the names fill in afterwards.
#include "apps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adb.h"
#include "core.h"
#include "i18n.h"
#include "mirror.h"
#include "platform.h"
#include "util.h"

#define APPS_RESULTS_MAX 16

static struct {
    PlatMutex *mu;
    // the published list
    AppEntry  *items;
    int        count;
    uint32_t   gen;
    AppsStatus st;
    uint32_t   request;        // newest refresh; older workers drop their answer
    // names seen for st.serial (kept across refreshes so they show at once)
    struct { char pkg[192]; char label[160]; } *names;
    int        nameCount;
    // action results
    AppsResult results[APPS_RESULTS_MAX];
    int        resultCount;
} A;

void apps_init(void) {
    if (!A.mu) A.mu = plat_mutex_create();
}

void apps_shutdown(void) {
    // Workers are detached and may still be talking to the phone: keep the state
    // (the process is about to end anyway).
}

static void push_result(bool ok, bool refresh, const char *msg) {
    plat_mutex_lock(A.mu);
    if (A.resultCount == APPS_RESULTS_MAX) {
        memmove(&A.results[0], &A.results[1], sizeof(AppsResult) * (APPS_RESULTS_MAX - 1));
        A.resultCount--;
    }
    AppsResult *r = &A.results[A.resultCount++];
    r->ok = ok;
    r->refresh = refresh;
    str_copy(r->message, sizeof(r->message), msg);
    plat_mutex_unlock(A.mu);
}

bool apps_take_result(AppsResult *out) {
    bool got = false;
    plat_mutex_lock(A.mu);
    if (A.resultCount > 0) {
        *out = A.results[0];
        memmove(&A.results[0], &A.results[1], sizeof(AppsResult) * (size_t)(A.resultCount - 1));
        A.resultCount--;
        got = true;
    }
    plat_mutex_unlock(A.mu);
    return got;
}

bool apps_snapshot(uint32_t *gen, AppEntry **items, int *count, AppsStatus *st) {
    bool copied = false;
    plat_mutex_lock(A.mu);
    *st = A.st;
    if (*gen != A.gen) {
        *gen = A.gen;
        *count = A.count;
        *items = NULL;
        if (A.count > 0) {
            *items = (AppEntry *)malloc(sizeof(AppEntry) * (size_t)A.count);
            if (*items) memcpy(*items, A.items, sizeof(AppEntry) * (size_t)A.count);
            else *count = 0;
        }
        copied = true;
    }
    plat_mutex_unlock(A.mu);
    return copied;
}

// Fills in the known names (A.mu held).
static void apply_names_locked(void) {
    for (int i = 0; i < A.nameCount; i++) {
        int k = applist_find(A.items, A.count, A.names[i].pkg);
        if (k >= 0) str_copy(A.items[k].label, sizeof(A.items[k].label), A.names[i].label);
    }
}

typedef struct LoadJob {
    char     serial[128];
    uint32_t request;
} LoadJob;

typedef struct NameList {
    struct { char pkg[192]; char label[160]; } *v;
    int count, cap;
} NameList;

static void collect_name(const char *pkg, const char *label, bool system, void *ud) {
    (void)system;
    NameList *l = (NameList *)ud;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 128;
        void *grown = realloc(l->v, sizeof(*l->v) * (size_t)cap);
        if (!grown) return;
        l->v = grown;
        l->cap = cap;
    }
    str_copy(l->v[l->count].pkg, sizeof(l->v[l->count].pkg), pkg);
    str_copy(l->v[l->count].label, sizeof(l->v[l->count].label), label);
    l->count++;
}

static bool still_current(const LoadJob *j) {
    return A.request == j->request && !strcmp(A.st.serial, j->serial);
}

static void load_worker(void *arg) {
    LoadJob *j = (LoadJob *)arg;
    size_t cap = 2 << 20;
    char *out = (char *)malloc(cap);
    char err[ADB_ERR_MAX] = "";
    bool ok = out && adb_shell(j->serial,
                               "pm list packages -f 2>&1; echo " APPLIST_SYSTEM_MARK "; pm list packages -s 2>&1; "
                               "echo " APPLIST_DISABLED_MARK "; pm list packages -d 2>&1",
                               out, cap, err, sizeof(err));
    AppEntry *items = NULL;
    int n = ok ? applist_parse_packages(out, &items) : -1;
    if (ok && n < 0) {
        // no package at all: show what the phone said
        char first[256] = "";
        const char *p = out;
        while (*p == '\n' || *p == ' ') p++;
        size_t len = strcspn(p, "\n");
        if (len >= sizeof(first)) len = sizeof(first) - 1;
        memcpy(first, p, len);
        first[len] = 0;
        snprintf(err, sizeof(err), _("The phone did not list its apps: %s"), first[0] ? first : _("no answer"));
    }
    free(out);

    plat_mutex_lock(A.mu);
    bool current = still_current(j);
    if (current) {
        A.st.loading = false;
        if (n >= 0) {
            free(A.items);
            A.items = items;
            A.count = n;
            items = NULL;
            apply_names_locked();
            A.st.loaded = true;
            A.st.error[0] = 0;
            A.st.labelsLoading = n > 0;
        } else {
            str_copy(A.st.error, sizeof(A.st.error), err[0] ? err : _("Could not read the app list"));
        }
        A.gen++;
    }
    plat_mutex_unlock(A.mu);
    free(items);
    if (!current || n <= 0) { free(j); return; }

    // the names, from the scrcpy server (slower)
    char why[256] = "";
    char *labels = mirror_supported(why, sizeof(why)) ? mirror_list_apps(j->serial, err, sizeof(err)) : NULL;
    NameList names = { 0 };
    if (labels) applist_parse_labels(labels, collect_name, &names);
    free(labels);

    plat_mutex_lock(A.mu);
    if (still_current(j)) {
        if (names.count > 0) {
            free(A.names);
            A.names = (void *)names.v;
            A.nameCount = names.count;
            names.v = NULL;
            apply_names_locked();
        }
        A.st.labelsLoading = false;
        A.gen++;
    }
    plat_mutex_unlock(A.mu);
    free(names.v);
    free(j);
}

void apps_refresh(const char *serial) {
    if (!serial || !serial[0]) return;
    LoadJob *j = (LoadJob *)calloc(1, sizeof(LoadJob));
    if (!j) return;
    str_copy(j->serial, sizeof(j->serial), serial);
    plat_mutex_lock(A.mu);
    if (strcmp(A.st.serial, serial) != 0) {
        // another phone: forget the old list and names
        free(A.items);
        A.items = NULL;
        A.count = 0;
        free(A.names);
        A.names = NULL;
        A.nameCount = 0;
        A.st.loaded = false;
        str_copy(A.st.serial, sizeof(A.st.serial), serial);
    }
    A.st.loading = true;
    A.st.labelsLoading = false;
    A.st.error[0] = 0;
    j->request = ++A.request;
    A.gen++;
    plat_mutex_unlock(A.mu);
    if (!plat_thread_start(load_worker, j)) {
        plat_mutex_lock(A.mu);
        A.st.loading = false;
        str_copy(A.st.error, sizeof(A.st.error), _("Could not read the app list"));
        A.gen++;
        plat_mutex_unlock(A.mu);
        free(j);
    }
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
typedef struct ActionJob {
    char      serial[128];
    char      pkg[192];
    char      name[160];
    char      localDir[PLAT_PATH_MAX];
    AppAction action;
} ActionJob;

// First line of the phone's answer that says something (for error messages).
static void first_line(const char *out, char *dst, size_t cap) {
    const char *p = out;
    while (*p == '\n' || *p == ' ') p++;
    size_t len = strcspn(p, "\n");
    if (len >= cap) len = cap - 1;
    memcpy(dst, p, len);
    dst[len] = 0;
    if (!dst[0]) str_copy(dst, cap, _("no answer"));
}

static void save_apk(ActionJob *j, char *out, size_t outCap) {
    char cmd[320], err[ADB_ERR_MAX] = "", msg[1024];
    int rc = -1;
    snprintf(cmd, sizeof(cmd), "pm path %s", j->pkg);
    if (!adb_shell_rc(j->serial, cmd, out, outCap, &rc, err, sizeof(err))) {
        snprintf(msg, sizeof(msg), _("Could not save the APK of %s: %s"), j->name, err);
        push_result(false, false, msg);
        return;
    }
    // "package:/data/app/~~x==/com.app-y==/base.apk" (+ split_*.apk lines)
    char *paths[64];
    int n = 0;
    for (char *line = out; line && *line && n < 64;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        str_trim(line);
        if (!strncmp(line, "package:", 8) && line[8] == '/') paths[n++] = line + 8;
        line = nl ? nl + 1 : NULL;
    }
    if (n == 0) {
        char why[256];
        first_line(out, why, sizeof(why));
        snprintf(msg, sizeof(msg), _("Could not save the APK of %s: %s"), j->name, why);
        push_result(false, false, msg);
        return;
    }
    char title[256];
    snprintf(title, sizeof(title), _("Save APK of %s"), j->name);
    if (n == 1) {
        char file[256];
        snprintf(file, sizeof(file), "%s.apk", j->pkg);
        const char *src[1] = { paths[0] };
        const char *names[1] = { file };
        core_add_pull_as(j->serial, src, names, 1, j->localDir, title);
        snprintf(msg, sizeof(msg), _("Saving %s to %s"), file, j->localDir);
    } else {
        // split APKs: all of them, in a folder named after the package
        char dir[PLAT_PATH_MAX];
        path_join_local(dir, sizeof(dir), j->localDir, j->pkg);
        plat_mkdirs(dir);
        core_add_pull_as(j->serial, (const char *const *)paths, NULL, n, dir, title);
        snprintf(msg, sizeof(msg), _n("Saving %d APK file to %s", "Saving %d APK files to %s", n), n, dir);
    }
    push_result(true, false, msg);
}

static void action_worker(void *arg) {
    ActionJob *j = (ActionJob *)arg;
    size_t cap = 64 * 1024;
    char *out = (char *)malloc(cap);
    char cmd[512], err[ADB_ERR_MAX] = "", msg[1024], why[256];
    int rc = -1;
    if (!out) { free(j); return; }
    if (j->action == APP_SAVE_APK) { save_apk(j, out, cap); free(out); free(j); return; }
    switch (j->action) {
    case APP_OPEN:    snprintf(cmd, sizeof(cmd), "monkey -p %s -c android.intent.category.LAUNCHER 1", j->pkg); break;
    case APP_STOP:    snprintf(cmd, sizeof(cmd), "am force-stop %s", j->pkg); break;
    case APP_INFO:    snprintf(cmd, sizeof(cmd), "am start -a android.settings.APPLICATION_DETAILS_SETTINGS -d package:%s", j->pkg); break;
    case APP_UNINSTALL: snprintf(cmd, sizeof(cmd), "pm uninstall %s", j->pkg); break;
    case APP_UNINSTALL_SYSTEM: snprintf(cmd, sizeof(cmd), "pm uninstall -k --user 0 %s", j->pkg); break;
    case APP_DISABLE: snprintf(cmd, sizeof(cmd), "pm disable-user --user 0 %s", j->pkg); break;
    case APP_ENABLE:  snprintf(cmd, sizeof(cmd), "pm enable %s", j->pkg); break;
    default: free(out); free(j); return;
    }
    if (!adb_shell_rc(j->serial, cmd, out, cap, &rc, err, sizeof(err))) {
        snprintf(msg, sizeof(msg), "%s: %s", j->name, err);
        push_result(false, false, msg);
        free(out);
        free(j);
        return;
    }
    first_line(out, why, sizeof(why));
    bool ok = false, refresh = false;
    switch (j->action) {
    case APP_OPEN:
        // monkey: "Events injected: 1" / "** No activities found to run, monkey aborted."
        ok = strstr(out, "Events injected: 1") != NULL;
        if (ok) snprintf(msg, sizeof(msg), _("Opened %s on the phone"), j->name);
        else if (strstr(out, "No activities found")) snprintf(msg, sizeof(msg), _("%s has no screen to open"), j->name);
        else snprintf(msg, sizeof(msg), _("Could not open %s: %s"), j->name, why);
        break;
    case APP_STOP:
        ok = rc == 0;
        if (ok) snprintf(msg, sizeof(msg), _("Stopped %s"), j->name);
        else snprintf(msg, sizeof(msg), _("Could not stop %s: %s"), j->name, why);
        break;
    case APP_INFO:
        ok = rc == 0 && !strstr(out, "Error");
        if (ok) snprintf(msg, sizeof(msg), _("Showing the app info of %s on the phone"), j->name);
        else snprintf(msg, sizeof(msg), _("Could not open the app info of %s: %s"), j->name, why);
        break;
    case APP_UNINSTALL:
    case APP_UNINSTALL_SYSTEM:
        ok = strstr(out, "Success") != NULL;
        refresh = ok;
        if (ok) snprintf(msg, sizeof(msg), _("Uninstalled %s"), j->name);
        else snprintf(msg, sizeof(msg), _("Could not uninstall %s: %s"), j->name, why);
        break;
    case APP_DISABLE:
        // "Package com.app new state: disabled-user"
        ok = strstr(out, "new state: disabled") != NULL;
        refresh = ok;
        if (ok) snprintf(msg, sizeof(msg), _("Disabled %s"), j->name);
        else snprintf(msg, sizeof(msg), _("Could not disable %s: %s"), j->name, why);
        break;
    case APP_ENABLE:
        ok = strstr(out, "new state: enabled") != NULL || strstr(out, "new state: default") != NULL;
        refresh = ok;
        if (ok) snprintf(msg, sizeof(msg), _("Enabled %s"), j->name);
        else snprintf(msg, sizeof(msg), _("Could not enable %s: %s"), j->name, why);
        break;
    default: break;
    }
    push_result(ok, refresh, msg);
    free(out);
    free(j);
}

void apps_action(const char *serial, const char *pkg, const char *name, AppAction action, const char *localDir) {
    if (!serial || !serial[0] || !applist_valid_package(pkg)) return;
    ActionJob *j = (ActionJob *)calloc(1, sizeof(ActionJob));
    if (!j) return;
    str_copy(j->serial, sizeof(j->serial), serial);
    str_copy(j->pkg, sizeof(j->pkg), pkg);
    str_copy(j->name, sizeof(j->name), name && name[0] ? name : pkg);
    str_copy(j->localDir, sizeof(j->localDir), localDir ? localDir : "");
    j->action = action;
    if (!plat_thread_start(action_worker, j)) free(j);
}
