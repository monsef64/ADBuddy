// ADBuddy - APK / XAPK / APKS installation
#ifndef ADBUDDY_INSTALL_H
#define ADBUDDY_INSTALL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct InstallCtx {
    int         taskId;
    const char *serial;
    const char *features;
    const char *path;       // local .apk / .xapk / .apks / .apkm / .zip
    int         flags;      // INSTALL_* from core.h

    void (*set_detail)(void *ud, const char *detail);
    void (*set_progress)(void *ud, uint64_t done, uint64_t total);
    bool (*is_cancelled)(void *ud);
    void *ud;

    char message[512];      // result / error message (output)
} InstallCtx;

// Returns true on success. ctx->message describes the result either way.
bool install_run(InstallCtx *ctx);

// True if the file looks like something we can install (by extension).
bool install_is_package_file(const char *path);

#endif
