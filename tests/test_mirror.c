// Drives a mirroring session (mirror.h) against tools/fake_adb_server.py.
// Run through tests/run_mirror_test.py, which starts the server and checks the
// control messages it received.
//   test_mirror PORT SERIAL full|fallback|fail
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adb.h"
#include "mirror.h"
#include "platform.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } } while (0)

static int near(const uint8_t *px, int r, int g, int b) { return abs(px[0] - r) < 45 && abs(px[1] - g) < 45 && abs(px[2] - b) < 45; }

// Waits for a picture of the given size (0 = any); returns false on timeout or failure.
static bool wait_frame(Mirror *m, int wantW, int wantH, int timeoutMs, uint8_t *copy, int *w, int *h) {
    static uint32_t seq;
    uint64_t end = plat_time_ms() + (uint64_t)timeoutMs;
    while (plat_time_ms() < end) {
        char msg[512];
        MirrorState st = mirror_state(m, msg, sizeof(msg));
        if (st == MIRROR_FAILED || st == MIRROR_ENDED) { printf("session ended: %s\n", msg); return false; }
        const uint8_t *px;
        int fw, fh;
        if (mirror_lock_frame(m, &seq, &px, &fw, &fh)) {
            bool ok = (!wantW || fw == wantW) && (!wantH || fh == wantH);
            if (ok && copy) memcpy(copy, px, (size_t)fw * fh * 4);
            mirror_unlock_frame(m);
            if (ok) { *w = fw; *h = fh; return true; }
        }
        plat_sleep_ms(10);
    }
    return false;
}

static void check_picture(const uint8_t *px, int w, int h, bool anyBackground) {
    const uint8_t *bar = px + ((size_t)70 * w + w / 2) * 4;
    const uint8_t *bg = px + ((size_t)(h / 2 - 20) * w + w / 2) * 4;
    CHECK(near(bar, 255, 255, 255), "white bar is %d,%d,%d", bar[0], bar[1], bar[2]);
    bool red = near(bg, 220, 30, 30), green = near(bg, 30, 200, 60), blue = near(bg, 40, 60, 230);
    CHECK(anyBackground ? (red || green || blue) : red, "background is %d,%d,%d", bg[0], bg[1], bg[2]);
    CHECK(bar[3] == 255 && bg[3] == 255, "alpha");
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: test_mirror PORT SERIAL full|fallback|fail\n"); return 2; }
    plat_net_init();
    adb_set_server("127.0.0.1", atoi(argv[1]));
    const char *serial = argv[2], *mode = argv[3];

    char why[256];
    CHECK(mirror_supported(why, sizeof(why)), "not supported: %s", why);
    MirrorOptions opt = { .maxSize = 1024, .bitRate = 4000000, .maxFps = 30, .stayAwake = true };
    Mirror *m = mirror_start(serial, &opt);
    char desc[64];
    mirror_describe(m, desc, sizeof(desc));
    printf("mode %s, receiving: %s, fallback %d\n", mode, desc, mirror_is_fallback(m));

    if (!strcmp(mode, "fail")) {
        char msg[512] = "";
        MirrorState st = MIRROR_CONNECTING;
        for (int i = 0; i < 1000 && (st == MIRROR_CONNECTING || st == MIRROR_RUNNING); i++) { plat_sleep_ms(10); st = mirror_state(m, msg, sizeof(msg)); }
        printf("state %d: %s\n", st, msg);
        CHECK(st == MIRROR_FAILED || st == MIRROR_ENDED, "state %d", st);
        CHECK(strstr(msg, "Could not open video stream") != NULL, "message lacks the server error: %s", msg);
        mirror_stop(m);
        return failures ? 1 : 0;
    }

    CHECK(mirror_is_fallback(m) == !strcmp(mode, "fallback"), "fallback mode");
    static uint8_t pic[640 * 640 * 4];
    int w = 0, h = 0;
    bool got = wait_frame(m, 0, 0, 20000, pic, &w, &h);
    CHECK(got, "no picture");
    if (!got) { mirror_stop(m); return 1; }
    printf("first picture %dx%d\n", w, h);
    CHECK(w == 360 && h == 640, "picture %dx%d", w, h);
    check_picture(pic, w, h, !mirror_is_fallback(m));
    char name[64];
    mirror_device_name(m, name, sizeof(name));
    CHECK(!strcmp(name, "SM-S911B"), "device name '%s'", name);
    CHECK(mirror_state(m, NULL, 0) == MIRROR_RUNNING, "not running");
    int sw, sh;
    mirror_screen_size(m, &sw, &sh);
    CHECK(sw == 360 && sh == 640, "screen size %dx%d", sw, sh);

    // control: a tap, a drag, keys, text, scrolling, panels
    mirror_touch(m, AMOTION_DOWN, 0.5f, 0.25f);
    mirror_touch(m, AMOTION_MOVE, 0.5f, 0.5f);
    mirror_touch(m, AMOTION_UP, 1.0f, 1.0f);
    mirror_key(m, AKEYCODE_HOME, 0);
    mirror_text(m, "Hello wörld");
    mirror_scroll(m, 0.5f, 0.5f, 0.0f, -1.0f);
    mirror_back(m);
    mirror_expand_notifications(m);
    mirror_request_clipboard(m, 1);
    char *clip = NULL;
    for (int i = 0; i < 300 && !clip; i++) { plat_sleep_ms(10); clip = mirror_take_clipboard(m); }
    CHECK(clip && !strcmp(clip, "copied on the phone"), "clipboard from phone: %s", clip ? clip : "(none)");
    free(clip);
    mirror_set_clipboard(m, "from the computer", true);
    mirror_set_display_power(m, false);
    CHECK(!mirror_display_on(m), "display state");
    mirror_set_display_power(m, true);

    if (!mirror_is_fallback(m)) {
        float fps = 0;
        for (int i = 0; i < 150 && fps < 1; i++) { plat_sleep_ms(10); fps = mirror_fps(m); }
        plat_sleep_ms(1100);
        fps = mirror_fps(m);
        printf("fps %.1f\n", fps);
        CHECK(fps > 15, "fps %.1f", fps);
    }
    // rotation: a new session with the landscape stream
    mirror_rotate(m);
    got = wait_frame(m, 640, 360, 10000, pic, &w, &h);
    CHECK(got, "no landscape picture after rotating");
    if (got) {
        check_picture(pic, w, h, !mirror_is_fallback(m));
        mirror_screen_size(m, &sw, &sh);
        CHECK(sw == 640 && sh == 360, "screen size after rotation %dx%d", sw, sh);
        mirror_touch(m, AMOTION_DOWN, 0.0f, 0.0f);
        mirror_touch(m, AMOTION_UP, 0.0f, 0.0f);
    }
    plat_sleep_ms(300);   // let the queue drain
    mirror_stop(m);
    plat_sleep_ms(300);
    printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
