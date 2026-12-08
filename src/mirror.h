// ADBuddy - phone screen mirroring and remote control
//
// Uses scrcpy's device-side server (scrcpy-server, Apache-2.0, embedded in the
// executable): it is pushed to /data/local/tmp, started with app_process, and
// streams the screen as H.264 over a "localabstract:" socket while accepting
// touch / key / text events on a second one. Both are opened through the adb
// server protocol, so no port forwarding is involved.
//
// Video is decoded with the OS codecs (h264dec.h). Without a decoder the screen
// is shown from periodic screenshots instead, and control still works.
//
// All functions are called from the UI thread; the work happens on background
// threads owned by the session.
#ifndef ADBUDDY_MIRROR_H
#define ADBUDDY_MIRROR_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct Mirror Mirror;

typedef struct MirrorOptions {
    int  maxSize;      // longest side of the video in pixels, 0 = device resolution
    int  bitRate;      // bits per second
    int  maxFps;
    bool screenOff;    // turn the phone's display off while mirroring (it keeps running)
    bool stayAwake;    // keep the phone awake while plugged in
} MirrorOptions;

typedef enum MirrorState {
    MIRROR_CONNECTING,   // pushing / starting the server, waiting for the first picture
    MIRROR_RUNNING,
    MIRROR_FAILED,       // could not start or broke; see message
    MIRROR_ENDED,        // the phone disconnected or the server exited
} MirrorState;

// Android key codes / meta states used by the UI
enum {
    AKEYCODE_HOME = 3, AKEYCODE_BACK = 4, AKEYCODE_DPAD_UP = 19, AKEYCODE_DPAD_DOWN = 20, AKEYCODE_DPAD_LEFT = 21,
    AKEYCODE_DPAD_RIGHT = 22, AKEYCODE_VOLUME_UP = 24, AKEYCODE_VOLUME_DOWN = 25, AKEYCODE_POWER = 26,
    AKEYCODE_A = 29, AKEYCODE_C = 31, AKEYCODE_V = 50, AKEYCODE_X = 52, AKEYCODE_TAB = 61, AKEYCODE_SPACE = 62,
    AKEYCODE_ENTER = 66, AKEYCODE_DEL = 67, AKEYCODE_MENU = 82, AKEYCODE_PAGE_UP = 92, AKEYCODE_PAGE_DOWN = 93,
    AKEYCODE_ESCAPE = 111, AKEYCODE_FORWARD_DEL = 112, AKEYCODE_MOVE_HOME = 122, AKEYCODE_MOVE_END = 123,
    AKEYCODE_APP_SWITCH = 187,
};
enum { AMETA_SHIFT_ON = 0x1, AMETA_ALT_ON = 0x2, AMETA_CTRL_ON = 0x1000 };
enum { AMOTION_DOWN = 0, AMOTION_UP = 1, AMOTION_MOVE = 2 };

// True if this build can mirror at all (the scrcpy server is available).
bool        mirror_supported(char *why, size_t cap);
// Version of the bundled scrcpy server ("5.0.1").
const char *mirror_server_version(void);
// Asks the scrcpy server for the phone's launchable apps and their names
// (list_apps=true). Blocks for a few seconds; call it from a worker thread.
// Returns the raw server output (caller frees) or NULL with err set.
char       *mirror_list_apps(const char *serial, char *err, size_t cap);

Mirror     *mirror_start(const char *serial, const MirrorOptions *opt);
// Stops the session; returns immediately (threads wind down on their own).
void        mirror_stop(Mirror *m);

MirrorState mirror_state(Mirror *m, char *message, size_t cap);
const char *mirror_serial(Mirror *m);
// Device name reported by the phone ("" until connected).
void        mirror_device_name(Mirror *m, char *out, size_t cap);
// True when no video decoder was available and screenshots are used instead.
bool        mirror_is_fallback(Mirror *m);
// Short description of how the screen is received ("H.264 · libavcodec 61").
void        mirror_describe(Mirror *m, char *out, size_t cap);
// Frames received per second (decoded pictures or screenshots), updated each second.
float       mirror_fps(Mirror *m);

// Locks the newest picture (RGBA, width*height*4) if it changed since *seq;
// *seq is updated. Always pair a true return with mirror_unlock_frame().
bool        mirror_lock_frame(Mirror *m, uint32_t *seq, const uint8_t **rgba, int *width, int *height);
void        mirror_unlock_frame(Mirror *m);
// Size of the phone screen as currently streamed (0 until known).
void        mirror_screen_size(Mirror *m, int *width, int *height);

// Screenshot: saves a full-resolution, lossless PNG of the phone screen (`screencap -p`)
// to `path` on a background thread. When that fails and `m` is showing a picture, the
// last mirrored picture is saved instead (stream resolution). Never blocks.
typedef struct MirrorShot MirrorShot;
MirrorShot *mirror_screenshot_start(const char *serial, Mirror *m, const char *path);
// 0 while working; 1 = saved, -1 = failed (err filled). On a non-zero return the job
// is freed. *fromStream is set when the mirrored picture had to be used.
int         mirror_screenshot_poll(MirrorShot *s, char *err, size_t errCap, bool *fromStream);

// Control. Coordinates are normalised to the picture (0..1 from the top left).
void        mirror_touch(Mirror *m, int action, float nx, float ny);
void        mirror_scroll(Mirror *m, float nx, float ny, float hscroll, float vscroll);
void        mirror_key(Mirror *m, int keycode, int metastate);            // press + release
void        mirror_key_event(Mirror *m, int action, int keycode, int repeat, int metastate);
void        mirror_text(Mirror *m, const char *utf8);
void        mirror_back(Mirror *m);                                        // back, or wake the screen
void        mirror_expand_notifications(Mirror *m);
void        mirror_expand_settings(Mirror *m);
void        mirror_rotate(Mirror *m);
void        mirror_set_display_power(Mirror *m, bool on);
bool        mirror_display_on(Mirror *m);
// Sets the phone clipboard; paste=true also pastes it into the focused field.
void        mirror_set_clipboard(Mirror *m, const char *utf8, bool paste);
// Asks the phone to copy (copyKey 1) or cut (2) the selection and send its clipboard.
void        mirror_request_clipboard(Mirror *m, int copyKey);
// Clipboard text received from the phone since the last call (caller frees), or NULL.
char       *mirror_take_clipboard(Mirror *m);

#endif
