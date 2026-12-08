// Unit tests for util.c (string, path, formatting and quoting helpers) and the
// settings file.
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "util.h"
#include "settings.h"
#include "theme.h"
#include "core.h"
#include "platform.h"
#include "yuv.h"
#include "iconraster.h"
#include "applist.h"
#include "adbsetup.h"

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
    g_settings.theme = THEME_DARK;
    g_settings.themeFx = THEME_FX_FADE;
    g_settings.zoom = 1.3f;
    g_settings.showHidden = true;
    str_copy(g_settings.adbPath, sizeof(g_settings.adbPath), "/opt/platform tools/adb");
    CHECK(settings_save());
    settings_defaults(&g_settings);
    CHECK(settings_load());
    CHECK(g_settings.theme == THEME_DARK);
    CHECK(g_settings.themeFx == THEME_FX_FADE);
    CHECK(g_settings.zoom > 1.29f && g_settings.zoom < 1.31f);
    CHECK(g_settings.showHidden);
    CHECK_STR(g_settings.adbPath, "/opt/platform tools/adb");
    CHECK(!g_settings.setupDone);            // the setup helper shows until Done
    g_settings.setupDone = true;
    CHECK(settings_save());
    settings_defaults(&g_settings);
    CHECK(settings_load());
    CHECK(g_settings.setupDone);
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
    // every theme round-trips through the file by name
    for (int m = 0; m < THEME_MODE_COUNT; m++) {
        g_settings.theme = m;
        CHECK(settings_save());
        settings_defaults(&g_settings);
        CHECK(settings_load());
        CHECK(g_settings.theme == m);
    }
    // garbage values fall back to defaults
    FILE *f = fopen(path, "wb");
    if (f) { fputs("theme=purple\nzoom=9\nvolume=-3\n[junk\n", f); fclose(f); }
    settings_defaults(&g_settings);
    settings_load();
    CHECK(g_settings.theme == THEME_SYSTEM);
    CHECK(g_settings.zoom >= 0.7f && g_settings.zoom <= 2.0f);
    remove(path);
}

// The vectorised converter against a straightforward floating-point reference.
static int yuv_ref(double v) { v = v < 0 ? 0 : v > 255 ? 255 : v; return (int)(v + 0.5); }

static void test_yuv(void) {
    static const int sizes[][2] = { { 2, 2 }, { 7, 5 }, { 33, 17 }, { 2051, 3 }, { 4100, 2 } };
    unsigned seed = 12345;
    for (int si = 0; si < 5; si++) {
        int w = sizes[si][0], h = sizes[si][1], cw = (w + 1) / 2, ch = (h + 1) / 2;
        int ys = w + 3, cs = cw + 5, uvs = cw * 2 + 6;
        uint8_t *Y = malloc((size_t)ys * h), *U = malloc((size_t)cs * ch), *V = malloc((size_t)cs * ch), *UV = malloc((size_t)uvs * ch);
        uint8_t *a = malloc((size_t)w * h * 4 + 8), *b = malloc((size_t)w * h * 4 + 8);
        for (int i = 0; i < ys * h; i++) { seed = seed * 1103515245u + 12345u; Y[i] = (uint8_t)(seed >> 16); }
        for (int i = 0; i < cs * ch; i++) {
            seed = seed * 1103515245u + 12345u; U[i] = (uint8_t)(seed >> 16);
            seed = seed * 1103515245u + 12345u; V[i] = (uint8_t)(seed >> 16);
        }
        for (int r = 0; r < ch; r++)
            for (int k = 0; k < cw; k++) { UV[r * uvs + 2 * k] = U[r * cs + k]; UV[r * uvs + 2 * k + 1] = V[r * cs + k]; }
        for (int mi = 0; mi < 2; mi++) {
            for (int full = 0; full < 2; full++) {
                YuvMatrix m = mi ? YUV_BT709 : YUV_BT601;
                a[(size_t)w * h * 4] = 0x5a;   // guard byte: nothing is written past the picture
                yuv_i420_to_rgba(Y, ys, U, cs, V, cs, w, h, a, w * 4, m, full);
                yuv_nv12_to_rgba(Y, ys, UV, uvs, w, h, b, w * 4, m, full);
                CHECK(a[(size_t)w * h * 4] == 0x5a);
                CHECK(memcmp(a, b, (size_t)w * h * 4) == 0);   // I420 and NV12 agree
                double kr = mi ? 0.2126 : 0.299, kb = mi ? 0.0722 : 0.114, kg = 1 - kr - kb;
                double yS = full ? 1 : 255.0 / 219, cS = full ? 1 : 255.0 / 224, yo = full ? 0 : 16;
                int worst = 0, alphaOk = 1;
                for (int yy = 0; yy < h; yy++) {
                    for (int x = 0; x < w; x++) {
                        double L = (Y[yy * ys + x] - yo) * yS, Cb = (U[(yy / 2) * cs + x / 2] - 128) * cS, Cr = (V[(yy / 2) * cs + x / 2] - 128) * cS;
                        int want[3] = { yuv_ref(L + 2 * (1 - kr) * Cr), yuv_ref(L - 2 * (1 - kb) * kb / kg * Cb - 2 * (1 - kr) * kr / kg * Cr),
                                        yuv_ref(L + 2 * (1 - kb) * Cb) };
                        const uint8_t *px = a + ((size_t)yy * w + x) * 4;
                        for (int c = 0; c < 3; c++) { int d = abs(px[c] - want[c]); if (d > worst) worst = d; }
                        if (px[3] != 255) alphaOk = 0;
                    }
                }
                if (worst > 1) fprintf(stderr, "yuv %dx%d matrix %d full %d: off by %d\n", w, h, mi, full, worst);
                CHECK(worst <= 1);
                CHECK(alphaOk);
            }
        }
        free(Y); free(U); free(V); free(UV); free(a); free(b);
    }
}

static void test_name_numbered(void) {
    char b[256];
    name_numbered("photo.jpg", false, 1, b, sizeof(b)); CHECK_STR(b, "photo (1).jpg");
    name_numbered("photo (1).jpg", false, 2, b, sizeof(b)); CHECK_STR(b, "photo (2).jpg");
    name_numbered("photo (12).jpg", false, 3, b, sizeof(b)); CHECK_STR(b, "photo (3).jpg");
    name_numbered("archive.tar.gz", false, 1, b, sizeof(b)); CHECK_STR(b, "archive.tar (1).gz");
    name_numbered(".bashrc", false, 1, b, sizeof(b)); CHECK_STR(b, ".bashrc (1)");
    name_numbered("README", false, 4, b, sizeof(b)); CHECK_STR(b, "README (4)");
    name_numbered("My.Folder", true, 1, b, sizeof(b)); CHECK_STR(b, "My.Folder (1)");
    name_numbered("(1).txt", false, 2, b, sizeof(b)); CHECK_STR(b, "(1) (2).txt");
    name_numbered("a (x).txt", false, 1, b, sizeof(b)); CHECK_STR(b, "a (x) (1).txt");
    name_numbered("صورة.jpg", false, 1, b, sizeof(b)); CHECK_STR(b, "صورة (1).jpg");
}

static void test_phone_volumes(void) {
    PhoneVolume v[PHONE_VOLUMES_MAX];
    const char *out =
        "Filesystem      1K-blocks     Used Available Use% Mounted on\n"
        "/dev/fuse       115350608 37613852  77605684  33% /storage/emulated\n"
        "/dev/fuse        62498784   123456  62375328   1% /storage/3A21-1F0B\n"
        "/dev/fuse       115350608 37613852  77605684  33% /storage/emulated\n"
        "tmpfs             1894260        0   1894260   0% /storage\n"
        "/dev/fuse         7812096   100000   7712096   2% /storage/1234-ABCD\n"
        "__SM__\n"
        "public:179,65 mounted 3A21-1F0B\n"
        "public:8,1 mounted 1234-ABCD\n";
    int n = parse_phone_volumes(out, v, PHONE_VOLUMES_MAX);
    CHECK(n == 3);
    CHECK_STR(v[0].path, "/sdcard");
    CHECK_STR(v[0].label, "Internal storage");
    CHECK(v[0].total == 115350608ull * 1024 && v[0].avail == 77605684ull * 1024);
    CHECK_STR(v[1].path, "/storage/3A21-1F0B");
    CHECK_STR(v[1].label, "SD card");
    CHECK(v[1].kind == VOL_SDCARD && v[1].avail == 62375328ull * 1024);
    CHECK_STR(v[2].label, "USB drive");
    CHECK(v[2].kind == VOL_USB);
    // two cards without sm output; failed df still gives internal storage
    n = parse_phone_volumes("Filesystem 1K-blocks Used Available Use% Mounted on\n/dev/block/dm-5 100 50 50 50% /data\n"
                            "/dev/fuse 10 1 9 10% /storage/AAAA-0001\n/dev/fuse 20 2 18 10% /storage/BBBB-0002\n__SM__\n", v, PHONE_VOLUMES_MAX);
    CHECK(n == 3);
    CHECK_STR(v[1].label, "SD card 1");
    CHECK_STR(v[2].label, "SD card 2");
    n = parse_phone_volumes("", v, PHONE_VOLUMES_MAX);
    CHECK(n == 1 && v[0].total == 0);
    CHECK_STR(v[0].path, "/sdcard");
}

static void test_themes(void) {
    CHECK(theme_mode_from_key("mocha") == THEME_MOCHA);
    CHECK(theme_mode_from_key("dracula") == THEME_DRACULA);
    CHECK(theme_mode_from_key("solarized") == THEME_SOLARIZED);
    CHECK(theme_mode_from_key("dark") == THEME_DARK);
    CHECK(theme_mode_from_key("purple") == -1);
    CHECK_STR(theme_mode_key(THEME_MOCHA), "mocha");
    CHECK_STR(theme_mode_name(THEME_DRACULA), "Dracula");
    CHECK_STR(theme_mode_key((ThemeMode)99), "system");
    // System resolves to light while the OS theme is unknown
    CHECK(theme_resolve(THEME_SYSTEM) == THEME_LIGHT);
    CHECK(theme_resolve(THEME_DRACULA) == THEME_DRACULA);
    CHECK(theme_mode_is_dark(THEME_MOCHA) && theme_mode_is_dark(THEME_DRACULA) && !theme_mode_is_dark(THEME_SOLARIZED));
    for (int m = THEME_LIGHT; m < THEME_MODE_COUNT; m++) {
        theme_apply((ThemeMode)m);
        CHECK(theme_current() == m);
        CHECK(memcmp(&g_theme, theme_palette((ThemeMode)m), sizeof(Theme)) == 0);
        // body text clearly differs from the panel it sits on
        int d = abs(g_theme.text.r - g_theme.panel.r) + abs(g_theme.text.g - g_theme.panel.g) + abs(g_theme.text.b - g_theme.panel.b);
        CHECK(d > 400);
    }
    // official palette anchors
    CHECK(theme_palette(THEME_MOCHA)->panel.r == 30 && theme_palette(THEME_MOCHA)->panel.b == 46);      // base #1e1e2e
    CHECK(theme_palette(THEME_DRACULA)->panel.r == 40 && theme_palette(THEME_DRACULA)->panel.b == 54);  // background #282a36
    theme_apply(THEME_SYSTEM);
    CHECK(theme_current() == THEME_LIGHT);
}

static float px_alpha(const uint8_t *px, int w, int x, int y) { return px[(y * w + x) * 4 + 3] / 255.0f; }

static void test_iconraster(void) {
    IconCanvas c = { 0 };
    uint8_t px[16 * 16 * 4];
    IcColor white = { 1, 1, 1, 1 };
    // a horizontal 2 px line on pixel boundaries covers exactly two rows, fully
    ic_begin(&c, 16, 16);
    ic_capsule(&c, 2, 8, 14, 8, 2.0f, white);   // y 7..9 -> rows 7 and 8
    ic_to_rgba8(&c, px);
    CHECK(px_alpha(px, 16, 8, 7) > 0.99f && px_alpha(px, 16, 8, 8) > 0.99f);
    CHECK(px_alpha(px, 16, 8, 6) < 0.01f && px_alpha(px, 16, 8, 9) < 0.01f);
    // a 1 px line centred on a pixel row fills just that row
    ic_begin(&c, 16, 16);
    ic_capsule(&c, 2, 8.5f, 14, 8.5f, 1.0f, white);
    ic_to_rgba8(&c, px);
    CHECK(px_alpha(px, 16, 8, 8) > 0.99f && px_alpha(px, 16, 8, 7) < 0.01f);
    // filled circle: solid centre, empty corner, partial edge
    ic_begin(&c, 16, 16);
    ic_circle(&c, 8, 8, 5, white);
    ic_to_rgba8(&c, px);
    CHECK(px_alpha(px, 16, 8, 8) > 0.99f);
    CHECK(px_alpha(px, 16, 0, 0) < 0.01f);
    float edge = px_alpha(px, 16, 11, 11);   // centre (11.5, 11.5) lies on the rim: about half covered
    CHECK(edge > 0.1f && edge < 0.9f);
    // crescent: the cut-out disc stays empty
    ic_begin(&c, 16, 16);
    ic_crescent(&c, 8, 8, 6, 11, 5, 5, white);
    ic_to_rgba8(&c, px);
    CHECK(px_alpha(px, 16, 11, 5) < 0.01f);
    CHECK(px_alpha(px, 16, 4, 11) > 0.99f);
    ic_free(&c);
}

typedef struct { int n; char pkg[8][64]; char label[8][64]; bool sys[8]; } LabelLog;
static void collect_label(const char *pkg, const char *label, bool system, void *ud) {
    LabelLog *l = (LabelLog *)ud;
    if (l->n >= 8) return;
    snprintf(l->pkg[l->n], sizeof(l->pkg[0]), "%s", pkg);
    snprintf(l->label[l->n], sizeof(l->label[0]), "%s", label);
    l->sys[l->n] = system;
    l->n++;
}

static void test_applist(void) {
    // pm list packages -f, then the system and disabled lists
    const char *pm =
        "package:/data/app/~~Zk1Qx_w==/com.whatsapp-Ab9Tq==/base.apk=com.whatsapp\r\n"
        "package:/system/priv-app/Settings/Settings.apk=com.android.settings\n"
        "package:/system/app/Facebook/Facebook.apk=com.facebook.katana\n"
        "package:/data/app/bad/base.apk=evil;rm -rf /\n"   // not a package name: dropped
        "garbage line\n"
        APPLIST_SYSTEM_MARK "\n"
        "package:com.android.settings\n"
        "package:com.facebook.katana\n"
        APPLIST_DISABLED_MARK "\n"
        "package:com.facebook.katana\n";
    AppEntry *apps = NULL;
    int n = applist_parse_packages(pm, &apps);
    CHECK(n == 3);
    if (n == 3) {
        CHECK(!strcmp(apps[0].pkg, "com.android.settings"));   // sorted by package
        CHECK(!strcmp(apps[1].pkg, "com.facebook.katana"));
        CHECK(!strcmp(apps[2].pkg, "com.whatsapp"));
        CHECK(!strcmp(apps[2].apk, "/data/app/~~Zk1Qx_w==/com.whatsapp-Ab9Tq==/base.apk"));   // '=' inside the path
        CHECK(apps[0].system && !apps[0].disabled);
        CHECK(apps[1].system && apps[1].disabled);
        CHECK(!apps[2].system && !apps[2].disabled);
        CHECK(applist_find(apps, n, "com.whatsapp") == 2);
        CHECK(applist_find(apps, n, "com.facebook.katana") == 1);
        CHECK(applist_find(apps, n, "com.missing") == -1);
        CHECK(!strcmp(applist_display_name(&apps[2]), "com.whatsapp"));   // no name yet
    }
    free(apps);
    apps = NULL;
    CHECK(applist_parse_packages("cmd: Can't find service: package\n", &apps) == -1 && apps == NULL);
    CHECK(applist_parse_packages(APPLIST_SYSTEM_MARK "\n" APPLIST_DISABLED_MARK "\n", &apps) == -1);

    // scrcpy list_apps output (system apps first, long names on their own line)
    const char *scrcpy =
        "[server] INFO: Device: [samsung] SM-S911B (Android 15)\n"
        "[server] INFO: Processing Android apps... (this may take some time)\n"
        "[server] INFO: List of apps:\n"
        " * Settings                       com.android.settings\n"
        " - Lens Distortions: Photo Effects Editor\n"
        "                                  com.lensdistortions.ld\n"
        " - My  App                        com.example.my_app\n"
        " - \xd0\xaf\xd0\xbd\xd0\xb4\xd0\xb5\xd0\xba\xd1\x81 \xd0\x9a\xd0\xb0\xd1\x80\xd1\x82\xd1\x8b                   ru.yandex.yandexmaps\n";
    LabelLog log = { 0 };
    int c = applist_parse_labels(scrcpy, collect_label, &log);
    CHECK(c == 4 && log.n == 4);
    if (log.n == 4) {
        CHECK(!strcmp(log.pkg[0], "com.android.settings") && !strcmp(log.label[0], "Settings") && log.sys[0]);
        CHECK(!strcmp(log.pkg[1], "com.lensdistortions.ld") && !strcmp(log.label[1], "Lens Distortions: Photo Effects Editor") && !log.sys[1]);
        CHECK(!strcmp(log.pkg[2], "com.example.my_app") && !strcmp(log.label[2], "My  App"));
        CHECK(!strcmp(log.pkg[3], "ru.yandex.yandexmaps") && !strcmp(log.label[3], "\xd0\xaf\xd0\xbd\xd0\xb4\xd0\xb5\xd0\xba\xd1\x81 \xd0\x9a\xd0\xb0\xd1\x80\xd1\x82\xd1\x8b"));
    }
    log.n = 0;
    CHECK(applist_parse_labels("ERROR: Could not invoke method\n", collect_label, &log) == 0 && log.n == 0);

    // package names go into shell commands
    CHECK(applist_valid_package("com.whatsapp"));
    CHECK(applist_valid_package("com.example.my_app2"));
    CHECK(!applist_valid_package(""));
    CHECK(!applist_valid_package("com.x;reboot"));
    CHECK(!applist_valid_package("com.x y"));
    CHECK(!applist_valid_package("-k"));
    CHECK(!applist_valid_package("com.x'"));
    CHECK(!applist_valid_package("$(id)"));

    AppEntry a = { 0 }, b = { 0 };
    snprintf(a.pkg, sizeof(a.pkg), "com.spotify.music");
    snprintf(a.label, sizeof(a.label), "Spotify");
    snprintf(b.pkg, sizeof(b.pkg), "com.android.chrome");
    snprintf(b.label, sizeof(b.label), "chrome");
    CHECK(applist_matches(&a, "SPOT"));
    CHECK(applist_matches(&a, "music"));   // the package name counts too
    CHECK(applist_matches(&a, ""));
    CHECK(!applist_matches(&a, "chrome"));
    CHECK(!strcmp(applist_display_name(&a), "Spotify"));
    CHECK(applist_cmp(&b, &a) < 0);   // case-insensitive: chrome < Spotify
    CHECK(applist_cmp(&a, &b) > 0);
    CHECK(applist_cmp(&a, &a) == 0);
}


static void sha1_hex(const void *data, size_t len, char out[41]) {
    Sha1 c;
    unsigned char d[20];
    sha1_init(&c);
    sha1_update(&c, data, len);
    sha1_final(&c, d);
    for (int i = 0; i < 20; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
}

static void test_adbsetup(void) {
    // SHA-1 (FIPS 180 examples)
    char hex[41];
    sha1_hex("", 0, hex);
    CHECK_STR(hex, "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    sha1_hex("abc", 3, hex);
    CHECK_STR(hex, "a9993e364706816aba3e25717850c26c9cd0d89d");
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sha1_hex(two, strlen(two), hex);
    CHECK_STR(hex, "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    {   // a million 'a', fed in uneven pieces
        Sha1 c;
        unsigned char d[20];
        char block[777];
        memset(block, 'a', sizeof(block));
        sha1_init(&c);
        size_t left = 1000000;
        while (left) { size_t n = left < sizeof(block) ? left : sizeof(block); sha1_update(&c, block, n); left -= n; }
        sha1_final(&c, d);
        for (int i = 0; i < 20; i++) snprintf(hex + i * 2, 3, "%02x", d[i]);
        CHECK_STR(hex, "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
    }
    {   // sha1_file_hex
        char path[PLAT_PATH_MAX];
        snprintf(path, sizeof(path), "%s%ssha1-test.txt", plat_app_temp_dir(), PLAT_SEP_STR);
        FILE *f = plat_fopen(path, "wb");
        CHECK(f != NULL);
        if (f) { fputs("abc", f); fclose(f); }
        CHECK(sha1_file_hex(path, hex));
        CHECK_STR(hex, "a9993e364706816aba3e25717850c26c9cd0d89d");
        plat_remove_file(path);
        CHECK(!sha1_file_hex(path, hex));
    }

    // Google's repository index: newest stable archive for the host
    const char *xml =
        "<sdk:sdk-repository xmlns:sdk=\"x\">\n"
        "<remotePackage path=\"build-tools;30.0.0\"><revision><major>30</major></revision><channelRef ref=\"channel-0\"/>"
        "<archives><archive><complete><size>5</size><checksum type=\"sha1\">aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa</checksum>"
        "<url>build-tools.zip</url></complete><host-os>linux</host-os></archive></archives></remotePackage>\n"
        "<remotePackage path=\"platform-tools\">\n<revision>\n <major>37</major>\n <minor>0</minor>\n <micro>1</micro>\n</revision>\n"
        "<channelRef ref=\"channel-0\"/><archives>\n"
        "<archive><complete><size>9054187</size><checksum type=\"sha1\">477254AA5F903C15CF51001717BDF347FB6B53E0</checksum>"
        "<url>platform-tools_r37.0.1-linux.zip</url></complete><host-os>linux</host-os></archive>\n"
        "<archive><complete><size>8044989</size><checksum type=\"sha1\">e03e78b1d80b396f1c3358e31251cb31740e1110</checksum>"
        "<url>platform-tools_r37.0.1-win.zip</url></complete><host-os>windows</host-os></archive>\n"
        "</archives></remotePackage>\n"
        // newer, but a preview / another channel / another CPU: ignored
        "<remotePackage path=\"platform-tools\"><revision><major>38</major><minor>0</minor><micro>0</micro><preview>1</preview></revision>"
        "<channelRef ref=\"channel-0\"/><archives><archive><complete><size>1</size><checksum type=\"sha1\">1111111111111111111111111111111111111111</checksum>"
        "<url>p.zip</url></complete><host-os>linux</host-os></archive></archives></remotePackage>\n"
        "<remotePackage path=\"platform-tools\"><revision><major>38</major><minor>1</minor><micro>0</micro></revision>"
        "<channelRef ref=\"channel-2\"/><archives><archive><complete><size>1</size><checksum type=\"sha1\">2222222222222222222222222222222222222222</checksum>"
        "<url>beta.zip</url></complete><host-os>linux</host-os></archive></archives></remotePackage>\n"
        "<remotePackage path=\"platform-tools\"><revision><major>39</major><minor>0</minor><micro>0</micro></revision>"
        "<channelRef ref=\"channel-0\"/><archives><archive><complete><size>1</size><checksum type=\"sha1\">3333333333333333333333333333333333333333</checksum>"
        "<url>arm.zip</url></complete><host-os>linux</host-os><host-arch>aarch64</host-arch></archive></archives></remotePackage>\n"
        // older stable: loses to 37.0.1
        "<remotePackage path=\"platform-tools\"><revision><major>36</major><minor>9</minor><micro>9</micro></revision>"
        "<channelRef ref=\"channel-0\"/><archives><archive><complete><size>1</size><checksum type=\"sha1\">4444444444444444444444444444444444444444</checksum>"
        "<url>old.zip</url></complete><host-os>linux</host-os></archive></archives></remotePackage>\n"
        "</sdk:sdk-repository>\n";
    PlatformToolsArchive a;
    CHECK(adbsetup_parse_repository(xml, "linux", &a));
    CHECK_STR(a.url, "platform-tools_r37.0.1-linux.zip");
    CHECK_STR(a.sha1, "477254aa5f903c15cf51001717bdf347fb6b53e0");
    CHECK(a.size == 9054187);
    CHECK_STR(a.revision, "37.0.1");
    CHECK(adbsetup_parse_repository(xml, "windows", &a));
    CHECK_STR(a.url, "platform-tools_r37.0.1-win.zip");
    CHECK(a.size == 8044989);
    CHECK(!adbsetup_parse_repository(xml, "macosx", &a));
    CHECK(!adbsetup_parse_repository("<html>not found</html>", "linux", &a));
    CHECK(!adbsetup_parse_repository("<remotePackage path=\"platform-tools\"><revision><major>1", "linux", &a));   // cut off

    // `adb version`
    char v[64];
    CHECK(adbsetup_parse_version("Android Debug Bridge version 1.0.41\nVersion 36.0.0-13206524\nInstalled as /usr/bin/adb\nRunning on Linux 6.8 (x86_64)\n", v, sizeof(v)));
    CHECK_STR(v, "36.0.0-13206524");
    CHECK(adbsetup_parse_version("Android Debug Bridge version 1.0.39\r\nRevision debian\r\n", v, sizeof(v)));
    CHECK_STR(v, "1.0.39");
    CHECK(!adbsetup_parse_version("bash: adb: command not found\n", v, sizeof(v)));

    // zip entries that may be unpacked
    CHECK(adbsetup_safe_entry("platform-tools/adb"));
    CHECK(adbsetup_safe_entry("platform-tools/lib64/libc++.so"));
    CHECK(!adbsetup_safe_entry("platform-tools/"));
    CHECK(!adbsetup_safe_entry("other/adb"));
    CHECK(!adbsetup_safe_entry("/platform-tools/adb"));
    CHECK(!adbsetup_safe_entry("platform-tools/../../.bashrc"));
    CHECK(!adbsetup_safe_entry("platform-tools/x/../../evil"));
    CHECK(!adbsetup_safe_entry("platform-tools/./adb"));
    CHECK(!adbsetup_safe_entry("platform-tools//adb"));
    CHECK(!adbsetup_safe_entry("platform-tools/..\\evil.dll"));
    CHECK(!adbsetup_safe_entry("platform-tools/C:evil"));
    CHECK(!adbsetup_safe_entry("platform-tools/a\nb"));

    // Linux distributions from /etc/os-release
    CHECK(adbsetup_detect_distro("NAME=\"Ubuntu\"\nID=ubuntu\nID_LIKE=debian\n") == DISTRO_DEBIAN);
    CHECK(adbsetup_detect_distro("PRETTY_NAME=\"Linux Mint 22\"\nID=linuxmint\nID_LIKE=\"ubuntu debian\"\n") == DISTRO_DEBIAN);
    CHECK(adbsetup_detect_distro("ID=fedora\nVERSION_ID=41\n") == DISTRO_FEDORA);
    CHECK(adbsetup_detect_distro("ID=\"rocky\"\nID_LIKE=\"rhel centos fedora\"\n") == DISTRO_FEDORA);
    CHECK(adbsetup_detect_distro("ID=arch\n") == DISTRO_ARCH);
    CHECK(adbsetup_detect_distro("ID=manjaro\nID_LIKE=arch\n") == DISTRO_ARCH);
    CHECK(adbsetup_detect_distro("ID=\"opensuse-tumbleweed\"\nID_LIKE=\"opensuse suse\"\n") == DISTRO_SUSE);
    CHECK(adbsetup_detect_distro("ID=gentoo\n") == DISTRO_GENTOO);
    CHECK(adbsetup_detect_distro("ID=alpine\n") == DISTRO_ALPINE);
    CHECK(adbsetup_detect_distro("ID=somethingelse\nID_LIKE=debian\r\n") == DISTRO_DEBIAN);
    CHECK(adbsetup_detect_distro("ID=nixos\n") == DISTRO_UNKNOWN);
    CHECK(adbsetup_detect_distro("") == DISTRO_UNKNOWN);
    CHECK(adbsetup_detect_distro("IDX=arch\nVARIANT_ID=fedora\n") == DISTRO_UNKNOWN);   // other keys don't count
    for (int d = 0; d < DISTRO_COUNT; d++) {
        const DistroInfo *di = adbsetup_distro(d);
        CHECK(di && di->name[0] && di->command[0]);
    }
    CHECK(adbsetup_distro(-1) == NULL && adbsetup_distro(DISTRO_COUNT) == NULL);
    CHECK_STR(adbsetup_distro(DISTRO_DEBIAN)->command, "sudo apt install adb");
    CHECK_STR(adbsetup_distro(DISTRO_FEDORA)->command, "sudo dnf install android-tools");
    CHECK_STR(adbsetup_distro(DISTRO_ARCH)->command, "sudo pacman -S android-tools");

    // download source and destination
    CHECK(!strncmp(adbsetup_repo_base(), "https://dl.google.com/android/repository/", 41) || getenv("ADBUDDY_SDK_REPO"));
    CHECK(adbsetup_install_dir()[0] != 0);
}

int main(void) {
    test_strings();
    test_remote_paths();
    test_local_paths();
    test_format();
    test_shell_quote();
    test_uri_and_names();
    test_settings();
    test_yuv();
    test_themes();
    test_name_numbered();
    test_phone_volumes();
    test_iconraster();
    test_applist();
    test_adbsetup();
    printf("%d checks, %d failed\n", g_run, g_failed);
    return g_failed ? 1 : 0;
}
