// ADBuddy - picks the H.264 decoder backend for screen mirroring.
//
// Order: FFmpeg's libavcodec (the copy bundled with ADBuddy first, then on
// Linux the system's), then on Windows the Media Foundation decoder. The
// choice is made once; $ADBUDDY_MIRROR_DECODER = none | ffmpeg | mf forces it.
#include "h264dec_impl.h"
#include "i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { KIND_UNKNOWN, KIND_NONE, KIND_AV, KIND_MF };

static int  g_kind = KIND_UNKNOWN;
static char g_why[600];

struct H264Dec {
    int   kind;
    void *impl;
};

static void choose(void) {
    const char *force = getenv("ADBUDDY_MIRROR_DECODER");
    if (force && !force[0]) force = NULL;
    if (force && !strcmp(force, "none")) {
        g_kind = KIND_NONE;
        snprintf(g_why, sizeof(g_why), _("the video decoder is disabled (ADBUDDY_MIRROR_DECODER=none)"));
        return;
    }
    char avWhy[300] = "", mfWhy[300] = "";
    (void)mfWhy;
    if (!force || !strcmp(force, "ffmpeg")) {
        if (av_dec_available(avWhy, sizeof(avWhy))) { g_kind = KIND_AV; return; }
    }
#if defined(_WIN32)
    if (!force || !strcmp(force, "mf")) {
        if (mf_dec_available(mfWhy, sizeof(mfWhy))) { g_kind = KIND_MF; return; }
    }
    g_kind = KIND_NONE;
    if (avWhy[0] && mfWhy[0]) snprintf(g_why, sizeof(g_why), "%s; %s", avWhy, mfWhy);
    else snprintf(g_why, sizeof(g_why), "%s", avWhy[0] ? avWhy : mfWhy[0] ? mfWhy : "unknown decoder");
#else
    g_kind = KIND_NONE;
    snprintf(g_why, sizeof(g_why), "%s", avWhy[0] ? avWhy : "unknown decoder");
#endif
}

bool h264dec_available(char *why, size_t cap) {
    if (g_kind == KIND_UNKNOWN) choose();
    if (g_kind == KIND_NONE && why && cap) snprintf(why, cap, "%s", g_why);
    return g_kind == KIND_AV || g_kind == KIND_MF;
}

const char *h264dec_backend(void) {
    if (g_kind == KIND_AV) return av_dec_backend();
#if defined(_WIN32)
    if (g_kind == KIND_MF) return mf_dec_backend();
#endif
    return "none";
}

H264Dec *h264dec_create(char *err, size_t errCap) {
    if (!h264dec_available(err, errCap)) return NULL;
    void *impl = NULL;
    if (g_kind == KIND_AV) impl = av_dec_create(err, errCap);
#if defined(_WIN32)
    else if (g_kind == KIND_MF) impl = mf_dec_create(err, errCap);
#endif
    if (!impl) return NULL;
    H264Dec *d = (H264Dec *)calloc(1, sizeof(H264Dec));
    if (!d) {
        if (g_kind == KIND_AV) av_dec_destroy((AvDec *)impl);
#if defined(_WIN32)
        else mf_dec_destroy((MfDec *)impl);
#endif
        snprintf(err, errCap, "out of memory");
        return NULL;
    }
    d->kind = g_kind;
    d->impl = impl;
    return d;
}

int h264dec_decode(H264Dec *d, const uint8_t *data, size_t len, int64_t pts, DecFrame *frame) {
    if (d->kind == KIND_AV) return av_dec_decode((AvDec *)d->impl, data, len, pts, frame);
#if defined(_WIN32)
    if (d->kind == KIND_MF) return mf_dec_decode((MfDec *)d->impl, data, len, pts, frame);
#endif
    return -1;
}

void h264dec_destroy(H264Dec *d) {
    if (!d) return;
    if (d->kind == KIND_AV) av_dec_destroy((AvDec *)d->impl);
#if defined(_WIN32)
    else if (d->kind == KIND_MF) mf_dec_destroy((MfDec *)d->impl);
#endif
    free(d);
}
