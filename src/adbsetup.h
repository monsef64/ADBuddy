// ADBuddy - first-launch setup helper, background part: finds a working adb, or
// downloads Google's official Android SDK Platform-Tools into ADBuddy's own folder.
// Also knows how to install adb with the package manager of common Linux systems.
#ifndef ADBUDDY_ADBSETUP_H
#define ADBUDDY_ADBSETUP_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "platform.h"

typedef enum AdbSetupState {
    ADBSETUP_IDLE = 0,      // nothing checked yet
    ADBSETUP_CHECKING,      // looking for adb and running "adb version"
    ADBSETUP_FOUND,         // adb works: adbPath + version
    ADBSETUP_MISSING,       // no working adb (error may say why)
    ADBSETUP_DOWNLOADING,   // done / total bytes (total 0 = unknown)
    ADBSETUP_INSTALLING,    // checking, unpacking and testing the download
    ADBSETUP_INSTALLED,     // the downloaded adb works: adbPath + version
    ADBSETUP_FAILED,        // the download failed: error
} AdbSetupState;

typedef struct AdbSetupStatus {
    int      state;                  // AdbSetupState
    char     adbPath[PLAT_PATH_MAX];
    char     version[64];            // "36.0.0-13206524"
    uint64_t done, total;
    char     error[512];
} AdbSetupStatus;

// Looks for adb in the background: `configured` (the adb ADBuddy uses now, may be
// empty), else plat_find_adb(). Ignored while a download runs.
void        adbsetup_check(const char *configured);
// Downloads platform-tools in the background (see adbsetup_install_dir).
void        adbsetup_download(void);
void        adbsetup_cancel(void);
void        adbsetup_get(AdbSetupStatus *out);
bool        adbsetup_busy(void);
// Stops a running download (at exit).
void        adbsetup_shutdown(void);

// True if Google publishes platform-tools for this computer (Windows; Linux on x86-64).
bool        adbsetup_can_download(void);
// Folder that receives the platform-tools folder: next to ADBuddy.exe when that is
// writable (the portable Windows zip), else plat_data_dir().
const char *adbsetup_install_dir(void);
// Where downloads come from: $ADBUDDY_SDK_REPO (tests) or Google's repository.
const char *adbsetup_repo_base(void);
#define ADBSETUP_GOOGLE_REPO "https://dl.google.com/android/repository/"
#define ADBSETUP_TERMS_URL   "https://developer.android.com/tools/releases/platform-tools"

// ---- helpers (unit tested)
typedef struct PlatformToolsArchive {
    char     url[256];       // file name (relative to the repository) or full URL
    uint64_t size;
    char     sha1[41];       // lower-case hex
    char     revision[32];   // "37.0.3"
} PlatformToolsArchive;
// Newest stable platform-tools archive for hostOs ("windows", "linux", "macosx") in
// Google's repository2-*.xml.
bool        adbsetup_parse_repository(const char *xml, const char *hostOs, PlatformToolsArchive *out);
// "Version 36.0.0-13206524" (or the protocol version) from `adb version` output.
bool        adbsetup_parse_version(const char *text, char *version, size_t cap);
// A zip entry that may be unpacked: "platform-tools/<relative path>", no "..", no
// absolute or drive paths, no backslashes or control characters.
bool        adbsetup_safe_entry(const char *name);

typedef enum LinuxDistro {
    DISTRO_UNKNOWN = -1,
    DISTRO_DEBIAN = 0,   // Debian, Ubuntu, Mint, Pop!_OS, ...
    DISTRO_FEDORA,
    DISTRO_ARCH,         // Arch, Manjaro, EndeavourOS, ...
    DISTRO_SUSE,
    DISTRO_GENTOO,
    DISTRO_ALPINE,
    DISTRO_COUNT
} LinuxDistro;

typedef struct DistroInfo {
    const char *name;      // "Ubuntu / Debian / Mint"
    const char *command;   // "sudo apt install adb"
} DistroInfo;
const DistroInfo *adbsetup_distro(int distro);
// LinuxDistro from the text of /etc/os-release (ID and ID_LIKE).
int         adbsetup_detect_distro(const char *osRelease);
// This computer's distribution (DISTRO_UNKNOWN on Windows or when unknown).
int         adbsetup_system_distro(void);

#endif
