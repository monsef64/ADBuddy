// ADBuddy - media helpers for the built-in viewer: file classification and
// asynchronous image decoding (stb_image via raylib, EXIF orientation, GIF frames).
#ifndef ADBUDDY_MEDIA_H
#define ADBUDDY_MEDIA_H

#include <stdbool.h>
#include <stddef.h>

typedef enum MediaKind { MEDIA_NONE = 0, MEDIA_IMAGE, MEDIA_VIDEO, MEDIA_AUDIO } MediaKind;

// Classifies a file name by extension. Images are only reported for formats the
// built-in decoder handles (png, jpg, bmp, gif, qoi, tga, psd, pic, ppm/pgm, hdr).
MediaKind media_kind_for(const char *name);

typedef struct DecodedImage {
    unsigned char *rgba;     // width * height * 4 bytes per frame, frames stacked
    int   width, height;     // after EXIF rotation / downscaling
    int   srcWidth, srcHeight;
    int   frames;            // > 1 for animated GIFs
    int  *delaysMs;          // per frame (NULL for stills)
} DecodedImage;

typedef struct ImageJob ImageJob;

// Starts decoding `path` on a background thread.
ImageJob *image_job_start(const char *path, int maxDim);
// 0 = still running, 1 = finished (call image_job_take), -1 = failed.
int       image_job_poll(ImageJob *job, char *err, size_t errCap);
// Moves the decoded image out of a finished job.
bool      image_job_take(ImageJob *job, DecodedImage *out);
// Releases the job (safe while the thread is still running).
void      image_job_release(ImageJob *job);
void      decoded_image_free(DecodedImage *img);

// Exposed for tests: EXIF orientation (1..8) of a JPEG buffer, 1 if absent.
int       media_jpeg_orientation(const unsigned char *data, size_t size);
// Per-frame delays (ms) of a GIF buffer; returns the number of frames found.
int       media_gif_delays(const unsigned char *data, size_t size, int *delaysMs, int maxFrames);

#endif
