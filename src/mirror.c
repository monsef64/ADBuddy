// ADBuddy - phone screen mirroring and remote control (see mirror.h)
//
// Wire protocol (scrcpy 5.x, forward tunnel):
//   video socket   : 1 dummy byte, 64-byte device name, u32 codec id, then
//                    12-byte headers: session (MSB set: width, height) or
//                    media (u64 pts|flags, u32 size) followed by the packet
//   control socket : client -> device control messages (big endian),
//                    device -> client clipboard / ack messages
// Without video (screenshot fallback) the control socket is the first one and
// carries the dummy byte and the device name.
#include "mirror.h"

#include <raylib.h>   // LoadImageFromMemory: PNG decoding for the screenshot fallback
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adb.h"
#include "h264dec.h"
#include "platform.h"
#include "util.h"
#include "yuv.h"

#if defined(ADBUDDY_HAVE_SCRCPY_SERVER) && ADBUDDY_HAVE_SCRCPY_SERVER
#include "scrcpy_server_embedded.h"   // generated: scrcpy_server[], scrcpy_server_len
#endif
#ifndef ADBUDDY_SCRCPY_VERSION
#define ADBUDDY_SCRCPY_VERSION "5.0.1"
#endif

#define DEVICE_NAME_LEN 64
#define CODEC_H264 0x68323634u
#define FLAG_CONFIG   (UINT64_C(1) << 62)
#define FLAG_KEYFRAME (UINT64_C(1) << 61)
#define PTS_MASK      (FLAG_KEYFRAME - 1)
#define POINTER_ID_FINGER UINT64_C(0xFFFFFFFFFFFFFFFE)   // SC_POINTER_ID_GENERIC_FINGER (-2)
#define QUEUE_MAX (1u << 20)

enum {   // control message types
    CTL_INJECT_KEYCODE = 0, CTL_INJECT_TEXT = 1, CTL_INJECT_TOUCH = 2, CTL_INJECT_SCROLL = 3, CTL_BACK_OR_SCREEN_ON = 4,
    CTL_EXPAND_NOTIFICATIONS = 5, CTL_EXPAND_SETTINGS = 6, CTL_COLLAPSE_PANELS = 7, CTL_GET_CLIPBOARD = 8,
    CTL_SET_CLIPBOARD = 9, CTL_SET_DISPLAY_POWER = 10, CTL_ROTATE_DEVICE = 11,
};

struct Mirror {
    PlatMutex *mu;          // state, sockets, refs
    PlatCond  *cv;          // send queue
    int        refs;
    bool       stopping;
    char       serial[128];
    MirrorOptions opt;
    uint32_t   scid;

    MirrorState state;
    char       msg[512];
    char       deviceName[DEVICE_NAME_LEN];
    bool       fallback;
    char       decoder[64];
    bool       shellDone;
    char       log[4096];   // server output (for error messages)
    size_t     logLen;

    PlatSocket shell, video, control;

    // pictures: the worker fills `back`, publish() swaps it with `front`
    PlatMutex *frameMu;
    uint8_t   *front, *back;
    size_t     frontCap, backCap;
    int        frontW, frontH;
    uint32_t   frameSeq;
    int        screenW, screenH;      // coordinate space for control messages
    int        frames;
    uint64_t   fpsT0;
    float      fps;

    // outgoing control messages
    uint8_t   *queue;
    size_t     queueLen, queueCap;
    bool       displayOn;
    bool       screenOffPending;
    char      *clip;
};

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)(v >> 32)); wr32(p + 4, (uint32_t)v); }
static uint32_t rd32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint64_t rd64(const uint8_t *p) { return ((uint64_t)rd32(p) << 32) | rd32(p + 4); }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

static bool debug_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("ADBUDDY_MIRROR_DEBUG"); on = e && e[0] && strcmp(e, "0") != 0; }
    return on == 1;
}

static void retain(Mirror *m) { plat_mutex_lock(m->mu); m->refs++; plat_mutex_unlock(m->mu); }

static void release(Mirror *m) {
    plat_mutex_lock(m->mu);
    int r = --m->refs;
    plat_mutex_unlock(m->mu);
    if (r > 0) return;
    plat_sock_close(m->shell);
    plat_sock_close(m->video);
    plat_sock_close(m->control);
    free(m->front);
    free(m->back);
    free(m->queue);
    free(m->clip);
    plat_mutex_destroy(m->frameMu);
    plat_cond_destroy(m->cv);
    plat_mutex_destroy(m->mu);
    free(m);
}

static bool stopping(Mirror *m) {
    plat_mutex_lock(m->mu);
    bool s = m->stopping;
    plat_mutex_unlock(m->mu);
    return s;
}

// Registers a socket so mirror_stop() can unblock it. False if already stopping.
static bool adopt_socket(Mirror *m, PlatSocket *slot, PlatSocket s) {
    plat_mutex_lock(m->mu);
    *slot = s;
    bool stop = m->stopping;
    if (stop) plat_sock_shutdown(s);
    plat_mutex_unlock(m->mu);
    return !stop;
}

static void set_state(Mirror *m, MirrorState st, const char *fmt, ...) {
    plat_mutex_lock(m->mu);
    if (!m->stopping && (m->state == MIRROR_CONNECTING || m->state == MIRROR_RUNNING)) {
        m->state = st;
        if (fmt) {
            va_list ap;
            va_start(ap, fmt);
            vsnprintf(m->msg, sizeof(m->msg), fmt, ap);
            va_end(ap);
        }
    }
    plat_mutex_unlock(m->mu);
    if (debug_on() && fmt) fprintf(stderr, "[mirror] state %d: %s\n", (int)st, m->msg);
}

// The most useful line of the server output for an error message.
static void server_error(Mirror *m, char *out, size_t cap) {
    out[0] = 0;
    plat_mutex_lock(m->mu);
    const char *keys[] = { "ERROR: ", "Exception: ", "Exception", "error:", NULL };
    for (int k = 0; keys[k] && !out[0]; k++) {
        const char *p = strstr(m->log, keys[k]);
        if (!p) continue;
        const char *start = p;
        while (start > m->log && start[-1] != '\n') start--;
        if (!strncmp(start, "[server] ", 9)) start += 9;
        if (!strncmp(start, "ERROR: ", 7)) start += 7;
        const char *end = strchr(p, '\n');
        size_t n = end ? (size_t)(end - start) : strlen(start);
        if (n >= cap) n = cap - 1;
        memcpy(out, start, n);
        out[n] = 0;
        if (n && out[n - 1] == '\r') out[n - 1] = 0;
    }
    plat_mutex_unlock(m->mu);
}

// ---------------------------------------------------------------------------
// scrcpy server blob
// ---------------------------------------------------------------------------
static const uint8_t *g_blob;
static size_t g_blobLen;
static char g_blobWhy[256];

static bool load_blob(void) {
    static bool tried;
    if (tried) return g_blob != NULL;
    tried = true;
    char path[PLAT_PATH_MAX] = "";
    const char *env = getenv("ADBUDDY_SCRCPY_SERVER");
    if (env && env[0]) str_copy(path, sizeof(path), env);
#if defined(ADBUDDY_HAVE_SCRCPY_SERVER) && ADBUDDY_HAVE_SCRCPY_SERVER
    if (!path[0]) { g_blob = scrcpy_server; g_blobLen = scrcpy_server_len; return true; }
#endif
    if (!path[0]) {
        snprintf(path, sizeof(path), "%s%cscrcpy-server", plat_exe_dir(), PLAT_SEP);
        if (!plat_exists(path)) {
            snprintf(g_blobWhy, sizeof(g_blobWhy), "this build does not include the scrcpy server (rebuild with network access or -DADBUDDY_SCRCPY_SERVER=FILE)");
            return false;
        }
    }
    FILE *f = plat_fopen(path, "rb");
    if (!f) { snprintf(g_blobWhy, sizeof(g_blobWhy), "cannot read %s", path); return false; }
    size_t cap = 1 << 20, len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    for (;;) {
        if (len == cap) { cap *= 2; buf = (uint8_t *)realloc(buf, cap); }
        size_t r = fread(buf + len, 1, cap - len, f);
        if (r == 0) break;
        len += r;
    }
    fclose(f);
    if (len == 0) { free(buf); snprintf(g_blobWhy, sizeof(g_blobWhy), "%s is empty", path); return false; }
    g_blob = buf;
    g_blobLen = len;
    return true;
}

bool mirror_supported(char *why, size_t cap) {
    bool ok = load_blob();
    if (!ok && why && cap) snprintf(why, cap, "%s", g_blobWhy);
    return ok;
}

const char *mirror_server_version(void) { return ADBUDDY_SCRCPY_VERSION; }

// `tag` keeps the local copy apart for each user of the server (the screen session
// and the app list may push at the same time).
static bool push_server(const char *serial, const char *remote, const char *tag, char *err, size_t cap) {
    char features[1024] = "";
    adb_get_features(serial, features, sizeof(features), err, cap);
    AdbConn c;
    if (!adb_sync_open(&c, serial, features)) { str_copy(err, cap, c.err); return false; }
    uint32_t mode = 0;
    uint64_t size = 0;
    int64_t mtime = 0;
    bool exists = false;
    if (adb_sync_stat(&c, remote, &mode, &size, &mtime, &exists) && exists && size == g_blobLen) {
        adb_sync_close(&c);   // already there (the file name contains the version)
        return true;
    }
    char local[PLAT_PATH_MAX];
    snprintf(local, sizeof(local), "%s%cscrcpy-server-%s%s.jar", plat_app_temp_dir(), PLAT_SEP, ADBUDDY_SCRCPY_VERSION, tag);
    bool ok = true;
    if (!plat_exists(local)) {
        FILE *f = plat_fopen(local, "wb");
        ok = f && fwrite(g_blob, 1, g_blobLen, f) == g_blobLen;
        if (f) fclose(f);
        if (!ok) { snprintf(err, cap, "cannot write %s", local); plat_remove_file(local); }
    }
    if (ok) {
        ok = adb_sync_push(&c, local, remote, 0644, plat_unix_time(), NULL, NULL);
        if (!ok) str_copy(err, cap, c.err);
    }
    adb_sync_close(&c);
    return ok;
}

char *mirror_list_apps(const char *serial, char *err, size_t cap) {
    if (!load_blob()) { str_copy(err, cap, g_blobWhy); return NULL; }
    char remote[160];
    // its own copy on the phone too, so it never races a screen session's upload
    snprintf(remote, sizeof(remote), "/data/local/tmp/adbuddy-scrcpy-server-%s-apps.jar", ADBUDDY_SCRCPY_VERSION);
    if (!push_server(serial, remote, "-apps", err, cap)) return NULL;
    char cmd[512];
    // cleanup=false: keep the jar for the next screen session (list mode would delete it)
    snprintf(cmd, sizeof(cmd), "CLASSPATH=%s app_process / com.genymobile.scrcpy.Server %s list_apps=true log_level=info cleanup=false",
             remote, ADBUDDY_SCRCPY_VERSION);
    size_t outCap = 1 << 20;
    char *out = (char *)malloc(outCap);
    if (!out) { str_copy(err, cap, "out of memory"); return NULL; }
    if (!adb_shell(serial, cmd, out, outCap, err, cap)) { free(out); return NULL; }
    return out;
}

// ---------------------------------------------------------------------------
// threads
// ---------------------------------------------------------------------------
static void shell_reader(void *arg) {
    Mirror *m = (Mirror *)arg;
    char buf[1024];
    for (;;) {
        int n = plat_sock_recv_some(m->shell, buf, sizeof(buf));
        if (n <= 0) break;
        if (debug_on()) fprintf(stderr, "[scrcpy-server] %.*s", n, buf);
        plat_mutex_lock(m->mu);
        if (m->logLen + (size_t)n >= sizeof(m->log)) {   // keep the start (errors come early) and the tail
            size_t keep = sizeof(m->log) / 2;
            memmove(m->log + keep / 2, m->log + m->logLen - keep / 2, keep / 2);
            m->logLen = keep;
        }
        size_t c = (size_t)n < sizeof(m->log) - 1 - m->logLen ? (size_t)n : sizeof(m->log) - 1 - m->logLen;
        memcpy(m->log + m->logLen, buf, c);
        m->logLen += c;
        m->log[m->logLen] = 0;
        plat_mutex_unlock(m->mu);
    }
    plat_mutex_lock(m->mu);
    m->shellDone = true;
    plat_mutex_unlock(m->mu);
    release(m);
}

// Device -> client messages on the control socket.
static void control_reader(void *arg) {
    Mirror *m = (Mirror *)arg;
    PlatSocket s = m->control;
    for (;;) {
        uint8_t type;
        if (!plat_sock_recv_all(s, &type, 1)) break;
        if (type == 0) {   // clipboard
            uint8_t lb[4];
            if (!plat_sock_recv_all(s, lb, 4)) break;
            uint32_t len = rd32(lb);
            if (len > (1u << 20)) break;
            char *text = (char *)malloc(len + 1);
            if (!plat_sock_recv_all(s, text, len)) { free(text); break; }
            text[len] = 0;
            plat_mutex_lock(m->mu);
            free(m->clip);
            m->clip = text;
            plat_mutex_unlock(m->mu);
        } else if (type == 1) {   // clipboard ack
            uint8_t seq[8];
            if (!plat_sock_recv_all(s, seq, 8)) break;
        } else if (type == 2) {   // uhid output (not used)
            uint8_t h[4];
            if (!plat_sock_recv_all(s, h, 4)) break;
            uint16_t size = rd16(h + 2);
            uint8_t skip[65536];
            if (size && !plat_sock_recv_all(s, skip, size)) break;
        } else {
            break;
        }
    }
    release(m);
}

// Sends queued control messages, so a slow socket never blocks the UI.
static void control_writer(void *arg) {
    Mirror *m = (Mirror *)arg;
    uint8_t *buf = NULL;
    size_t cap = 0;
    plat_mutex_lock(m->mu);
    for (;;) {
        while (!m->stopping && m->queueLen == 0) plat_cond_wait(m->cv, m->mu, 500);
        if (m->stopping) break;
        size_t n = m->queueLen;
        if (n > cap) { free(buf); buf = (uint8_t *)malloc(n); cap = n; }
        memcpy(buf, m->queue, n);
        m->queueLen = 0;
        PlatSocket s = m->control;
        plat_mutex_unlock(m->mu);
        bool ok = s != PLAT_INVALID_SOCKET && plat_sock_send_all(s, buf, n);
        plat_mutex_lock(m->mu);
        if (!ok) break;
    }
    plat_mutex_unlock(m->mu);
    free(buf);
    release(m);
}

static void enqueue(Mirror *m, const uint8_t *msg, size_t len) {
    if (!m) return;
    plat_mutex_lock(m->mu);
    if (m->state == MIRROR_RUNNING && m->control != PLAT_INVALID_SOCKET && m->queueLen + len <= QUEUE_MAX) {
        if (m->queueLen + len > m->queueCap) {
            size_t nc = m->queueCap ? m->queueCap * 2 : 4096;
            while (nc < m->queueLen + len) nc *= 2;
            m->queue = (uint8_t *)realloc(m->queue, nc);
            m->queueCap = nc;
        }
        memcpy(m->queue + m->queueLen, msg, len);
        m->queueLen += len;
        plat_cond_broadcast(m->cv);
    }
    plat_mutex_unlock(m->mu);
}

static uint8_t *ensure_back(Mirror *m, size_t bytes) {
    if (m->backCap < bytes) {
        free(m->back);
        m->back = (uint8_t *)malloc(bytes);
        m->backCap = m->back ? bytes : 0;
    }
    return m->back;
}

static void publish(Mirror *m, int w, int h) {
    plat_mutex_lock(m->frameMu);
    uint8_t *t = m->front; m->front = m->back; m->back = t;
    size_t tc = m->frontCap; m->frontCap = m->backCap; m->backCap = tc;
    m->frontW = w;
    m->frontH = h;
    m->frameSeq++;
    m->frames++;
    uint64_t now = plat_time_ms();
    if (!m->fpsT0) m->fpsT0 = now;
    if (now - m->fpsT0 >= 1000) {
        m->fps = (float)m->frames * 1000.0f / (float)(now - m->fpsT0);
        m->frames = 0;
        m->fpsT0 = now;
    }
    plat_mutex_unlock(m->frameMu);
    plat_mutex_lock(m->mu);
    if (m->state == MIRROR_CONNECTING && !m->stopping) m->state = MIRROR_RUNNING;
    bool off = m->screenOffPending;
    m->screenOffPending = false;
    plat_mutex_unlock(m->mu);
    if (off) mirror_set_display_power(m, false);
}

static void set_screen_size(Mirror *m, int w, int h) {
    plat_mutex_lock(m->frameMu);
    m->screenW = w;
    m->screenH = h;
    plat_mutex_unlock(m->frameMu);
}

static void video_loop(Mirror *m) {
    PlatSocket s = m->video;
    uint8_t hdr[12];
    if (!plat_sock_recv_all(s, hdr, 4)) { set_state(m, MIRROR_ENDED, _("The phone closed the video stream")); return; }
    uint32_t codec = rd32(hdr);
    if (codec == 0) { set_state(m, MIRROR_FAILED, _("The phone refused to capture its screen")); return; }
    if (codec == 1) {
        char e[256];
        server_error(m, e, sizeof(e));
        set_state(m, MIRROR_FAILED, _("The phone's video encoder could not be started%s%s"), e[0] ? ": " : "", e);
        return;
    }
    if (codec != CODEC_H264) { set_state(m, MIRROR_FAILED, "Unexpected video codec 0x%08x", codec); return; }

    H264Dec *dec = NULL;
    uint8_t *pkt = NULL, *config = NULL;
    size_t pktCap = 0, configLen = 0;
    int errors = 0;
    char err[256] = "";
    while (!stopping(m)) {
        if (!plat_sock_recv_all(s, hdr, 12)) break;
        if (hdr[0] & 0x80) {   // session: (new) video size, the encoder restarts
            int w = (int)rd32(hdr + 4), h = (int)rd32(hdr + 8);
            if (w <= 0 || h <= 0 || w > 16384 || h > 16384) { set_state(m, MIRROR_FAILED, "Invalid video size %dx%d", w, h); break; }
            set_screen_size(m, w, h);
            h264dec_destroy(dec);
            dec = h264dec_create(err, sizeof(err));
            if (!dec) { set_state(m, MIRROR_FAILED, _("Video decoder: %s"), err); break; }
            configLen = 0;
            errors = 0;
            if (debug_on()) fprintf(stderr, "[mirror] session %dx%d\n", w, h);
            continue;
        }
        uint64_t ptsFlags = rd64(hdr);
        uint32_t len = rd32(hdr + 8);
        if (len == 0 || len > (64u << 20)) { set_state(m, MIRROR_FAILED, "Invalid video packet"); break; }
        size_t need = configLen + len;
        if (need > pktCap) { pktCap = need + 65536; pkt = (uint8_t *)realloc(pkt, pktCap); }
        if (!plat_sock_recv_all(s, pkt + configLen, len)) break;
        if (ptsFlags & FLAG_CONFIG) {   // SPS/PPS: prepend to the next picture
            config = (uint8_t *)realloc(config, len);
            memcpy(config, pkt + configLen, len);
            memmove(pkt, pkt + configLen, len);
            configLen = len;
            memcpy(pkt, config, configLen);
            continue;
        }
        if (!dec) continue;
        if (configLen) memcpy(pkt, config, configLen);
        DecFrame f;
        int r = h264dec_decode(dec, pkt, need, (int64_t)(ptsFlags & PTS_MASK), &f);
        configLen = 0;
        if (r < 0) {
            if (++errors == 50) set_state(m, MIRROR_FAILED, _("The video decoder keeps failing"));
            continue;
        }
        if (r == 0) continue;
        errors = 0;
        uint8_t *dst = ensure_back(m, (size_t)f.width * (size_t)f.height * 4);
        if (!dst) continue;
        YuvMatrix mat = yuv_default_matrix(f.width, f.height);
        if (f.fmt == DEC_FMT_NV12)
            yuv_nv12_to_rgba(f.data[0], f.stride[0], f.data[1], f.stride[1], f.width, f.height, dst, f.width * 4, mat, f.fullRange);
        else
            yuv_i420_to_rgba(f.data[0], f.stride[0], f.data[1], f.stride[1], f.data[2], f.stride[2], f.width, f.height, dst, f.width * 4, mat, f.fullRange);
        publish(m, f.width, f.height);
    }
    h264dec_destroy(dec);
    free(pkt);
    free(config);
    if (!stopping(m)) {
        char e[256];
        server_error(m, e, sizeof(e));
        if (e[0]) set_state(m, MIRROR_ENDED, _("Mirroring stopped: %s"), e);
        else set_state(m, MIRROR_ENDED, _("The phone disconnected"));
    }
}

// No decoder: poll `screencap -p` (PNG) over the exec service.
static void screenshot_loop(Mirror *m) {
    uint8_t *buf = NULL;
    size_t cap = 0;
    int failures = 0;
    char err[ADB_ERR_MAX];
    while (!stopping(m)) {
        uint64_t t0 = plat_time_ms();
        size_t len = 0;
        PlatSocket s = adb_open_service(m->serial, "exec:screencap -p", err, sizeof(err));
        if (s != PLAT_INVALID_SOCKET) {
            plat_sock_set_timeout(s, 15000);
            for (;;) {
                if (len + 65536 > cap) { cap = cap ? cap * 2 : (4u << 20); buf = (uint8_t *)realloc(buf, cap); }
                int n = plat_sock_recv_some(s, buf + len, cap - len);
                if (n <= 0) break;
                len += (size_t)n;
            }
            plat_sock_close(s);
        }
        Image img = { 0 };
        if (len > 8) img = LoadImageFromMemory(".png", buf, (int)len);
        if (img.data && img.width > 0 && img.height > 0) {
            failures = 0;
            ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
            uint8_t *dst = ensure_back(m, (size_t)img.width * (size_t)img.height * 4);
            if (dst) {
                memcpy(dst, img.data, (size_t)img.width * (size_t)img.height * 4);
                set_screen_size(m, img.width, img.height);
                publish(m, img.width, img.height);
            }
            UnloadImage(img);
        } else if (++failures >= 4 && !stopping(m)) {
            set_state(m, MIRROR_FAILED, _("Could not take screenshots of the phone%s%s"), s == PLAT_INVALID_SOCKET ? ": " : "",
                      s == PLAT_INVALID_SOCKET ? err : "");
            break;
        }
        uint64_t dt = plat_time_ms() - t0;
        if (dt < 120) plat_sleep_ms((int)(120 - dt));
    }
    free(buf);
}

static void worker(void *arg) {
    Mirror *m = (Mirror *)arg;
    char err[ADB_ERR_MAX] = "";
    char remote[160];
    snprintf(remote, sizeof(remote), "/data/local/tmp/adbuddy-scrcpy-server-%s.jar", ADBUDDY_SCRCPY_VERSION);

    if (!push_server(m->serial, remote, "", err, sizeof(err))) {
        set_state(m, MIRROR_FAILED, _("Could not copy the mirroring service to the phone: %s"), err);
        goto out;
    }
    if (stopping(m)) goto out;

    char cmd[1024];
    int maxSize = m->opt.maxSize > 0 ? m->opt.maxSize : 0;
    snprintf(cmd, sizeof(cmd),
             "shell:CLASSPATH=%s app_process / com.genymobile.scrcpy.Server %s scid=%08x log_level=info tunnel_forward=true "
             "audio=false video=%s control=true video_codec=h264 max_size=%d video_bit_rate=%d max_fps=%d "
             "clipboard_autosync=false cleanup=true power_on=true stay_awake=%s",
             remote, ADBUDDY_SCRCPY_VERSION, m->scid, m->fallback ? "false" : "true", maxSize,
             m->opt.bitRate > 0 ? m->opt.bitRate : 8000000, m->opt.maxFps > 0 ? m->opt.maxFps : 60, m->opt.stayAwake ? "true" : "false");
    PlatSocket sh = adb_open_service(m->serial, cmd, err, sizeof(err));
    if (sh == PLAT_INVALID_SOCKET) { set_state(m, MIRROR_FAILED, _("Could not start the mirroring service: %s"), err); goto out; }
    plat_sock_set_timeout(sh, 0);
    if (!adopt_socket(m, &m->shell, sh)) goto out;
    retain(m);
    if (!plat_thread_start(shell_reader, m)) release(m);

    char name[64];
    snprintf(name, sizeof(name), "localabstract:scrcpy_%08x", m->scid);
    PlatSocket first = PLAT_INVALID_SOCKET;
    for (int attempt = 0; attempt < 100 && !stopping(m); attempt++) {   // ~10 s: the JVM needs a moment to start
        PlatSocket s = adb_open_service(m->serial, name, err, sizeof(err));
        if (s != PLAT_INVALID_SOCKET) {
            plat_sock_set_timeout(s, 3000);
            uint8_t b;
            if (plat_sock_recv_all(s, &b, 1)) { first = s; break; }
            plat_sock_close(s);
        }
        plat_mutex_lock(m->mu);
        bool dead = m->shellDone;
        plat_mutex_unlock(m->mu);
        if (dead) break;
        plat_sleep_ms(100);
    }
    if (first == PLAT_INVALID_SOCKET) {
        if (!stopping(m)) {
            plat_sleep_ms(200);   // let the last server output arrive
            char e[256];
            server_error(m, e, sizeof(e));
            set_state(m, MIRROR_FAILED, _("The phone did not start the mirroring service%s%s"), e[0] ? ": " : "", e[0] ? e : _(" (Android 5.0 or newer is needed)"));
        }
        goto out;
    }
    PlatSocket control = PLAT_INVALID_SOCKET;
    if (!m->fallback) {
        if (!adopt_socket(m, &m->video, first)) goto out;
        control = adb_open_service(m->serial, name, err, sizeof(err));
        if (control == PLAT_INVALID_SOCKET) { set_state(m, MIRROR_FAILED, _("Could not open the control channel: %s"), err); goto out; }
    } else {
        control = first;
    }
    if (!adopt_socket(m, &m->control, control)) goto out;
    char devName[DEVICE_NAME_LEN];
    if (!plat_sock_recv_all(first, devName, DEVICE_NAME_LEN)) { set_state(m, MIRROR_FAILED, _("The mirroring service did not answer")); goto out; }
    devName[DEVICE_NAME_LEN - 1] = 0;
    plat_sock_set_timeout(first, 0);
    plat_sock_set_timeout(control, 0);
    plat_sock_set_nodelay(control, true);
    plat_mutex_lock(m->mu);
    memcpy(m->deviceName, devName, DEVICE_NAME_LEN);
    plat_mutex_unlock(m->mu);

    retain(m);
    if (!plat_thread_start(control_reader, m)) release(m);
    retain(m);
    if (!plat_thread_start(control_writer, m)) release(m);

    if (m->opt.screenOff) {   // queued: delivered once the session is running
        plat_mutex_lock(m->mu);
        m->screenOffPending = true;
        plat_mutex_unlock(m->mu);
    }
    if (m->fallback) screenshot_loop(m);
    else video_loop(m);

out:
    release(m);
}

// ---------------------------------------------------------------------------
// public API
// ---------------------------------------------------------------------------
Mirror *mirror_start(const char *serial, const MirrorOptions *opt) {
    Mirror *m = (Mirror *)calloc(1, sizeof(Mirror));
    m->mu = plat_mutex_create();
    m->cv = plat_cond_create();
    m->frameMu = plat_mutex_create();
    m->refs = 1;   // the owner
    str_copy(m->serial, sizeof(m->serial), serial);
    if (opt) m->opt = *opt;
    m->shell = m->video = m->control = PLAT_INVALID_SOCKET;
    m->state = MIRROR_CONNECTING;
    m->displayOn = true;
    uint64_t seed = plat_time_ms() ^ ((uint64_t)(uintptr_t)m << 7) ^ (uint64_t)plat_unix_time();
    seed ^= seed >> 33; seed *= UINT64_C(0xff51afd7ed558ccd); seed ^= seed >> 33;
    m->scid = (uint32_t)seed & 0x7fffffffu;
    snprintf(m->msg, sizeof(m->msg), _("Starting..."));

    char why[256];
    if (!mirror_supported(why, sizeof(why))) {
        m->state = MIRROR_FAILED;
        snprintf(m->msg, sizeof(m->msg), _("Screen mirroring is unavailable: %s"), why);
        return m;
    }
    m->fallback = !h264dec_available(why, sizeof(why));
    if (m->fallback) {
        snprintf(m->decoder, sizeof(m->decoder), "screenshots");
        fprintf(stderr, "[mirror] no video decoder (%s); using screenshots\n", why);
    } else {
        snprintf(m->decoder, sizeof(m->decoder), "H.264 · %s", h264dec_backend());
    }
    retain(m);
    if (!plat_thread_start(worker, m)) {
        release(m);
        m->state = MIRROR_FAILED;
        snprintf(m->msg, sizeof(m->msg), _("Could not start a thread"));
    }
    return m;
}

void mirror_stop(Mirror *m) {
    if (!m) return;
    plat_mutex_lock(m->mu);
    if (m->control != PLAT_INVALID_SOCKET && m->queueLen == 0 && m->state == MIRROR_RUNNING && !m->displayOn) {
        // the server's cleanup restores the display, but turn it on right away too
        uint8_t b[2] = { CTL_SET_DISPLAY_POWER, 1 };
        plat_sock_send_all(m->control, b, 2);
    }
    m->stopping = true;
    plat_sock_shutdown(m->shell);
    plat_sock_shutdown(m->video);
    plat_sock_shutdown(m->control);
    plat_cond_broadcast(m->cv);
    plat_mutex_unlock(m->mu);
    release(m);
}

MirrorState mirror_state(Mirror *m, char *message, size_t cap) {
    plat_mutex_lock(m->mu);
    MirrorState s = m->state;
    if (message && cap) str_copy(message, cap, m->msg);
    plat_mutex_unlock(m->mu);
    return s;
}

const char *mirror_serial(Mirror *m) { return m->serial; }

void mirror_device_name(Mirror *m, char *out, size_t cap) {
    plat_mutex_lock(m->mu);
    str_copy(out, cap, m->deviceName);
    plat_mutex_unlock(m->mu);
}

bool mirror_is_fallback(Mirror *m) { return m->fallback; }

void mirror_describe(Mirror *m, char *out, size_t cap) { str_copy(out, cap, m->decoder); }

float mirror_fps(Mirror *m) {
    plat_mutex_lock(m->frameMu);
    float f = m->fps;
    if (m->fpsT0 && plat_time_ms() - m->fpsT0 > 2000) f = 0;   // no pictures lately (static screen)
    plat_mutex_unlock(m->frameMu);
    return f;
}

bool mirror_lock_frame(Mirror *m, uint32_t *seq, const uint8_t **rgba, int *w, int *h) {
    plat_mutex_lock(m->frameMu);
    if (!m->front || m->frameSeq == *seq) { plat_mutex_unlock(m->frameMu); return false; }
    *seq = m->frameSeq;
    *rgba = m->front;
    *w = m->frontW;
    *h = m->frontH;
    return true;   // unlocked by mirror_unlock_frame
}

void mirror_unlock_frame(Mirror *m) { plat_mutex_unlock(m->frameMu); }

void mirror_screen_size(Mirror *m, int *w, int *h) {
    plat_mutex_lock(m->frameMu);
    *w = m->screenW;
    *h = m->screenH;
    plat_mutex_unlock(m->frameMu);
}

static bool to_screen(Mirror *m, float nx, float ny, int *x, int *y, int *w, int *h) {
    mirror_screen_size(m, w, h);
    if (*w <= 0 || *h <= 0) return false;
    nx = nx < 0 ? 0 : nx > 1 ? 1 : nx;
    ny = ny < 0 ? 0 : ny > 1 ? 1 : ny;
    *x = (int)(nx * (float)(*w - 1) + 0.5f);
    *y = (int)(ny * (float)(*h - 1) + 0.5f);
    return true;
}

void mirror_touch(Mirror *m, int action, float nx, float ny) {
    int x, y, w, h;
    if (!m || !to_screen(m, nx, ny, &x, &y, &w, &h)) return;
    uint8_t b[32];
    b[0] = CTL_INJECT_TOUCH;
    b[1] = (uint8_t)action;
    wr64(b + 2, POINTER_ID_FINGER);
    wr32(b + 10, (uint32_t)x);
    wr32(b + 14, (uint32_t)y);
    wr16(b + 18, (uint16_t)w);
    wr16(b + 20, (uint16_t)h);
    wr16(b + 22, action == AMOTION_UP ? 0 : 0xffff);   // pressure
    wr32(b + 24, 0);   // action button
    wr32(b + 28, 0);   // buttons
    enqueue(m, b, sizeof(b));
}

static int16_t to_i16fp(float v) {   // [-1, 1] -> signed 16-bit fixed point
    if (v > 1) v = 1;
    if (v < -1) v = -1;
    int i = (int)(v * 32768.0f);
    if (i > 32767) i = 32767;
    if (i < -32768) i = -32768;
    return (int16_t)i;
}

void mirror_scroll(Mirror *m, float nx, float ny, float hs, float vs) {
    int x, y, w, h;
    if (!m || !to_screen(m, nx, ny, &x, &y, &w, &h)) return;
    uint8_t b[21];
    b[0] = CTL_INJECT_SCROLL;
    wr32(b + 1, (uint32_t)x);
    wr32(b + 5, (uint32_t)y);
    wr16(b + 9, (uint16_t)w);
    wr16(b + 11, (uint16_t)h);
    wr16(b + 13, (uint16_t)to_i16fp(hs / 16.0f));
    wr16(b + 15, (uint16_t)to_i16fp(vs / 16.0f));
    wr32(b + 17, 0);
    enqueue(m, b, sizeof(b));
}

void mirror_key_event(Mirror *m, int action, int keycode, int repeat, int meta) {
    uint8_t b[14];
    b[0] = CTL_INJECT_KEYCODE;
    b[1] = (uint8_t)action;
    wr32(b + 2, (uint32_t)keycode);
    wr32(b + 6, (uint32_t)repeat);
    wr32(b + 10, (uint32_t)meta);
    enqueue(m, b, sizeof(b));
}

void mirror_key(Mirror *m, int keycode, int meta) {
    mirror_key_event(m, 0, keycode, 0, meta);
    mirror_key_event(m, 1, keycode, 0, meta);
}

void mirror_text(Mirror *m, const char *utf8) {
    size_t n = strlen(utf8);
    while (n > 0) {   // at most 300 bytes per message, split on character boundaries
        size_t c = n > 300 ? 300 : n;
        while (c < n && c > 0 && ((unsigned char)utf8[c] & 0xC0) == 0x80) c--;
        uint8_t b[1 + 4 + 300];
        b[0] = CTL_INJECT_TEXT;
        wr32(b + 1, (uint32_t)c);
        memcpy(b + 5, utf8, c);
        enqueue(m, b, 5 + c);
        utf8 += c;
        n -= c;
    }
}

void mirror_back(Mirror *m) {
    uint8_t b[2] = { CTL_BACK_OR_SCREEN_ON, 0 };
    enqueue(m, b, 2);
    b[1] = 1;
    enqueue(m, b, 2);
}

static void simple(Mirror *m, uint8_t type) { enqueue(m, &type, 1); }
void mirror_expand_notifications(Mirror *m) { simple(m, CTL_EXPAND_NOTIFICATIONS); }
void mirror_expand_settings(Mirror *m) { simple(m, CTL_EXPAND_SETTINGS); }
void mirror_rotate(Mirror *m) { simple(m, CTL_ROTATE_DEVICE); }

void mirror_set_display_power(Mirror *m, bool on) {
    uint8_t b[2] = { CTL_SET_DISPLAY_POWER, (uint8_t)(on ? 1 : 0) };
    enqueue(m, b, 2);
    plat_mutex_lock(m->mu);
    m->displayOn = on;
    plat_mutex_unlock(m->mu);
}

bool mirror_display_on(Mirror *m) {
    plat_mutex_lock(m->mu);
    bool on = m->displayOn;
    plat_mutex_unlock(m->mu);
    return on;
}

void mirror_set_clipboard(Mirror *m, const char *utf8, bool paste) {
    size_t n = strlen(utf8);
    if (n > (1u << 18) - 14) n = (1u << 18) - 14;
    while (n > 0 && ((unsigned char)utf8[n] & 0xC0) == 0x80) n--;
    uint8_t *b = (uint8_t *)malloc(14 + n);
    b[0] = CTL_SET_CLIPBOARD;
    wr64(b + 1, 0);   // sequence 0: no acknowledgement wanted
    b[9] = paste ? 1 : 0;
    wr32(b + 10, (uint32_t)n);
    memcpy(b + 14, utf8, n);
    enqueue(m, b, 14 + n);
    free(b);
}

void mirror_request_clipboard(Mirror *m, int copyKey) {
    uint8_t b[2] = { CTL_GET_CLIPBOARD, (uint8_t)copyKey };
    enqueue(m, b, 2);
}

char *mirror_take_clipboard(Mirror *m) {
    plat_mutex_lock(m->mu);
    char *c = m->clip;
    m->clip = NULL;
    plat_mutex_unlock(m->mu);
    return c;
}

// ---------------------------------------------------------------------------
// Screenshots
// ---------------------------------------------------------------------------
struct MirrorShot {
    char       serial[128];
    char       path[PLAT_PATH_MAX];
    uint8_t   *frame;        // copy of the last mirrored picture (fallback), RGBA
    int        frameW, frameH;
    PlatMutex *mu;
    int        result;       // 0 working, 1 saved, -1 failed
    bool       fromStream;
    char       err[ADB_ERR_MAX];
};

static bool write_whole_file(const char *path, const void *data, size_t len, char *err, size_t errCap) {
    FILE *f = plat_fopen(path, "wb");
    if (!f) { snprintf(err, errCap, "could not create %s", path); return false; }
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    if (!ok) { snprintf(err, errCap, "could not write %s", path); remove(path); }
    return ok;
}

static void screenshot_thread(void *arg) {
    MirrorShot *s = (MirrorShot *)arg;
    char err[ADB_ERR_MAX] = "";
    bool ok = false, fromStream = false;
    // 1) the phone's own screenshot: full resolution and lossless, already a PNG
    PlatSocket sock = adb_open_service(s->serial, "exec:screencap -p", err, sizeof(err));
    if (sock != PLAT_INVALID_SOCKET) {
        plat_sock_set_timeout(sock, 15000);
        size_t len = 0, cap = 0;
        uint8_t *buf = NULL;
        for (;;) {
            if (len + 65536 > cap) {
                size_t nc = cap ? cap * 2 : (4u << 20);
                uint8_t *nb = (uint8_t *)realloc(buf, nc);
                if (!nb) break;
                buf = nb;
                cap = nc;
            }
            int n = plat_sock_recv_some(sock, buf + len, cap - len);
            if (n <= 0) break;
            len += (size_t)n;
        }
        plat_sock_close(sock);
        static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
        if (buf && len > 64 && !memcmp(buf, sig, 8)) ok = write_whole_file(s->path, buf, len, err, sizeof(err));
        else if (!err[0] || len) snprintf(err, sizeof(err), _("the phone did not return a screenshot"));
        free(buf);
    }
    // 2) fallback: the picture currently shown by the mirror
    if (!ok && s->frame) {
        size_t px = (size_t)s->frameW * (size_t)s->frameH;
        uint8_t *rgb = (uint8_t *)malloc(px * 3);
        if (rgb) {
            for (size_t i = 0; i < px; i++) memcpy(rgb + i * 3, s->frame + i * 4, 3);   // opaque: drop alpha
            Image im = { rgb, s->frameW, s->frameH, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8 };
            int size = 0;
            unsigned char *png = ExportImageToMemory(im, ".png", &size);
            if (png && size > 0) {
                char werr[ADB_ERR_MAX] = "";
                ok = write_whole_file(s->path, png, (size_t)size, werr, sizeof(werr));
                fromStream = ok;
                if (!ok) str_copy(err, sizeof(err), werr);
            }
            MemFree(png);
            free(rgb);
        }
    }
    free(s->frame);
    s->frame = NULL;
    plat_mutex_lock(s->mu);
    s->fromStream = fromStream;
    str_copy(s->err, sizeof(s->err), err[0] ? err : "unknown error");
    s->result = ok ? 1 : -1;
    plat_mutex_unlock(s->mu);
}

MirrorShot *mirror_screenshot_start(const char *serial, Mirror *m, const char *path) {
    MirrorShot *s = (MirrorShot *)calloc(1, sizeof(MirrorShot));
    if (!s) return NULL;
    str_copy(s->serial, sizeof(s->serial), serial);
    str_copy(s->path, sizeof(s->path), path);
    s->mu = plat_mutex_create();
    if (m) {
        plat_mutex_lock(m->frameMu);
        if (m->front && m->frontW > 0 && m->frontH > 0) {
            size_t n = (size_t)m->frontW * (size_t)m->frontH * 4;
            s->frame = (uint8_t *)malloc(n);
            if (s->frame) { memcpy(s->frame, m->front, n); s->frameW = m->frontW; s->frameH = m->frontH; }
        }
        plat_mutex_unlock(m->frameMu);
    }
    if (!s->mu || !plat_thread_start(screenshot_thread, s)) {
        if (s->mu) plat_mutex_destroy(s->mu);
        free(s->frame);
        free(s);
        return NULL;
    }
    return s;
}

int mirror_screenshot_poll(MirrorShot *s, char *err, size_t errCap, bool *fromStream) {
    if (!s) return -1;
    plat_mutex_lock(s->mu);
    int r = s->result;
    if (r != 0) {
        if (err && errCap) str_copy(err, errCap, s->err);
        if (fromStream) *fromStream = s->fromStream;
    }
    plat_mutex_unlock(s->mu);
    if (r != 0) {
        plat_mutex_destroy(s->mu);
        free(s);
    }
    return r;
}
