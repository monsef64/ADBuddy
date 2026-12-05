// ADBuddy - media helpers for the built-in viewer
#include "raylib.h"
#include "media.h"
#include "platform.h"
#include "util.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


// ---------------------------------------------------------------------------
// Asynchronous decoding
// ---------------------------------------------------------------------------
struct ImageJob {
    PlatMutex   *mu;
    int          refs;
    int          state;     // 0 running, 1 done, -1 failed
    char         path[PLAT_PATH_MAX];
    int          maxDim;
    DecodedImage img;
    char         err[256];
};

static void job_unref(ImageJob *j) {
    plat_mutex_lock(j->mu);
    int left = --j->refs;
    plat_mutex_unlock(j->mu);
    if (left > 0) return;
    decoded_image_free(&j->img);
    plat_mutex_destroy(j->mu);
    free(j);
}

static unsigned char *read_file(const char *path, size_t *size) {
    FILE *f = plat_fopen(path, "rb");
    if (!f) return NULL;
    plat_fseek64(f, 0, SEEK_END);
    int64_t n = plat_ftell64(f);
    plat_fseek64(f, 0, SEEK_SET);
    if (n <= 0 || n > (int64_t)1 << 30) { fclose(f); return NULL; }
    unsigned char *buf = (unsigned char *)malloc((size_t)n);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    *size = (size_t)n;
    return buf;
}

static void apply_orientation(Image *im, int o) {
    switch (o) {
    case 2: ImageFlipHorizontal(im); break;
    case 3: ImageRotateCW(im); ImageRotateCW(im); break;
    case 4: ImageFlipVertical(im); break;
    case 5: ImageRotateCW(im); ImageFlipHorizontal(im); break;
    case 6: ImageRotateCW(im); break;
    case 7: ImageRotateCCW(im); ImageFlipHorizontal(im); break;
    case 8: ImageRotateCCW(im); break;
    default: break;
    }
}

static int decode(ImageJob *j) {
    size_t size = 0;
    unsigned char *data = read_file(j->path, &size);
    if (!data) { snprintf(j->err, sizeof(j->err), "Could not read the file"); return -1; }
    char ext[16];
    path_ext_lower(j->path, ext, sizeof(ext));
    if (!strcmp(ext, ".jpe") || !strcmp(ext, ".jfif")) strcpy(ext, ".jpg");

    DecodedImage *out = &j->img;
    Image im = { 0 };
    int frames = 1;
    if (!strcmp(ext, ".gif")) {
        im = LoadImageAnimFromMemory(".gif", data, (int)size, &frames);
        if (frames > 1) {
            out->delaysMs = (int *)calloc((size_t)frames, sizeof(int));
            int found = media_gif_delays(data, size, out->delaysMs, frames);
            for (int i = found; i < frames; i++) out->delaysMs[i] = 100;
        }
    } else {
        im = LoadImageFromMemory(ext, data, (int)size);
    }
    if (!IsImageValid(im)) {
        free(data);
        free(out->delaysMs);
        out->delaysMs = NULL;
        snprintf(j->err, sizeof(j->err), "This image could not be decoded (unsupported or damaged file)");
        return -1;
    }
    if (frames <= 1) {
        frames = 1;
        ImageFormat(&im, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        out->srcWidth = im.width;
        out->srcHeight = im.height;
        if (!strcmp(ext, ".jpg") || !strcmp(ext, ".jpeg")) apply_orientation(&im, media_jpeg_orientation(data, size));
        // keep the texture within GPU limits (and memory sane for 100+ MP panoramas)
        if (j->maxDim > 0 && (im.width > j->maxDim || im.height > j->maxDim)) {
            float k = (float)j->maxDim / (float)(im.width > im.height ? im.width : im.height);
            int w = (int)(im.width * k), h = (int)(im.height * k);
            ImageResize(&im, w < 1 ? 1 : w, h < 1 ? 1 : h);
        }
    } else {
        // frames come back appended as RGBA, height is per frame
        out->srcWidth = im.width;
        out->srcHeight = im.height;
    }
    free(data);
    out->width = im.width;
    out->height = im.height;
    out->frames = frames;
    size_t bytes = (size_t)im.width * (size_t)im.height * 4 * (size_t)frames;
    out->rgba = (unsigned char *)malloc(bytes);
    if (!out->rgba) {
        UnloadImage(im);
        snprintf(j->err, sizeof(j->err), "Not enough memory to open this image");
        return -1;
    }
    memcpy(out->rgba, im.data, bytes);
    UnloadImage(im);
    return 1;
}

static void job_thread(void *arg) {
    ImageJob *j = (ImageJob *)arg;
    bool cancelled;
    plat_mutex_lock(j->mu);
    cancelled = j->refs < 2;
    plat_mutex_unlock(j->mu);
    if (!cancelled) {
        int state = decode(j);   // fills j->img / j->err; published under the lock
        plat_mutex_lock(j->mu);
        j->state = state;
        plat_mutex_unlock(j->mu);
    }
    job_unref(j);
}

ImageJob *image_job_start(const char *path, int maxDim) {
    ImageJob *j = (ImageJob *)calloc(1, sizeof(ImageJob));
    if (!j) return NULL;
    j->mu = plat_mutex_create();
    j->refs = 2;
    j->maxDim = maxDim;
    str_copy(j->path, sizeof(j->path), path);
    if (!plat_thread_start(job_thread, j)) {
        j->state = decode(j);   // no threads? decode synchronously
        j->refs = 1;
    }
    return j;
}

int image_job_poll(ImageJob *j, char *err, size_t errCap) {
    if (!j) return -1;
    plat_mutex_lock(j->mu);
    int s = j->state;
    if (s < 0 && err && errCap) str_copy(err, errCap, j->err);
    plat_mutex_unlock(j->mu);
    return s;
}

bool image_job_take(ImageJob *j, DecodedImage *out) {
    if (!j) return false;
    plat_mutex_lock(j->mu);
    bool ok = j->state == 1 && j->img.rgba;
    if (ok) { *out = j->img; memset(&j->img, 0, sizeof(j->img)); }
    plat_mutex_unlock(j->mu);
    return ok;
}

void image_job_release(ImageJob *j) {
    if (j) job_unref(j);
}

void decoded_image_free(DecodedImage *img) {
    free(img->rgba);
    free(img->delaysMs);
    memset(img, 0, sizeof(*img));
}
