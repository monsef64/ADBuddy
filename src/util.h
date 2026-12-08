// ADBuddy - small string / path helpers
#ifndef ADBUDDY_UTIL_H
#define ADBUDDY_UTIL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "i18n.h"

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

void        str_copy(char *dst, size_t cap, const char *src);
bool        str_ends_with_ci(const char *s, const char *suffix);
bool        str_starts_with(const char *s, const char *prefix);
int         str_cmp_ci(const char *a, const char *b);
int         str_cmp_natural_ci(const char *a, const char *b);
void        str_trim(char *s);
char       *strtok_r_compat(char *str, const char *delim, char **save);

// Local (OS) paths
void        path_join_local(char *dst, size_t cap, const char *dir, const char *name);
bool        path_parent_local(char *dst, size_t cap, const char *path); // false if already root
// Remote (Android) paths, always '/'
void        path_join_remote(char *dst, size_t cap, const char *dir, const char *name);
bool        path_parent_remote(char *dst, size_t cap, const char *path);
// Returns pointer to last path component (accepts both / and \)
const char *path_basename(const char *path);
// Returns ".ext" in lower case into buf (empty if none)
void        path_ext_lower(const char *path, char *buf, size_t cap);
bool        path_is_inside(const char *path, const char *dir);

void        fmt_size(uint64_t bytes, char *buf, size_t cap);
void        fmt_time(int64_t unixTime, char *buf, size_t cap);
void        fmt_speed(double bytesPerSec, char *buf, size_t cap);

// Wraps s in single quotes for the Android shell (handles embedded quotes).
void        shell_quote(char *dst, size_t cap, const char *s);
// Appends a shell-quoted argument (preceded by a space) to dst.
void        shell_append_arg(char *dst, size_t cap, const char *s);

// Percent-encodes a local path into a file:// URI.
void        path_to_file_uri(char *dst, size_t cap, const char *path);

// Validates a single file name typed by the user.
bool        is_valid_filename(const char *name);
// "name (n).ext" for keeping both files on a name clash: "photo.jpg", 2 -> "photo (2).jpg".
// An existing " (k)" counter is replaced ("photo (1).jpg" -> "photo (2).jpg"); folders
// and dot files (".bashrc") keep the counter at the end.
// Phone storage volumes, parsed from the output of PHONE_VOLUMES_CMD.
typedef enum PhoneVolumeKind { VOL_INTERNAL = 0, VOL_SDCARD, VOL_USB } PhoneVolumeKind;
typedef struct PhoneVolume {
    char     path[256];     // "/sdcard", "/storage/3A21-1F0B"
    char     label[64];     // "Internal storage", "SD card", "USB drive"
    int      kind;          // PhoneVolumeKind
    uint64_t total, avail;  // bytes, 0 if unknown
} PhoneVolume;
#define PHONE_VOLUMES_MAX 8
// df lists internal storage and every mounted volume under /storage; sm tells SD cards
// (block major 179) from USB drives (8).
#define PHONE_VOLUMES_CMD "df -k /sdcard /storage/* 2>/dev/null; echo __SM__; sm list-volumes public 2>/dev/null"
int         parse_phone_volumes(const char *text, PhoneVolume *out, int max);
void        name_numbered(const char *name, bool isDir, int n, char *out, size_t cap);

// SHA-1 (used to check downloads against the checksums Google publishes).
typedef struct Sha1 { uint32_t h[5]; uint64_t len; unsigned char buf[64]; size_t used; } Sha1;
void        sha1_init(Sha1 *c);
void        sha1_update(Sha1 *c, const void *data, size_t len);
void        sha1_final(Sha1 *c, unsigned char out[20]);
// Lower-case hex digest of a file; false if it can't be read.
bool        sha1_file_hex(const char *path, char out[41]);

#endif
