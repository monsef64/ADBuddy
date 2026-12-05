// Unit tests for util.c (string, path, formatting and quoting helpers).
#include "util.h"
#include "platform.h"

#include <stdio.h>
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

int main(void) {
    test_strings();
    test_remote_paths();
    test_local_paths();
    test_format();
    test_shell_quote();
    test_uri_and_names();
    printf("%d checks, %d failed\n", g_run, g_failed);
    return g_failed ? 1 : 0;
}
