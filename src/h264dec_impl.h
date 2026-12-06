// ADBuddy - H.264 decoder backends behind h264dec.h (internal; see h264dec.c)
#ifndef ADBUDDY_H264DEC_IMPL_H
#define ADBUDDY_H264DEC_IMPL_H

#include "h264dec.h"

// FFmpeg's libavcodec, loaded at runtime: the decoder bundled with ADBuddy
// (adbuddy-h264.dll / libadbuddy-h264.so next to the executable), or on Linux
// the system's libavcodec. All platforms.
typedef struct AvDec AvDec;
bool        av_dec_available(char *why, size_t cap);
const char *av_dec_backend(void);
AvDec      *av_dec_create(char *err, size_t errCap);
int         av_dec_decode(AvDec *d, const uint8_t *data, size_t len, int64_t pts, DecFrame *frame);
void        av_dec_destroy(AvDec *d);

#if defined(_WIN32)
// Windows Media Foundation H.264 decoder MFT (mfplat.dll).
typedef struct MfDec MfDec;
bool        mf_dec_available(char *why, size_t cap);
const char *mf_dec_backend(void);
MfDec      *mf_dec_create(char *err, size_t errCap);
int         mf_dec_decode(MfDec *d, const uint8_t *data, size_t len, int64_t pts, DecFrame *frame);
void        mf_dec_destroy(MfDec *d);
#endif

#endif
