// ADBuddy - the phone's installed apps: loading the list and app actions
// (open, force stop, uninstall, ...) on worker threads.
#ifndef ADBUDDY_APPS_H
#define ADBUDDY_APPS_H

#include <stdbool.h>
#include <stdint.h>

#include "applist.h"

typedef enum AppAction {
    APP_OPEN,               // launch it on the phone
    APP_STOP,               // am force-stop
    APP_INFO,               // open its page in the phone's Settings
    APP_SAVE_APK,           // copy the APK(s) to a folder on this computer
    APP_UNINSTALL,          // pm uninstall
    APP_UNINSTALL_SYSTEM,   // pm uninstall --user 0 (system apps: removed for the user only)
    APP_DISABLE,            // pm disable-user --user 0
    APP_ENABLE,             // pm enable
} AppAction;

typedef struct AppsStatus {
    char serial[128];       // phone the list belongs to
    bool loaded;            // a list arrived for serial
    bool loading;           // reading the package list
    bool labelsLoading;     // reading the app names
    char error[256];
} AppsStatus;

typedef struct AppsResult {
    bool ok;
    bool refresh;           // the list changed on the phone: reload it
    char message[512];
} AppsResult;

void apps_init(void);
void apps_shutdown(void);

// (Re)loads the app list of a phone in the background (names come a little later).
void apps_refresh(const char *serial);
// Copies the list if it changed since *gen (items malloc'ed, sorted by package; the
// caller frees the previous copy). Always fills st. Returns true when it copied.
bool apps_snapshot(uint32_t *gen, AppEntry **items, int *count, AppsStatus *st);

// Runs an action; the outcome arrives through apps_take_result. localDir is the
// destination folder for APP_SAVE_APK.
void apps_action(const char *serial, const char *pkg, const char *name, AppAction action, const char *localDir);
bool apps_take_result(AppsResult *out);

#endif
