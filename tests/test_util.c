// Unit tests for util.c (string, path, formatting and quoting helpers), the media
// header parsers and the settings file.
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "util.h"
#include "media.h"
#include "settings.h"
#include "theme.h"
#include "core.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failed, g_run;

#define CHECK(cond) do { g_run++; if (!(cond)) { g_failed++; fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_STR(a, b) do { g_run++; if (strcmp((a), (b)) != 0) { g_failed++; fprintf(stderr, "%s:%d: expected \"%s\", got \"%s\"\n", __FILE__, __LINE__, (b), (a)); } } while (0)

static void test_strings(void) {
    char buf[16];
    str_copy(buf, sizeof(buf), "hello world, this is long");
    CHECK(strlen(buf) == 15);
    CHECK(str_ends_with_ci("App.APK", ".apk"));
    CHECK(!str_ends_with_ci("apk", ".apk"));
    CHECK(str_starts_with("/sdcard/DCIM", "/sdcard"));
    CHECK(str_cmp_ci("ABC", "abc") == 0);

    char t[32] = "  padded \t\n";
    str_trim(t);
    CHECK_STR(t, "padded");

    // natural, case-insensitive ordering
    CHECK(str_cmp_natural_ci("file2", "file10") < 0);
    CHECK(str_cmp_natural_ci("File10", "file9") > 0);
    CHECK(str_cmp_natural_ci("img_001", "IMG_1") != 0 || 1);   // must not crash on leading zeros
    CHECK(str_cmp_natural_ci("a", "B") < 0);
    CHECK(str_cmp_natural_ci("same", "same") == 0);
}

static void test_remote_paths(void) {
    char p[256];
    path_join_remote(p, sizeof(p), "/sdcard", "DCIM");
    CHECK_STR(p, "/sdcard/DCIM");
    path_join_remote(p, sizeof(p), "/", "sdcard");
    CHECK_STR(p, "/sdcard");
    path_join_remote(p, sizeof(p), "/sdcard/", "x y.txt");
    CHECK_STR(p, "/sdcard/x y.txt");

    CHECK(path_parent_remote(p, sizeof(p), "/sdcard/DCIM/Camera"));
    CHECK_STR(p, "/sdcard/DCIM");
    CHECK(path_parent_remote(p, sizeof(p), "/sdcard"));
    CHECK_STR(p, "/");
    CHECK(!path_parent_remote(p, sizeof(p), "/"));

    CHECK_STR(path_basename("/sdcard/DCIM/img.jpg"), "img.jpg");
    CHECK_STR(path_basename("C:\\Users\\me\\a.apk"), "a.apk");
    CHECK_STR(path_basename("plain"), "plain");
}

static void test_local_paths(void) {
    char p[256];
#if defined(_WIN32)
    path_join_local(p, sizeof(p), "C:\\Users", "me");
    CHECK_STR(p, "C:\\Users\\me");
    CHECK(path_parent_local(p, sizeof(p), "C:\\Users\\me"));
    CHECK_STR(p, "C:\\Users");
    CHECK(path_parent_local(p, sizeof(p), "C:\\"));
    CHECK_STR(p, "");               // drive list
    CHECK(!path_parent_local(p, sizeof(p), ""));
#else
    path_join_local(p, sizeof(p), "/home/me", "Downloads");
    CHECK_STR(p, "/home/me/Downloads");
    path_join_local(p, sizeof(p), "/", "tmp");
    CHECK_STR(p, "/tmp");
    CHECK(path_parent_local(p, sizeof(p), "/home/me"));
    CHECK_STR(p, "/home");
    CHECK(path_parent_local(p, sizeof(p), "/home"));
    CHECK_STR(p, "/");
    CHECK(!path_parent_local(p, sizeof(p), "/"));
#endif
    char ext[16];
    path_ext_lower("/x/Game.XAPK", ext, sizeof(ext));
    CHECK_STR(ext, ".xapk");
    path_ext_lower("/x.y/noext", ext, sizeof(ext));
    CHECK_STR(ext, "");

    CHECK(path_is_inside("/tmp/adbuddy-1/export/a.jpg", "/tmp/adbuddy-1"));
    CHECK(!path_is_inside("/tmp/adbuddy-10/a.jpg", "/tmp/adbuddy-1"));
}

static void test_format(void) {
    char b[32];
    fmt_size(0, b, sizeof(b));
    CHECK_STR(b, "0 B");
    fmt_size(1023, b, sizeof(b));
    CHECK_STR(b, "1023 B");
    fmt_size(1536, b, sizeof(b));
    CHECK_STR(b, "1.50 KB");
    fmt_size(5ull * 1024 * 1024 * 1024, b, sizeof(b));
    CHECK_STR(b, "5.00 GB");
}

static void test_shell_quote(void) {
    char b[256];
    shell_quote(b, sizeof(b), "/sdcard/My Files");
    CHECK_STR(b, "'/sdcard/My Files'");
    shell_quote(b, sizeof(b), "it's");
    CHECK_STR(b, "'it'\\''s'");
    shell_quote(b, sizeof(b), "$(reboot)`x`;rm -rf /");
    CHECK_STR(b, "'$(reboot)`x`;rm -rf /'");

    char cmd[256] = "rm -rf";
    shell_append_arg(cmd, sizeof(cmd), "/sdcard/a b");
    CHECK_STR(cmd, "rm -rf '/sdcard/a b'");
}

static void test_uri_and_names(void) {
    char u[256];
#if !defined(_WIN32)
    path_to_file_uri(u, sizeof(u), "/tmp/My Photo #1.jpg");
    CHECK_STR(u, "file:///tmp/My%20Photo%20%231.jpg");
#else
    path_to_file_uri(u, sizeof(u), "C:\\Users\\me\\a b.txt");
    CHECK_STR(u, "file:///C:/Users/me/a%20b.txt");
#endif
    CHECK(is_valid_filename("Trip photos"));
    CHECK(is_valid_filename("résumé.pdf"));
    CHECK(!is_valid_filename(""));
    CHECK(!is_valid_filename("."));
    CHECK(!is_valid_filename(".."));
    CHECK(!is_valid_filename("a/b"));
}

// Builds a JPEG header with an EXIF APP1 segment carrying `orientation`.
static size_t make_jpeg(unsigned char *b, int orientation, bool littleEndian) {
    size_t n = 0;
    b[n++] = 0xFF; b[n++] = 0xD8;                       // SOI
    b[n++] = 0xFF; b[n++] = 0xE0; b[n++] = 0; b[n++] = 4; b[n++] = 0; b[n++] = 0;   // APP0 (skipped)
    unsigned char tiff[26];
    size_t t = 0;
    if (littleEndian) { tiff[t++] = 'I'; tiff[t++] = 'I'; tiff[t++] = 42; tiff[t++] = 0; tiff[t++] = 8; tiff[t++] = 0; tiff[t++] = 0; tiff[t++] = 0; }
    else              { tiff[t++] = 'M'; tiff[t++] = 'M'; tiff[t++] = 0; tiff[t++] = 42; tiff[t++] = 0; tiff[t++] = 0; tiff[t++] = 0; tiff[t++] = 8; }
    // IFD0: one entry, tag 0x0112 (orientation), type SHORT, count 1
    unsigned char e[14];
    if (littleEndian) { unsigned char le[14] = { 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, (unsigned char)orientation, 0, 0, 0 }; memcpy(e, le, 14); }
    else              { unsigned char be[14] = { 0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, (unsigned char)orientation, 0, 0 }; memcpy(e, be, 14); }
    memcpy(tiff + t, e, 14); t += 14;
    size_t segLen = 2 + 6 + t;
    b[n++] = 0xFF; b[n++] = 0xE1; b[n++] = (unsigned char)(segLen >> 8); b[n++] = (unsigned char)segLen;
    memcpy(b + n, "Exif\0\0", 6); n += 6;
    memcpy(b + n, tiff, t); n += t;
    b[n++] = 0xFF; b[n++] = 0xDA;                       // SOS: parsing stops here
    return n;
}

static void test_media(void) {
    CHECK(media_kind_for("IMG_0001.JPG") == MEDIA_IMAGE);
    CHECK(media_kind_for("anim.gif") == MEDIA_IMAGE);
    CHECK(media_kind_for("clip.mp4") == MEDIA_VIDEO);
    CHECK(media_kind_for("Song.MP3") == MEDIA_AUDIO);
    CHECK(media_kind_for("app.apk") == MEDIA_NONE);
    CHECK(media_kind_for("noext") == MEDIA_NONE);

    unsigned char j[128];
    size_t n = make_jpeg(j, 6, true);
    CHECK(media_jpeg_orientation(j, n) == 6);
    n = make_jpeg(j, 8, false);
    CHECK(media_jpeg_orientation(j, n) == 8);
    n = make_jpeg(j, 3, false);
    CHECK(media_jpeg_orientation(j, n - 10) == 1);      // truncated: safe default
    CHECK(media_jpeg_orientation((const unsigned char *)"\xFF\xD8\xFF\xDA", 4) == 1);
    CHECK(media_jpeg_orientation((const unsigned char *)"GIF89a", 6) == 1);

    // GIF89a, 1x1, global colour table of 2, two frames with 70 ms and 250 ms delays
    static const unsigned char gif[] = {
        'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0x80, 0, 0,
        0, 0, 0, 255, 255, 255,
        0x21, 0xFF, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1, 0, 0, 0,
        0x21, 0xF9, 4, 0, 7, 0, 0, 0,
        0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 0x44, 0x01, 0,
        0x21, 0xF9, 4, 0, 25, 0, 0, 0,
        0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 0x44, 0x01, 0,
        0x3B,
    };
    int delays[8] = { 0 };
    CHECK(media_gif_delays(gif, sizeof(gif), delays, 8) == 2);
    CHECK(delays[0] == 70 && delays[1] == 250);
    CHECK(media_gif_delays(gif, 20, delays, 8) == 0);   // truncated
}

static void test_settings(void) {
    char path[PLAT_PATH_MAX];
    const char *tmp = getenv("TMPDIR");
#ifdef _WIN32
    if (!tmp) tmp = getenv("TEMP");
#endif
    snprintf(path, sizeof(path), "%s%sadbuddy-test-settings-%d.ini", tmp && tmp[0] ? tmp : (PLAT_SEP_STR[0] == '/' ? "/tmp" : "."), PLAT_SEP_STR, (int)(plat_time_ms() % 100000));
#ifdef _WIN32
    _putenv_s("ADBUDDY_CONFIG", path);
#else
    setenv("ADBUDDY_CONFIG", path, 1);
#endif
    CHECK_STR(settings_path(), path);
    remove(path);
    CHECK(!settings_load());                 // no file: defaults
    CHECK(g_settings.theme == THEME_SYSTEM);
    CHECK(g_settings.builtinViewer);
    g_settings.theme = THEME_DARK;
    g_settings.themeFx = THEME_FX_FADE;
    g_settings.zoom = 1.3f;
    g_settings.showHidden = true;
    g_settings.volume = 0.25f;
    g_settings.muted = true;
    g_settings.builtinViewer = false;
    str_copy(g_settings.adbPath, sizeof(g_settings.adbPath), "/opt/platform tools/adb");
    CHECK(settings_save());
    settings_defaults(&g_settings);
    CHECK(settings_load());
    CHECK(g_settings.theme == THEME_DARK);
    CHECK(g_settings.themeFx == THEME_FX_FADE);
    CHECK(g_settings.zoom > 1.29f && g_settings.zoom < 1.31f);
    CHECK(g_settings.showHidden);
    CHECK(g_settings.muted && g_settings.volume > 0.24f && g_settings.volume < 0.26f);
    CHECK(!g_settings.builtinViewer);
    CHECK_STR(g_settings.adbPath, "/opt/platform tools/adb");
    // a session override is not persisted...
    settings_override_theme(THEME_LIGHT);
    CHECK(settings_save());
    settings_defaults(&g_settings);
    CHECK(settings_load());
    CHECK(g_settings.theme == THEME_DARK);
    // ...unless the user picks another theme afterwards
    settings_override_theme(THEME_LIGHT);
    g_settings.theme = THEME_SYSTEM;
    CHECK(settings_save());
    settings_defaults(&g_settings);
    CHECK(settings_load());
    CHECK(g_settings.theme == THEME_SYSTEM);
    // garbage values fall back to defaults
    FILE *f = fopen(path, "wb");
    if (f) { fputs("theme=purple\nzoom=9\nvolume=-3\n[junk\n", f); fclose(f); }
    settings_defaults(&g_settings);
    settings_load();
    CHECK(g_settings.theme == THEME_SYSTEM);
    CHECK(g_settings.zoom >= 0.7f && g_settings.zoom <= 2.0f);
    CHECK(g_settings.volume >= 0.0f && g_settings.volume <= 1.0f);
    remove(path);
}

int main(void) {
    test_strings();
    test_remote_paths();
    test_local_paths();
    test_format();
    test_shell_quote();
    test_uri_and_names();
    test_media();
    test_settings();
    printf("%d checks, %d failed\n", g_run, g_failed);
    return g_failed ? 1 : 0;
}
