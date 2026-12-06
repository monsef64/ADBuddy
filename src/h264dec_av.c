// ADBuddy - H.264 decoder backed by FFmpeg's libavcodec, loaded at runtime.
//
// ADBuddy ships an H.264-only build of libavcodec (tools/build_h264_decoder.sh)
// as adbuddy-h264.dll / libadbuddy-h264.so next to the executable; on Linux an
// installed FFmpeg is used when that file is missing.
//
// Only a handful of functions are used, and only the leading members of
// AVPacket and AVFrame are accessed. Those have kept the same layout from
// FFmpeg 4.x (libavcodec 58) to 8.x (libavcodec 62), so no FFmpeg headers are
// needed and any installed version works.
#if !defined(_WIN32)
#define _GNU_SOURCE
#endif
#include "h264dec_impl.h"
#include "i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define BUNDLED_NAME "adbuddy-h264.dll"
#else
#include <dlfcn.h>
#include <unistd.h>
#define BUNDLED_NAME "libadbuddy-h264.so"
#endif

// Leading members only (see above). Never allocated by us.
typedef struct AvPacketHead {
    void    *buf;
    int64_t  pts, dts;
    uint8_t *data;
    int      size;
    int      stream_index;
    int      flags;
} AvPacketHead;

typedef struct AvFrameHead {
    uint8_t *data[8];
    int      linesize[8];
    uint8_t **extended_data;
    int      width, height;
    int      nb_samples;
    int      format;
} AvFrameHead;

enum { PIX_YUV420P = 0, PIX_YUVJ420P = 12, PIX_NV12 = 23 };
#define AV_PKT_FLAG_KEY 1
#define AV_LOG_QUIET (-8)

static struct {
    bool tried, ok;
    char why[600];
    char name[64];
    const char *decoder;   // "h264" or "libopenh264"
    void *(*find_decoder_by_name)(const char *);
    void *(*alloc_context3)(const void *);
    int   (*open2)(void *, const void *, void **);
    void  (*free_context)(void **);
    void *(*packet_alloc)(void);
    void  (*packet_free)(void **);
    void *(*frame_alloc)(void);
    void  (*frame_free)(void **);
    int   (*send_packet)(void *, const void *);
    int   (*receive_frame)(void *, void *);
    int   (*opt_set)(void *, const char *, const char *, int);
    void  (*log_set_level)(int);
    unsigned (*version)(void);
} A;

struct AvDec {
    void *ctx;
    AvPacketHead *pkt;
    AvFrameHead *frame;     // newest picture
    AvFrameHead *spare;     // receive target (receive_frame unrefs it first, even when it fails)
    bool warnedFormat;
};

const char *av_dec_backend(void) { return A.ok ? A.name : "none"; }

// --- library loading ---------------------------------------------------------
#if defined(_WIN32)
static void *lib_open(const char *path, char *err, size_t cap) {
    wchar_t w[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024)) { snprintf(err, cap, "bad path"); return NULL; }
    // a full path: also resolve the library's own dependencies from its folder
    HMODULE h = LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) snprintf(err, cap, "Windows error %lu", (unsigned long)GetLastError());
    return (void *)h;
}
static void *lib_sym(void *h, const char *name) { return (void *)GetProcAddress((HMODULE)h, name); }
static void  lib_close(void *h) { FreeLibrary((HMODULE)h); }
static bool  file_exists(const char *path) {
    wchar_t w[1024];
    return MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

static const char *exe_dir(void) {
    static char dir[1024];
    if (!dir[0]) {
        wchar_t w[1024];
        DWORD n = GetModuleFileNameW(NULL, w, 1024);
        if (n == 0 || n >= 1024) return "";
        while (n > 0 && w[n - 1] != L'\\' && w[n - 1] != L'/') n--;
        if (n > 0) n--;
        w[n] = 0;
        if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, dir, sizeof(dir), NULL, NULL)) dir[0] = 0;
    }
    return dir;
}
#define SEP "\\"
#else
static void *lib_open(const char *path, char *err, size_t cap) {
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) { const char *e = dlerror(); snprintf(err, cap, "%s", e ? e : path); }
    return h;
}
// dlsym on the libavcodec handle also searches its dependency libavutil
static void *lib_sym(void *h, const char *name) { return dlsym(h, name); }
static void  lib_close(void *h) { dlclose(h); }
static bool  file_exists(const char *path) { return access(path, R_OK) == 0; }

static const char *exe_dir(void) {
    static char dir[1024];
    if (!dir[0]) {
        ssize_t n = readlink("/proc/self/exe", dir, sizeof(dir) - 1);
        if (n <= 0) { dir[0] = 0; return ""; }
        dir[n] = 0;
        char *slash = strrchr(dir, '/');
        if (slash) *slash = 0;
    }
    return dir;
}
#define SEP "/"
#endif

// Binds the functions of an opened libavcodec; false (with a reason) if it is unusable.
static bool bind_lib(void *h, char *why, size_t cap) {
#define LOAD(field, sym) *(void **)(&A.field) = lib_sym(h, sym)
    LOAD(find_decoder_by_name, "avcodec_find_decoder_by_name");
    LOAD(alloc_context3, "avcodec_alloc_context3");
    LOAD(open2, "avcodec_open2");
    LOAD(free_context, "avcodec_free_context");
    LOAD(packet_alloc, "av_packet_alloc");
    LOAD(packet_free, "av_packet_free");
    LOAD(frame_alloc, "av_frame_alloc");
    LOAD(frame_free, "av_frame_free");
    LOAD(send_packet, "avcodec_send_packet");
    LOAD(receive_frame, "avcodec_receive_frame");
    LOAD(opt_set, "av_opt_set");
    LOAD(log_set_level, "av_log_set_level");
    LOAD(version, "avcodec_version");
#undef LOAD
    if (!A.find_decoder_by_name || !A.alloc_context3 || !A.open2 || !A.free_context || !A.packet_alloc || !A.packet_free ||
        !A.frame_alloc || !A.frame_free || !A.send_packet || !A.receive_frame) {
        snprintf(why, cap, "too old (FFmpeg 4 or newer is needed)");
        return false;
    }
    // FFmpeg's own decoder; Fedora's ffmpeg-free only has Cisco's OpenH264 wrapper
    static const char *const decoders[] = { "h264", "libopenh264", NULL };
    A.decoder = NULL;
    for (int i = 0; !A.decoder && decoders[i]; i++)
        if (A.find_decoder_by_name(decoders[i])) A.decoder = decoders[i];
    if (!A.decoder) { snprintf(why, cap, "it has no H.264 decoder"); return false; }
    return true;
}

static bool try_lib(const char *path, const char *label, bool bundled, char *why, size_t cap) {
    char err[300];
    void *h = lib_open(path, err, sizeof(err));
    if (!h) { snprintf(why, cap, "%s: %s", label, err); return false; }
    if (!bind_lib(h, err, sizeof(err))) {
        snprintf(why, cap, "%s: %s", label, err);
        lib_close(h);
        return false;
    }
    if (A.log_set_level) A.log_set_level(AV_LOG_QUIET);
    unsigned v = A.version ? A.version() : 0;
    snprintf(A.name, sizeof(A.name), "%s %u.%u%s%s", bundled ? "FFmpeg" : "libavcodec", v >> 16, (v >> 8) & 0xff,
             strcmp(A.decoder, "h264") ? " OpenH264" : "", bundled ? " (built in)" : "");
    A.ok = true;
    return true;
}

bool av_dec_available(char *why, size_t cap) {
    if (!A.tried) {
        A.tried = true;
        char path[1200], err[300] = "";
        const char *env = getenv("ADBUDDY_LIBAVCODEC");   // explicit library (tests, unusual installs)
        if (env && env[0]) {
            try_lib(env, "ADBUDDY_LIBAVCODEC", false, A.why, sizeof(A.why));
            goto done;
        }
        // the decoder shipped with ADBuddy: next to the executable, or ../lib/adbuddy (deb/rpm/AppImage)
        const char *dir = exe_dir();
        bool bundledFound = false;
        if (dir[0]) {
            const char *const rel[] = { "", SEP ".." SEP "lib" SEP "adbuddy", SEP "lib", NULL };
            for (int i = 0; rel[i] && !A.ok; i++) {
                snprintf(path, sizeof(path), "%s%s" SEP BUNDLED_NAME, dir, rel[i]);
                if (!file_exists(path)) continue;
                bundledFound = true;
                if (try_lib(path, BUNDLED_NAME, true, err, sizeof(err))) goto done;
            }
        }
#if !defined(_WIN32)
        {
            static const char *const names[] = { "libavcodec.so.62", "libavcodec.so.61", "libavcodec.so.60", "libavcodec.so.59",
                                                 "libavcodec.so.58", "libavcodec.so.63", "libavcodec.so", NULL };
            char sysErr[300] = "";
            bool sysFound = false;
            for (int i = 0; names[i]; i++) {
                char e[300];
                void *h = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
                if (!h) continue;
                dlclose(h);
                sysFound = true;
                if (try_lib(names[i], _("the installed libavcodec"), false, e, sizeof(e))) goto done;
                if (!sysErr[0]) snprintf(sysErr, sizeof(sysErr), "%s", e);
            }
            if (bundledFound && sysFound) snprintf(A.why, sizeof(A.why), "%s; %s", err, sysErr);
            else if (bundledFound) snprintf(A.why, sizeof(A.why), "%s", err);
            else if (sysFound) snprintf(A.why, sizeof(A.why), _("%s is missing; %s"), BUNDLED_NAME, sysErr);
            else snprintf(A.why, sizeof(A.why), _("%s is missing next to the program and FFmpeg's libavcodec is not installed"), BUNDLED_NAME);
        }
#else
        if (bundledFound) snprintf(A.why, sizeof(A.why), "%s", err);
        else snprintf(A.why, sizeof(A.why), _("%s is missing next to ADBuddy.exe"), BUNDLED_NAME);
#endif
    }
done:
    if (!A.ok && why && cap) snprintf(why, cap, "%s", A.why);
    return A.ok;
}

AvDec *av_dec_create(char *err, size_t errCap) {
    if (!av_dec_available(err, errCap)) return NULL;
    const void *codec = A.find_decoder_by_name(A.decoder);
    void *ctx = codec ? A.alloc_context3(codec) : NULL;
    if (!ctx) { snprintf(err, errCap, "could not create the H.264 decoder"); return NULL; }
    if (A.opt_set) {
        A.opt_set(ctx, "flags", "+low_delay", 0);   // output each picture as soon as it is decoded
        A.opt_set(ctx, "thread_type", "slice", 0);  // frame threading would add a frame of latency per thread
        A.opt_set(ctx, "threads", "0", 0);
    }
    if (A.open2(ctx, codec, NULL) < 0) {
        A.free_context(&ctx);
        snprintf(err, errCap, "could not open the H.264 decoder");
        return NULL;
    }
    AvDec *d = (AvDec *)calloc(1, sizeof(AvDec));
    d->ctx = ctx;
    d->pkt = (AvPacketHead *)A.packet_alloc();
    d->frame = (AvFrameHead *)A.frame_alloc();
    d->spare = (AvFrameHead *)A.frame_alloc();
    if (!d->pkt || !d->frame || !d->spare) { av_dec_destroy(d); snprintf(err, errCap, "out of memory"); return NULL; }
    return d;
}

int av_dec_decode(AvDec *d, const uint8_t *data, size_t len, int64_t pts, DecFrame *out) {
    // A non-refcounted packet: libavcodec copies the data it needs.
    d->pkt->data = (uint8_t *)data;
    d->pkt->size = (int)len;
    d->pkt->pts = d->pkt->dts = pts;
    int r = A.send_packet(d->ctx, d->pkt);
    d->pkt->data = NULL;
    d->pkt->size = 0;
    if (r < 0 && r != -11 /* AVERROR(EAGAIN) */) return -1;
    bool got = false;
    for (;;) {
        int rr = A.receive_frame(d->ctx, d->spare);
        if (rr < 0) break;
        AvFrameHead *t = d->frame; d->frame = d->spare; d->spare = t;   // keep the newest picture
        got = true;
    }
    if (!got) return 0;
    AvFrameHead *f = d->frame;
    if (f->format != PIX_YUV420P && f->format != PIX_YUVJ420P && f->format != PIX_NV12) {
        if (!d->warnedFormat) fprintf(stderr, "[mirror] unsupported decoder output format %d\n", f->format);
        d->warnedFormat = true;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->width = f->width;
    out->height = f->height;
    out->fmt = f->format == PIX_NV12 ? DEC_FMT_NV12 : DEC_FMT_I420;
    out->fullRange = f->format == PIX_YUVJ420P;
    for (int i = 0; i < 3; i++) { out->data[i] = f->data[i]; out->stride[i] = f->linesize[i]; }
    return 1;
}

void av_dec_destroy(AvDec *d) {
    if (!d) return;
    if (d->frame) { void *f = d->frame; A.frame_free(&f); }
    if (d->spare) { void *f = d->spare; A.frame_free(&f); }
    if (d->pkt) { void *p = d->pkt; A.packet_free(&p); }
    if (d->ctx) A.free_context(&d->ctx);
    free(d);
}
