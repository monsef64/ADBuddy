// ADBuddy - drag files out of the window (Linux, XDND protocol v5 source)
//
// GLFW owns the pointer (implicit grab) while the button is held, so instead of
// grabbing we open a private X connection, poll the pointer with XQueryPointer
// and talk XDND to whatever window is under the cursor. The drop data is served
// as text/uri-list through the XdndSelection.
#if !defined(_WIN32) && !defined(ADBUDDY_NO_X11)

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>

#include "dragout.h"
#include "util.h"
#include "platform.h"

#define XDND_VERSION 5

typedef struct Atoms {
    Atom aware, proxy, enter, position, status, leave, drop, finished, selection;
    Atom actionCopy, typeList, uriList, textPlain, textPlainUtf8, utf8, targets, wmPid;
} Atoms;

void dragout_init(void *nativeWindowHandle) { (void)nativeWindowHandle; }

static void sleep_ms(int ms) {
    struct timespec ts = { 0, (long)ms * 1000000L };
    nanosleep(&ts, NULL);
}

static bool get_atom_prop(Display *d, Window w, Atom prop, Atom type, unsigned long *out) {
    Atom actual;
    int fmt;
    unsigned long n = 0, rest = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(d, w, prop, 0, 1, False, type, &actual, &fmt, &n, &rest, &data) != Success) return false;
    bool ok = data && n >= 1 && fmt == 32;
    if (ok) *out = ((unsigned long *)data)[0];
    if (data) XFree(data);
    return ok;
}

static int g_xerror;
static int ignore_x_errors(Display *d, XErrorEvent *e) { (void)d; (void)e; g_xerror = 1; return 0; }

// Mutter/GNOME (and other GTK-aware window managers) pick the dark or light
// title bar style from this property.
//
// nativeWindow is raylib's GetWindowHandle(). With GLFW on X11 that is NOT the
// X Window itself but a pointer to a variable holding it (&windowHandleX11), so
// it must be dereferenced. Passing the pointer value as a Window made the X
// server answer BadWindow, and Xlib's default error handler exits the process.
// A cosmetic hint must never be able to do that, so errors are also swallowed.
void plat_window_set_dark(void *nativeWindow, bool dark) {
    if (!nativeWindow) return;
    Window w = *(const Window *)nativeWindow;
    if (w == None) return;
    Display *d = XOpenDisplay(NULL);
    if (!d) return;
    int (*oldHandler)(Display *, XErrorEvent *) = XSetErrorHandler(ignore_x_errors);
    const char *v = dark ? "dark" : "light";
    XChangeProperty(d, w, XInternAtom(d, "_GTK_THEME_VARIANT", False),
                    XInternAtom(d, "UTF8_STRING", False), 8, PropModeReplace, (const unsigned char *)v, (int)strlen(v));
    XSync(d, False);   // errors (if any) are delivered before the handler is restored
    XSetErrorHandler(oldHandler);
    XCloseDisplay(d);
}

// Returns the XdndAware window under (x,y) (or None). *proxy receives the window
// messages must be sent to, *version the protocol version. *self is set when the
// window belongs to this process.
static Window find_target(Display *d, const Atoms *A, Window root, int x, int y, Window *proxy, int *version, bool *self) {
    Window w = root, child = None;
    int cx, cy;
    *self = false;
    for (int depth = 0; depth < 24; depth++) {
        g_xerror = 0;
        if (!XTranslateCoordinates(d, root, w, x, y, &cx, &cy, &child) || g_xerror) return None;
        if (w != root) {
            unsigned long ver = 0, prox = 0;
            Window probe = w;
            if (get_atom_prop(d, w, A->proxy, XA_WINDOW, &prox) && prox) {
                unsigned long check = 0;
                if (get_atom_prop(d, (Window)prox, A->proxy, XA_WINDOW, &check) && check == prox) probe = (Window)prox;
            }
            if (get_atom_prop(d, probe, A->aware, XA_ATOM, &ver)) {
                unsigned long pid = 0;
                if (get_atom_prop(d, w, A->wmPid, XA_CARDINAL, &pid) && (pid_t)pid == getpid()) *self = true;
                *proxy = probe;
                *version = (int)(ver < XDND_VERSION ? ver : XDND_VERSION);
                return *self ? None : w;
            }
        }
        if (child == None) break;
        w = child;
    }
    // desktop (root window, possibly with a proxy)
    unsigned long prox = 0, ver = 0;
    if (get_atom_prop(d, root, A->proxy, XA_WINDOW, &prox) && prox && get_atom_prop(d, (Window)prox, A->aware, XA_ATOM, &ver)) {
        *proxy = (Window)prox;
        *version = (int)(ver < XDND_VERSION ? ver : XDND_VERSION);
        return root;
    }
    return None;
}

static void send_client_message(Display *d, Window target, Window dest, Atom type, long l0, long l1, long l2, long l3, long l4) {
    XEvent e;
    memset(&e, 0, sizeof(e));
    e.xclient.type = ClientMessage;
    e.xclient.display = d;
    e.xclient.window = target;
    e.xclient.message_type = type;
    e.xclient.format = 32;
    e.xclient.data.l[0] = l0;
    e.xclient.data.l[1] = l1;
    e.xclient.data.l[2] = l2;
    e.xclient.data.l[3] = l3;
    e.xclient.data.l[4] = l4;
    g_xerror = 0;
    XSendEvent(d, dest, False, NoEventMask, &e);
    XFlush(d);
}

static void answer_selection_request(Display *d, const Atoms *A, XSelectionRequestEvent *r, const char *uris, size_t urisLen, const char *plain, size_t plainLen) {
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xselection.type = SelectionNotify;
    ev.xselection.display = r->display;
    ev.xselection.requestor = r->requestor;
    ev.xselection.selection = r->selection;
    ev.xselection.target = r->target;
    ev.xselection.time = r->time;
    ev.xselection.property = None;
    Atom prop = r->property != None ? r->property : r->target;
    g_xerror = 0;
    if (r->target == A->targets) {
        Atom list[5] = { A->targets, A->uriList, A->textPlainUtf8, A->utf8, A->textPlain };
        XChangeProperty(d, r->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *)list, 5);
        ev.xselection.property = prop;
    } else if (r->target == A->uriList) {
        XChangeProperty(d, r->requestor, prop, r->target, 8, PropModeReplace, (const unsigned char *)uris, (int)urisLen);
        ev.xselection.property = prop;
    } else if (r->target == A->textPlain || r->target == A->textPlainUtf8 || r->target == A->utf8 || r->target == XA_STRING) {
        XChangeProperty(d, r->requestor, prop, r->target, 8, PropModeReplace, (const unsigned char *)plain, (int)plainLen);
        ev.xselection.property = prop;
    }
    XSendEvent(d, r->requestor, False, NoEventMask, &ev);
    XFlush(d);
}

DragOutResult dragout_files(const char *const *paths, int count) {
    if (count <= 0) return DRAGOUT_CANCELLED;
    Display *d = XOpenDisplay(NULL);
    if (!d) return DRAGOUT_UNSUPPORTED;
    int (*oldHandler)(Display *, XErrorEvent *) = XSetErrorHandler(ignore_x_errors);

    Atoms A;
    A.aware = XInternAtom(d, "XdndAware", False);
    A.proxy = XInternAtom(d, "XdndProxy", False);
    A.enter = XInternAtom(d, "XdndEnter", False);
    A.position = XInternAtom(d, "XdndPosition", False);
    A.status = XInternAtom(d, "XdndStatus", False);
    A.leave = XInternAtom(d, "XdndLeave", False);
    A.drop = XInternAtom(d, "XdndDrop", False);
    A.finished = XInternAtom(d, "XdndFinished", False);
    A.selection = XInternAtom(d, "XdndSelection", False);
    A.actionCopy = XInternAtom(d, "XdndActionCopy", False);
    A.typeList = XInternAtom(d, "XdndTypeList", False);
    A.uriList = XInternAtom(d, "text/uri-list", False);
    A.textPlain = XInternAtom(d, "text/plain", False);
    A.textPlainUtf8 = XInternAtom(d, "text/plain;charset=utf-8", False);
    A.utf8 = XInternAtom(d, "UTF8_STRING", False);
    A.targets = XInternAtom(d, "TARGETS", False);
    A.wmPid = XInternAtom(d, "_NET_WM_PID", False);

    Window root = DefaultRootWindow(d);
    Window src = XCreateSimpleWindow(d, root, -10, -10, 1, 1, 0, 0, 0);
    XSelectInput(d, src, PropertyChangeMask);

    // Obtain a server timestamp (zero-length property append -> PropertyNotify).
    Atom stamp = XInternAtom(d, "ADBUDDY_TIMESTAMP", False);
    XChangeProperty(d, src, stamp, XA_STRING, 8, PropModeAppend, NULL, 0);
    XEvent pe;
    XWindowEvent(d, src, PropertyChangeMask, &pe);
    Time t = pe.xproperty.time;

    // Advertise our types on the source window (used when more than 3 types).
    Atom types[3] = { A.uriList, A.textPlainUtf8, A.textPlain };
    XChangeProperty(d, src, A.typeList, XA_ATOM, 32, PropModeReplace, (unsigned char *)types, 3);

    XSetSelectionOwner(d, A.selection, src, t);
    if (XGetSelectionOwner(d, A.selection) != src) {
        XDestroyWindow(d, src);
        XSetErrorHandler(oldHandler);
        XCloseDisplay(d);
        return DRAGOUT_ERROR;
    }

    // Build payloads
    size_t cap = 256;
    for (int i = 0; i < count; i++) cap += strlen(paths[i]) * 3 + 16;
    char *uris = (char *)malloc(cap);
    char *plain = (char *)malloc(cap);
    uris[0] = 0;
    plain[0] = 0;
    for (int i = 0; i < count; i++) {
        char uri[PLAT_PATH_MAX * 3];
        path_to_file_uri(uri, sizeof(uri), paths[i]);
        strcat(uris, uri);
        strcat(uris, "\r\n");
        strcat(plain, paths[i]);
        if (i + 1 < count) strcat(plain, "\n");
    }
    size_t urisLen = strlen(uris), plainLen = strlen(plain);

    Window cur = None, curDest = None;
    int curVer = 0;
    bool accepted = false, waitingStatus = false;
    int lastX = -100000, lastY = -100000;
    uint64_t lastSent = 0;
    DragOutResult result = DRAGOUT_CANCELLED;

    for (;;) {
        while (XPending(d)) {
            XEvent ev;
            XNextEvent(d, &ev);
            if (ev.type == ClientMessage && ev.xclient.message_type == A.status) {
                if ((Window)ev.xclient.data.l[0] == cur) {
                    accepted = (ev.xclient.data.l[1] & 1) != 0;
                    waitingStatus = false;
                }
            } else if (ev.type == SelectionRequest) {
                answer_selection_request(d, &A, &ev.xselectionrequest, uris, urisLen, plain, plainLen);
            }
        }

        Window rr, cw;
        int rx, ry, wx, wy;
        unsigned int mask = 0;
        if (!XQueryPointer(d, root, &rr, &cw, &rx, &ry, &wx, &wy, &mask)) break;
        uint64_t now = plat_time_ms();

        if (!(mask & Button1Mask)) {
            if (cur != None && accepted) {
                send_client_message(d, cur, curDest, A.drop, (long)src, 0, (long)t, 0, 0);
                // serve the data until the target says it's finished (or timeout)
                uint64_t start = plat_time_ms();
                bool finished = false;
                while (!finished && plat_time_ms() - start < 8000) {
                    while (XPending(d)) {
                        XEvent ev;
                        XNextEvent(d, &ev);
                        if (ev.type == SelectionRequest) answer_selection_request(d, &A, &ev.xselectionrequest, uris, urisLen, plain, plainLen);
                        else if (ev.type == ClientMessage && ev.xclient.message_type == A.finished) finished = true;
                    }
                    if (!finished) sleep_ms(5);
                }
                result = DRAGOUT_DROPPED;
            } else if (cur != None) {
                send_client_message(d, cur, curDest, A.leave, (long)src, 0, 0, 0, 0);
            }
            break;
        }

        Window dest = None;
        int ver = 0;
        bool self = false;
        Window tgt = find_target(d, &A, root, rx, ry, &dest, &ver, &self);
        if (tgt != cur) {
            if (cur != None) send_client_message(d, cur, curDest, A.leave, (long)src, 0, 0, 0, 0);
            cur = tgt;
            curDest = dest;
            curVer = ver;
            accepted = false;
            waitingStatus = false;
            lastX = lastY = -100000;
            if (cur != None) {
                send_client_message(d, cur, curDest, A.enter, (long)src, ((long)curVer << 24),
                                    (long)types[0], (long)types[1], (long)types[2]);
            }
        }
        if (cur != None) {
            bool moved = rx != lastX || ry != lastY;
            if (waitingStatus && now - lastSent > 1000) waitingStatus = false;   // target too slow
            if (!waitingStatus && (moved || now - lastSent > 250)) {
                send_client_message(d, cur, curDest, A.position, (long)src, 0, ((long)rx << 16) | (ry & 0xFFFF), (long)t, (long)A.actionCopy);
                waitingStatus = true;
                lastX = rx;
                lastY = ry;
                lastSent = now;
            }
        }
        sleep_ms(8);
    }

    free(uris);
    free(plain);
    XDestroyWindow(d, src);
    XSync(d, False);
    XSetErrorHandler(oldHandler);
    XCloseDisplay(d);
    return result;
}

#elif !defined(_WIN32)
// Built without X11 support
#include "dragout.h"
#include "platform.h"
void dragout_init(void *h) { (void)h; }
void plat_window_set_dark(void *nativeWindow, bool dark) { (void)nativeWindow; (void)dark; }
DragOutResult dragout_files(const char *const *paths, int count) { (void)paths; (void)count; return DRAGOUT_UNSUPPORTED; }
#endif
