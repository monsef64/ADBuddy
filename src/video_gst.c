// ADBuddy - video playback through GStreamer 1.x (Linux)
//
// libgstreamer / libgstapp / libgobject are loaded with dlopen at runtime, so the
// executable has no build- or link-time dependency on GStreamer. playbin does the
// demuxing, decoding (with whatever codec plugins the system has), audio output
// and A/V sync; video frames are converted to RGBA and handed to us by an appsink.
#if !defined(_WIN32)

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "video.h"
#include "util.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int gboolean;
typedef struct GError { uint32_t domain; int code; char *message; } GError;
typedef struct GstMapInfo {
    void          *memory;
    int            flags;
    unsigned char *data;
    size_t         size;
    size_t         maxsize;
    void          *user_data[4];
    void          *reserved[4];
} GstMapInfo;

enum { GST_STATE_NULL = 1, GST_STATE_READY = 2, GST_STATE_PAUSED = 3, GST_STATE_PLAYING = 4 };
enum { GST_STATE_CHANGE_FAILURE = 0 };
enum { GST_FORMAT_TIME = 3 };
enum { GST_SEEK_FLAG_FLUSH = 1, GST_SEEK_FLAG_ACCURATE = 2, GST_SEEK_FLAG_KEY_UNIT = 4 };
enum { GST_MESSAGE_EOS = 1, GST_MESSAGE_ERROR = 2 };
enum { GST_MAP_READ = 1 };

static struct {
    bool tried, ok;
    char why[256];
    gboolean (*init_check)(int *, char ***, GError **);
    void    *(*factory_make)(const char *, const char *);
    void    *(*parse_bin)(const char *, gboolean, GError **);
    void    *(*bin_get_by_name)(void *, const char *);
    int      (*set_state)(void *, int);
    int      (*get_state)(void *, int *, int *, uint64_t);
    gboolean (*query_position)(void *, int, int64_t *);
    gboolean (*query_duration)(void *, int, int64_t *);
    gboolean (*seek_simple)(void *, int, int, int64_t);
    void    *(*get_bus)(void *);
    void    *(*bus_pop_filtered)(void *, int);
    void     (*parse_error)(void *, GError **, char **);
    void     (*mini_object_unref)(void *);
    void     (*object_unref)(void *);
    char    *(*filename_to_uri)(const char *, GError **);
    void    *(*sample_get_caps)(void *);
    void    *(*sample_get_buffer)(void *);
    void    *(*caps_get_structure)(void *, unsigned);
    gboolean (*structure_get_int)(void *, const char *, int *);
    gboolean (*buffer_map)(void *, GstMapInfo *, int);
    void     (*buffer_unmap)(void *, GstMapInfo *);
    void    *(*try_pull_sample)(void *, uint64_t);
    void    *(*try_pull_preroll)(void *, uint64_t);
    void     (*object_set)(void *, const char *, ...);
    void     (*object_get)(void *, const char *, ...);
    void     (*g_free)(void *);
    void     (*error_free)(GError *);
} G;

static void *open_lib(const char *const *names) {
    for (int i = 0; names[i]; i++) {
        void *h = dlopen(names[i], RTLD_NOW | RTLD_GLOBAL);
        if (h) return h;
    }
    return NULL;
}

#define SYM(lib, field, name) do { *(void **)(&G.field) = dlsym(lib, name); if (!G.field) { missing = name; } } while (0)

static bool load_gst(void) {
    if (G.tried) return G.ok;
    G.tried = true;
    static const char *gstNames[] = { "libgstreamer-1.0.so.0", "libgstreamer-1.0.so", NULL };
    static const char *appNames[] = { "libgstapp-1.0.so.0", "libgstapp-1.0.so", NULL };
    static const char *gobjNames[] = { "libgobject-2.0.so.0", "libgobject-2.0.so", NULL };
    static const char *glibNames[] = { "libglib-2.0.so.0", "libglib-2.0.so", NULL };
    void *gst = open_lib(gstNames), *app = open_lib(appNames), *gobj = open_lib(gobjNames), *glib = open_lib(glibNames);
    if (!gst || !gobj || !glib) {
        snprintf(G.why, sizeof(G.why), "GStreamer 1.x is not installed (install the gstreamer1.0 / gst-plugins-good / gst-libav packages)");
        return false;
    }
    if (!app) {
        snprintf(G.why, sizeof(G.why), "GStreamer's base plugins library (libgstapp) is missing - install gst-plugins-base");
        return false;
    }
    const char *missing = NULL;
    SYM(gst, init_check, "gst_init_check");
    SYM(gst, factory_make, "gst_element_factory_make");
    SYM(gst, parse_bin, "gst_parse_bin_from_description");
    SYM(gst, bin_get_by_name, "gst_bin_get_by_name");
    SYM(gst, set_state, "gst_element_set_state");
    SYM(gst, get_state, "gst_element_get_state");
    SYM(gst, query_position, "gst_element_query_position");
    SYM(gst, query_duration, "gst_element_query_duration");
    SYM(gst, seek_simple, "gst_element_seek_simple");
    SYM(gst, get_bus, "gst_element_get_bus");
    SYM(gst, bus_pop_filtered, "gst_bus_pop_filtered");
    SYM(gst, parse_error, "gst_message_parse_error");
    SYM(gst, mini_object_unref, "gst_mini_object_unref");
    SYM(gst, object_unref, "gst_object_unref");
    SYM(gst, filename_to_uri, "gst_filename_to_uri");
    SYM(gst, sample_get_caps, "gst_sample_get_caps");
    SYM(gst, sample_get_buffer, "gst_sample_get_buffer");
    SYM(gst, caps_get_structure, "gst_caps_get_structure");
    SYM(gst, structure_get_int, "gst_structure_get_int");
    SYM(gst, buffer_map, "gst_buffer_map");
    SYM(gst, buffer_unmap, "gst_buffer_unmap");
    SYM(app, try_pull_sample, "gst_app_sink_try_pull_sample");
    SYM(app, try_pull_preroll, "gst_app_sink_try_pull_preroll");
    SYM(gobj, object_set, "g_object_set");
    SYM(gobj, object_get, "g_object_get");
    SYM(glib, g_free, "g_free");
    SYM(glib, error_free, "g_error_free");
    if (missing) {
        snprintf(G.why, sizeof(G.why), "GStreamer is too old (missing %s) - version 1.10 or newer is needed", missing);
        return false;
    }
    GError *err = NULL;
    if (!G.init_check(NULL, NULL, &err)) {
        snprintf(G.why, sizeof(G.why), "GStreamer failed to initialise: %s", err && err->message ? err->message : "unknown error");
        if (err) G.error_free(err);
        return false;
    }
    G.ok = true;
    return true;
}

const char *video_backend_name(void) { return "GStreamer"; }

bool video_backend_available(char *why, size_t cap) {
    bool ok = load_gst();
    if (!ok && why && cap) str_copy(why, cap, G.why);
    return ok;
}

// ---------------------------------------------------------------------------
struct Video {
    void          *pipe;      // playbin
    void          *sink;      // appsink (inside the video-sink bin)
    void          *bus;
    VideoState     state;
    bool           wantPlay;
    bool           gotFrame;
    bool           retried;   // already retried with a silent audio sink
    int            hasVideo;  // -1 unknown
    double         duration;
    double         lastPos;
    float          volume;
    bool           muted;
    unsigned char *frame;
    int            w, h;
    size_t         frameCap;
    char           err[512];
    char           uri[8192];
};

static const char *kSinkDesc =
    "videoconvert ! videoscale ! video/x-raw,format=RGBA,pixel-aspect-ratio=1/1 ! "
    "appsink name=adbuddysink max-buffers=2 drop=true sync=true";

static bool take_sample(Video *v, void *sample) {
    bool ok = false;
    void *caps = G.sample_get_caps(sample);
    void *buf = G.sample_get_buffer(sample);
    int w = 0, h = 0;
    if (caps && buf) {
        void *st = G.caps_get_structure(caps, 0);
        if (st && G.structure_get_int(st, "width", &w) && G.structure_get_int(st, "height", &h) && w > 0 && h > 0) {
            GstMapInfo mi;
            memset(&mi, 0, sizeof(mi));
            if (G.buffer_map(buf, &mi, GST_MAP_READ)) {
                size_t stride = ((size_t)w * 4 + 3) & ~(size_t)3;
                size_t need = (size_t)w * (size_t)h * 4;
                if (mi.size >= stride * (size_t)h) {
                    if (need > v->frameCap) {
                        unsigned char *nf = (unsigned char *)realloc(v->frame, need);
                        if (nf) { v->frame = nf; v->frameCap = need; }
                    }
                    if (need <= v->frameCap) {
                        for (int y = 0; y < h; y++) memcpy(v->frame + (size_t)y * (size_t)w * 4, mi.data + (size_t)y * stride, (size_t)w * 4);
                        v->w = w;
                        v->h = h;
                        ok = true;
                    }
                }
                G.buffer_unmap(buf, &mi);
            }
        }
    }
    G.mini_object_unref(sample);
    return ok;
}

static void destroy_pipeline(Video *v) {
    if (v->pipe) G.set_state(v->pipe, GST_STATE_NULL);
    if (v->sink) G.object_unref(v->sink);
    if (v->bus) G.object_unref(v->bus);
    if (v->pipe) G.object_unref(v->pipe);
    v->pipe = v->sink = v->bus = NULL;
}

static bool build_pipeline(Video *v, const char *uri, bool silentAudio) {
    v->pipe = G.factory_make("playbin", NULL);
    if (!v->pipe) {
        snprintf(v->err, sizeof(v->err), "GStreamer's playbin element is missing - install gst-plugins-base");
        return false;
    }
    GError *gerr = NULL;
    void *bin = G.parse_bin(kSinkDesc, 1, &gerr);
    if (!bin) {
        snprintf(v->err, sizeof(v->err), "GStreamer video conversion is unavailable: %s", gerr && gerr->message ? gerr->message : "missing plugins");
        if (gerr) G.error_free(gerr);
        return false;
    }
    v->sink = G.bin_get_by_name(bin, "adbuddysink");
    G.object_set(v->pipe, "uri", uri, "video-sink", bin, (char *)NULL);
    if (silentAudio) {
        void *fake = G.factory_make("fakesink", NULL);
        if (fake) {
            G.object_set(fake, "sync", (gboolean)1, (char *)NULL);
            G.object_set(v->pipe, "audio-sink", fake, (char *)NULL);
        }
    }
    G.object_set(v->pipe, "volume", (double)v->volume, "mute", (gboolean)(v->muted ? 1 : 0), (char *)NULL);
    v->bus = G.get_bus(v->pipe);
    return v->sink && v->bus;
}

Video *video_open(const char *path, bool autoplay, char *err, size_t errCap) {
    if (!load_gst()) { if (err) str_copy(err, errCap, G.why); return NULL; }
    Video *v = (Video *)calloc(1, sizeof(Video));
    if (!v) return NULL;
    v->hasVideo = -1;
    v->volume = 1.0f;
    v->wantPlay = autoplay;
    v->state = VIDEO_LOADING;
    GError *gerr = NULL;
    char *uri = G.filename_to_uri(path, &gerr);
    if (!uri) {
        if (err) snprintf(err, errCap, "Invalid file path");
        if (gerr) G.error_free(gerr);
        free(v);
        return NULL;
    }
    str_copy(v->uri, sizeof(v->uri), uri);
    G.g_free(uri);
    if (!build_pipeline(v, v->uri, false) || G.set_state(v->pipe, autoplay ? GST_STATE_PLAYING : GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
        // try again without real audio output (no sound server / device)
        destroy_pipeline(v);
        v->retried = true;
        if (!build_pipeline(v, v->uri, true) || G.set_state(v->pipe, autoplay ? GST_STATE_PLAYING : GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
            if (err) str_copy(err, errCap, v->err[0] ? v->err : "GStreamer could not play this file");
            destroy_pipeline(v);
            free(v);
            return NULL;
        }
    }
    return v;
}

void video_close(Video *v) {
    if (!v) return;
    destroy_pipeline(v);
    free(v->frame);
    free(v);
}

static void handle_bus(Video *v) {
    void *msg;
    while ((msg = G.bus_pop_filtered(v->bus, GST_MESSAGE_ERROR)) != NULL) {
        GError *e = NULL;
        char *dbg = NULL;
        G.parse_error(msg, &e, &dbg);
        char text[400];
        snprintf(text, sizeof(text), "%s", e && e->message ? e->message : "playback error");
        if (e) G.error_free(e);
        if (dbg) G.g_free(dbg);
        G.mini_object_unref(msg);
        if (!v->gotFrame && !v->retried) {
            // Usually the audio sink (no sound device): retry with a silent sink.
            v->retried = true;
            destroy_pipeline(v);
            if (build_pipeline(v, v->uri, true) && G.set_state(v->pipe, v->wantPlay ? GST_STATE_PLAYING : GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE) return;
        }
        snprintf(v->err, sizeof(v->err), "%s", text);
        if (strstr(text, "plug-in") || strstr(text, "plugin") || strstr(text, "decoder"))
            snprintf(v->err + strlen(v->err), sizeof(v->err) - strlen(v->err), " - install gst-plugins-good and gst-libav for more formats");
        v->state = VIDEO_ERROR;
        if (v->pipe) G.set_state(v->pipe, GST_STATE_NULL);
        return;
    }
    while ((msg = G.bus_pop_filtered(v->bus, GST_MESSAGE_EOS)) != NULL) {
        G.mini_object_unref(msg);
        v->state = VIDEO_ENDED;
        v->wantPlay = false;
        G.set_state(v->pipe, GST_STATE_PAUSED);
    }
}

bool video_update(Video *v, const unsigned char **rgba, int *width, int *height) {
    if (!v || v->state == VIDEO_ERROR || !v->pipe) return false;
    handle_bus(v);
    if (v->state == VIDEO_ERROR || !v->pipe) return false;
    bool fresh = false;
    void *s;
    if ((s = G.try_pull_preroll(v->sink, 0)) != NULL) fresh |= take_sample(v, s);
    while ((s = G.try_pull_sample(v->sink, 0)) != NULL) fresh |= take_sample(v, s);
    if (fresh) v->gotFrame = true;

    int cur = 0, pending = 0;
    G.get_state(v->pipe, &cur, &pending, 0);
    if (cur >= GST_STATE_PAUSED) {
        if (v->hasVideo < 0) {
            int n = 0;
            G.object_get(v->pipe, "n-video", &n, (char *)NULL);
            v->hasVideo = n > 0 ? 1 : 0;
        }
        if (v->duration <= 0) {
            int64_t d = 0;
            if (G.query_duration(v->pipe, GST_FORMAT_TIME, &d) && d > 0) v->duration = (double)d / 1e9;
        }
        int64_t p = 0;
        if (G.query_position(v->pipe, GST_FORMAT_TIME, &p) && p >= 0) v->lastPos = (double)p / 1e9;
        if (v->state != VIDEO_ENDED && (v->gotFrame || v->hasVideo == 0)) v->state = v->wantPlay ? VIDEO_PLAYING : VIDEO_PAUSED;
    }
    if (fresh && rgba) { *rgba = v->frame; *width = v->w; *height = v->h; }
    return fresh;
}

VideoState  video_state(Video *v) { return v ? v->state : VIDEO_ERROR; }
const char *video_error(Video *v) { return v ? v->err : ""; }
bool        video_has_video(Video *v) { return v && v->hasVideo != 0; }

void video_play(Video *v) {
    if (!v || !v->pipe || v->state == VIDEO_ERROR) return;
    if (v->state == VIDEO_ENDED) {
        G.seek_simple(v->pipe, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT, 0);
        v->lastPos = 0;
    }
    v->wantPlay = true;
    G.set_state(v->pipe, GST_STATE_PLAYING);
    if (v->state != VIDEO_LOADING) v->state = VIDEO_PLAYING;
}

void video_pause(Video *v) {
    if (!v || !v->pipe || v->state == VIDEO_ERROR) return;
    v->wantPlay = false;
    G.set_state(v->pipe, GST_STATE_PAUSED);
    if (v->state == VIDEO_PLAYING) v->state = VIDEO_PAUSED;
}

double video_position(Video *v) { return v ? v->lastPos : 0; }
double video_duration(Video *v) { return v ? v->duration : 0; }

void video_seek(Video *v, double seconds, bool accurate) {
    if (!v || !v->pipe || v->state == VIDEO_ERROR) return;
    if (seconds < 0) seconds = 0;
    if (v->duration > 0 && seconds > v->duration) seconds = v->duration;
    if (v->state == VIDEO_ENDED) {
        v->state = VIDEO_PAUSED;
        G.set_state(v->pipe, GST_STATE_PAUSED);
    }
    G.seek_simple(v->pipe, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | (accurate ? GST_SEEK_FLAG_ACCURATE : GST_SEEK_FLAG_KEY_UNIT),
                  (int64_t)(seconds * 1e9));
    v->lastPos = seconds;
}

void video_set_volume(Video *v, float volume, bool muted) {
    if (!v) return;
    v->volume = volume;
    v->muted = muted;
    if (v->pipe) G.object_set(v->pipe, "volume", (double)volume, "mute", (gboolean)(muted ? 1 : 0), (char *)NULL);
}

#endif
