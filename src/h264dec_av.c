// ADBuddy - H.264 decoder backed by FFmpeg's libavcodec, loaded at runtime.
//
// Only a handful of functions are used, and only the leading members of
// AVPacket and AVFrame are accessed. Those have kept the same layout from
// FFmpeg 4.x (libavcodec 58) to 8.x (libavcodec 62), so no FFmpeg headers are
// needed and any installed version works.
#if !defined(_WIN32)

#define _GNU_SOURCE
#include "h264dec.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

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
    char why[256];
    char name[64];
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

struct H264Dec {
    void *ctx;
    AvPacketHead *pkt;
    AvFrameHead *frame;     // newest picture
    AvFrameHead *spare;     // receive target (receive_frame unrefs it first, even when it fails)
    bool warnedFormat;
};

const char *h264dec_backend(void) { return A.ok ? A.name : "none"; }

static void *try_open(const char *name) {
    void *h = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    return h;
}

bool h264dec_available(char *why, size_t cap) {
    if (!A.tried) {
        A.tried = true;
        const char *force = getenv("ADBUDDY_MIRROR_DECODER");
        void *h = NULL;
        if (force && !strcmp(force, "none")) {
            snprintf(A.why, sizeof(A.why), "the video decoder is disabled (ADBUDDY_MIRROR_DECODER=none)");
        } else {
            const char *path = getenv("ADBUDDY_LIBAVCODEC");   // explicit library (tests, unusual installs)
            char pathErr[200] = "";
            if (path && path[0]) {
                h = try_open(path);
                if (!h) { const char *e = dlerror(); snprintf(pathErr, sizeof(pathErr), "%s", e ? e : path); }
            }
            static const char *const names[] = { "libavcodec.so.62", "libavcodec.so.61", "libavcodec.so.60", "libavcodec.so.59",
                                                 "libavcodec.so.58", "libavcodec.so", NULL };
            for (int i = 0; !h && names[i]; i++) h = try_open(names[i]);
            if (!h && pathErr[0]) snprintf(A.why, sizeof(A.why), "cannot load ADBUDDY_LIBAVCODEC: %s", pathErr);
            else if (!h) snprintf(A.why, sizeof(A.why), "FFmpeg's libavcodec is not installed (package ffmpeg, libavcodec or ffmpeg-libs)");
        }
        if (h) {
            // dlsym on the libavcodec handle also searches its dependency libavutil
#define LOAD(field, sym) *(void **)(&A.field) = dlsym(h, sym)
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
                snprintf(A.why, sizeof(A.why), "the installed libavcodec is too old (FFmpeg 4 or newer is needed)");
            } else if (!A.find_decoder_by_name("h264")) {
                snprintf(A.why, sizeof(A.why), "the installed libavcodec has no H.264 decoder");
            } else {
                if (A.log_set_level) A.log_set_level(AV_LOG_QUIET);
                unsigned v = A.version ? A.version() : 0;
                snprintf(A.name, sizeof(A.name), "libavcodec %u.%u", v >> 16, (v >> 8) & 0xff);
                A.ok = true;
            }
        }
    }
    if (!A.ok && why && cap) snprintf(why, cap, "%s", A.why);
    return A.ok;
}

H264Dec *h264dec_create(char *err, size_t errCap) {
    if (!h264dec_available(err, errCap)) return NULL;
    const void *codec = A.find_decoder_by_name("h264");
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
    H264Dec *d = (H264Dec *)calloc(1, sizeof(H264Dec));
    d->ctx = ctx;
    d->pkt = (AvPacketHead *)A.packet_alloc();
    d->frame = (AvFrameHead *)A.frame_alloc();
    d->spare = (AvFrameHead *)A.frame_alloc();
    if (!d->pkt || !d->frame || !d->spare) { h264dec_destroy(d); snprintf(err, errCap, "out of memory"); return NULL; }
    return d;
}

int h264dec_decode(H264Dec *d, const uint8_t *data, size_t len, int64_t pts, DecFrame *out) {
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

void h264dec_destroy(H264Dec *d) {
    if (!d) return;
    if (d->frame) { void *f = d->frame; A.frame_free(&f); }
    if (d->spare) { void *f = d->spare; A.frame_free(&f); }
    if (d->pkt) { void *p = d->pkt; A.packet_free(&p); }
    if (d->ctx) A.free_context(&d->ctx);
    free(d);
}

#endif
