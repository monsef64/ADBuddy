// ADBuddy - native "drag files out of the window" support.
//
// Windows: OLE DoDragDrop with a CF_HDROP data object.
// Linux:   XDND source implemented on a private Xlib connection (works on X11
//          and under XWayland).
//
// The call is modal: it returns once the user releases the mouse button.
#ifndef ADBUDDY_DRAGOUT_H
#define ADBUDDY_DRAGOUT_H

typedef enum DragOutResult {
    DRAGOUT_DROPPED,
    DRAGOUT_CANCELLED,
    DRAGOUT_UNSUPPORTED,
    DRAGOUT_ERROR,
} DragOutResult;

// Must be called once from the UI thread after the window is created.
void dragout_init(void *nativeWindowHandle);
// paths: absolute local paths (UTF-8). Must be called while the left mouse
// button is held down.
DragOutResult dragout_files(const char *const *paths, int count);

#endif
