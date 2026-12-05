// ADBuddy - drag files out of the window (Windows, OLE)
#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <oleidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "dragout.h"

static HWND g_hwnd;
static bool g_oleOk;

// ---------------------------------------------------------------------------
// IDropSource
// ---------------------------------------------------------------------------
typedef struct DropSource {
    IDropSource iface;
    LONG        ref;
} DropSource;

static HRESULT STDMETHODCALLTYPE ds_QueryInterface(IDropSource *This, REFIID riid, void **ppv) {
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropSource)) {
        *ppv = This;
        This->lpVtbl->AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE ds_AddRef(IDropSource *This) {
    return (ULONG)InterlockedIncrement(&((DropSource *)This)->ref);
}
static ULONG STDMETHODCALLTYPE ds_Release(IDropSource *This) {
    LONG r = InterlockedDecrement(&((DropSource *)This)->ref);
    if (r == 0) free(This);
    return (ULONG)r;
}
static HRESULT STDMETHODCALLTYPE ds_QueryContinueDrag(IDropSource *This, BOOL escape, DWORD keys) {
    (void)This;
    if (escape) return DRAGDROP_S_CANCEL;
    if (!(keys & MK_LBUTTON)) return DRAGDROP_S_DROP;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE ds_GiveFeedback(IDropSource *This, DWORD effect) {
    (void)This; (void)effect;
    return DRAGDROP_S_USEDEFAULTCURSORS;
}
static IDropSourceVtbl g_dsVtbl = {
    ds_QueryInterface, ds_AddRef, ds_Release, ds_QueryContinueDrag, ds_GiveFeedback
};

// ---------------------------------------------------------------------------
void dragout_init(void *nativeWindowHandle) {
    g_hwnd = (HWND)nativeWindowHandle;
    HRESULT hr = OleInitialize(NULL);
    g_oleOk = SUCCEEDED(hr);
}

static HGLOBAL make_hdrop(const char *const *paths, int count) {
    size_t chars = 1;
    for (int i = 0; i < count; i++) chars += (size_t)MultiByteToWideChar(CP_UTF8, 0, paths[i], -1, NULL, 0);
    HGLOBAL h = GlobalAlloc(GHND, sizeof(DROPFILES) + chars * sizeof(WCHAR));
    if (!h) return NULL;
    DROPFILES *df = (DROPFILES *)GlobalLock(h);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    WCHAR *w = (WCHAR *)((char *)df + sizeof(DROPFILES));
    for (int i = 0; i < count; i++) {
        int n = MultiByteToWideChar(CP_UTF8, 0, paths[i], -1, w, (int)chars);
        for (int k = 0; k < n; k++) if (w[k] == L'/') w[k] = L'\\';
        w += n;   // includes terminating NUL
    }
    *w = 0;       // double NUL
    GlobalUnlock(h);
    return h;
}

DragOutResult dragout_files(const char *const *paths, int count) {
    if (!g_oleOk || count <= 0) return DRAGOUT_UNSUPPORTED;

    IDataObject *data = NULL;
    HRESULT hr = SHCreateDataObject(NULL, 0, NULL, NULL, &IID_IDataObject, (void **)&data);
    if (FAILED(hr) || !data) return DRAGOUT_ERROR;

    FORMATETC fmt = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med;
    memset(&med, 0, sizeof(med));
    med.tymed = TYMED_HGLOBAL;
    med.hGlobal = make_hdrop(paths, count);
    if (!med.hGlobal || FAILED(IDataObject_SetData(data, &fmt, &med, TRUE))) {
        if (med.hGlobal) GlobalFree(med.hGlobal);
        IDataObject_Release(data);
        return DRAGOUT_ERROR;
    }

    // Tell targets we'd like a copy (Explorer otherwise may choose "move" on same volume).
    CLIPFORMAT cfEffect = (CLIPFORMAT)RegisterClipboardFormatW(L"Preferred DropEffect");
    HGLOBAL he = GlobalAlloc(GHND, sizeof(DWORD));
    if (he) {
        DWORD *pe = (DWORD *)GlobalLock(he);
        *pe = DROPEFFECT_COPY;
        GlobalUnlock(he);
        FORMATETC fe = { cfEffect, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM me;
        memset(&me, 0, sizeof(me));
        me.tymed = TYMED_HGLOBAL;
        me.hGlobal = he;
        if (FAILED(IDataObject_SetData(data, &fe, &me, TRUE))) GlobalFree(he);
    }

    DropSource *src = (DropSource *)calloc(1, sizeof(DropSource));
    src->iface.lpVtbl = &g_dsVtbl;
    src->ref = 1;

    DWORD effect = DROPEFFECT_NONE;
    hr = DoDragDrop(data, &src->iface, DROPEFFECT_COPY, &effect);

    src->iface.lpVtbl->Release(&src->iface);
    IDataObject_Release(data);

    // DoDragDrop swallowed the button-up message: let GLFW know the button was released.
    if (g_hwnd) {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(g_hwnd, &pt);
        PostMessageW(g_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
    }

    if (hr == DRAGDROP_S_DROP && effect != DROPEFFECT_NONE) return DRAGOUT_DROPPED;
    if (hr == DRAGDROP_S_DROP || hr == DRAGDROP_S_CANCEL) return DRAGOUT_CANCELLED;
    return DRAGOUT_ERROR;
}

#endif // _WIN32
