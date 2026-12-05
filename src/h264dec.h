// ADBuddy - H.264 decoding for screen mirroring, using the operating system's codecs
//
//   Windows: the Media Foundation H.264 decoder MFT (mfplat.dll, loaded at runtime)
//   Linux:   FFmpeg's libavcodec (libavcodec.so.58 ... .62, loaded with dlopen)
//
// Nothing is linked at build time. When no decoder can be loaded, mirroring
// falls back to periodic screenshots (see mirror.c).
#ifndef ADBUDDY_H264DEC_H
#define ADBUDDY_H264DEC_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct H264Dec H264Dec;

typedef enum DecFmt { DEC_FMT_I420, DEC_FMT_NV12 } DecFmt;

typedef struct DecFrame {
    int            width, height;
    DecFmt         fmt;
    bool           fullRange;
    const uint8_t *data[3];     // I420: Y, U, V   NV12: Y, UV
    int            stride[3];
} DecFrame;

// Name of the decoder backend ("libavcodec 61", "Media Foundation") once loaded.
const char *h264dec_backend(void);
// Loads the decoder library; false (with a reason) if it is not available.
// $ADBUDDY_MIRROR_DECODER=none forces the screenshot fallback (tests).
bool        h264dec_available(char *why, size_t cap);

H264Dec    *h264dec_create(char *err, size_t errCap);
// Decodes one Annex-B access unit (SPS/PPS may be prepended). Returns 1 when a
// picture was produced (*frame valid until the next call), 0 when the decoder
// needs more data, -1 on a decoding error.
int         h264dec_decode(H264Dec *d, const uint8_t *data, size_t len, int64_t pts, DecFrame *frame);
void        h264dec_destroy(H264Dec *d);

#endif
