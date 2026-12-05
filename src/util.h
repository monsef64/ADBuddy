// ADBuddy - small string / path helpers
#ifndef ADBUDDY_UTIL_H
#define ADBUDDY_UTIL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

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

#endif
