// ADBuddy - parsing the phone's app list (no I/O, unit tested).
//
// The package list comes from the package manager:
//   pm list packages -f ; echo __ADBUDDY_SYSTEM__ ; pm list packages -s ;
//   echo __ADBUDDY_DISABLED__ ; pm list packages -d
// and the app names from the scrcpy server's list_apps=true output.
#ifndef ADBUDDY_APPLIST_H
#define ADBUDDY_APPLIST_H

#include <stdbool.h>

#define APPLIST_SYSTEM_MARK   "__ADBUDDY_SYSTEM__"
#define APPLIST_DISABLED_MARK "__ADBUDDY_DISABLED__"

typedef struct AppEntry {
    char pkg[192];
    char label[160];   // "" until the name is known (only launchable apps have one)
    char apk[512];     // base APK path on the phone ("" if unknown)
    bool system;
    bool disabled;
} AppEntry;

// Parses the package manager output above. Returns the number of apps (sorted by
// package name, *out malloc'ed, NULL when 0) or -1 when the output holds no
// package at all (an error message, e.g. "cmd: Can't find service: package").
int  applist_parse_packages(const char *text, AppEntry **out);

// Parses the scrcpy list_apps output, calling cb for every app. Returns the count.
typedef void (*AppLabelFn)(const char *pkg, const char *label, bool system, void *ud);
int  applist_parse_labels(const char *text, AppLabelFn cb, void *ud);

// Package names are letters, digits, '_' and '.', so they are safe in shell commands.
bool applist_valid_package(const char *pkg);
// The name to show: the app name when known, else the package name.
const char *applist_display_name(const AppEntry *e);
// Case-insensitive (ASCII) match of query against the name and the package name.
bool applist_matches(const AppEntry *e, const char *query);
// Display order: by name (case-insensitive), then package.
int  applist_cmp(const AppEntry *a, const AppEntry *b);
// Binary search in a list sorted by package name; -1 when missing.
int  applist_find(const AppEntry *items, int count, const char *pkg);

#endif
