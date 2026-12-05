// ADBuddy - minimal video/audio playback using the operating system's codecs
//
//   Windows: Media Foundation (mfplat/mfreadwrite, loaded at runtime) + waveOut
//   Linux:   GStreamer 1.x (libgstreamer/libgstapp, loaded at runtime with dlopen)
//
// Nothing is linked at build time, so ADBuddy still starts when the codecs are
// missing; video_open() then fails with an explanatory message.
// All functions must be called from the UI thread.
#ifndef ADBUDDY_VIDEO_H
#define ADBUDDY_VIDEO_H

#include <stdbool.h>
#include <stddef.h>

typedef struct Video Video;

typedef enum VideoState { VIDEO_LOADING, VIDEO_PLAYING, VIDEO_PAUSED, VIDEO_ENDED, VIDEO_ERROR } VideoState;

// Name of the playback backend and whether it can be used on this system.
const char *video_backend_name(void);
bool        video_backend_available(char *why, size_t cap);

Video      *video_open(const char *path, bool autoplay, char *err, size_t errCap);
void        video_close(Video *v);

// Polls the decoder. Returns true when a new frame is available; *rgba then
// points to width*height*4 bytes valid until the next call.
bool        video_update(Video *v, const unsigned char **rgba, int *width, int *height);
VideoState  video_state(Video *v);
const char *video_error(Video *v);
bool        video_has_video(Video *v);     // false for audio-only files (once known)

void        video_play(Video *v);           // also restarts after the end
void        video_pause(Video *v);
double      video_position(Video *v);       // seconds
double      video_duration(Video *v);       // seconds, 0 if unknown
void        video_seek(Video *v, double seconds, bool accurate);
void        video_set_volume(Video *v, float volume, bool muted);

#endif
