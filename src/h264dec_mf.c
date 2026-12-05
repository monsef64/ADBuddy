// ADBuddy - H.264 decoder backed by the Windows Media Foundation decoder MFT.
//
// mfplat.dll is loaded at runtime (Windows "N" editions ship without it unless
// the Media Feature Pack is installed). Every function here runs on the
// mirror's video thread, which owns the COM apartment it initialises.
#if defined(_WIN32)

#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "h264dec.h"

// {62CE7E72-4C71-4d20-B15D-452831A87D9D} Microsoft H.264 Video Decoder MFT
static const GUID kClsidMsH264Dec = { 0x62ce7e72, 0x4c71, 0x4d20, { 0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d } };
// MF_LOW_LATENCY / CODECAPI_AVLowLatencyMode
static const GUID kLowLatency = { 0x9c27891a, 0xed7a, 0x40e1, { 0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee } };

typedef HRESULT (WINAPI *PFN_MFStartup)(ULONG, DWORD);
typedef HRESULT (WINAPI *PFN_MFCreateMediaType)(IMFMediaType **);
typedef HRESULT (WINAPI *PFN_MFCreateSample)(IMFSample **);
typedef HRESULT (WINAPI *PFN_MFCreateMemoryBuffer)(DWORD, IMFMediaBuffer **);
typedef HRESULT (WINAPI *PFN_MFTEnumEx)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *, const MFT_REGISTER_TYPE_INFO *, IMFActivate ***, UINT32 *);

static struct {
    bool tried, ok;
    char why[256];
    PFN_MFCreateMediaType    createMediaType;
    PFN_MFCreateSample       createSample;
    PFN_MFCreateMemoryBuffer createBuffer;
    PFN_MFTEnumEx            enumEx;
} M;

struct H264Dec {
    IMFTransform *t;
    bool          coInit;
    bool          providesSamples;
    IMFSample    *outSample;        // when we have to allocate the output sample
    DWORD         outSize;
    int           frameW, frameH;   // coded size (e.g. 1088 lines)
    int           width, height;    // visible size
    int           stride;           // default stride of the output type
    GUID          subtype;
    uint8_t      *buf;              // tightly packed copy of the last picture
    size_t        bufCap;
};

const char *h264dec_backend(void) { return M.ok ? "Media Foundation" : "none"; }

bool h264dec_available(char *why, size_t cap) {
    if (!M.tried) {
        M.tried = true;
        const char *force = getenv("ADBUDDY_MIRROR_DECODER");
        HMODULE plat = (force && !strcmp(force, "none")) ? NULL : LoadLibraryW(L"mfplat.dll");
        if (!plat) {
            snprintf(M.why, sizeof(M.why), force && !strcmp(force, "none") ? "the video decoder is disabled (ADBUDDY_MIRROR_DECODER=none)"
                                                                            : "Windows Media Foundation is not available (Windows N editions need the Media Feature Pack)");
        } else {
            PFN_MFStartup startup = (PFN_MFStartup)(void *)GetProcAddress(plat, "MFStartup");
            M.createMediaType = (PFN_MFCreateMediaType)(void *)GetProcAddress(plat, "MFCreateMediaType");
            M.createSample = (PFN_MFCreateSample)(void *)GetProcAddress(plat, "MFCreateSample");
            M.createBuffer = (PFN_MFCreateMemoryBuffer)(void *)GetProcAddress(plat, "MFCreateMemoryBuffer");
            M.enumEx = (PFN_MFTEnumEx)(void *)GetProcAddress(plat, "MFTEnumEx");
            if (!startup || !M.createMediaType || !M.createSample || !M.createBuffer) {
                snprintf(M.why, sizeof(M.why), "this version of Windows Media Foundation is too old");
            } else if (FAILED(startup(MF_VERSION, 1 /* MFSTARTUP_LITE */))) {
                snprintf(M.why, sizeof(M.why), "Windows Media Foundation failed to start");
            } else {
                M.ok = true;
            }
        }
    }
    if (!M.ok && why && cap) snprintf(why, cap, "%s", M.why);
    return M.ok;
}

static IMFTransform *create_transform(void) {
    IMFTransform *t = NULL;
    if (M.enumEx) {
        MFT_REGISTER_TYPE_INFO in = { MFMediaType_Video, MFVideoFormat_H264 };
        IMFActivate **acts = NULL;
        UINT32 n = 0;
        // synchronous MFTs only (hardware decoders are usually asynchronous)
        HRESULT hr = M.enumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                              &in, NULL, &acts, &n);
        if (SUCCEEDED(hr)) {
            for (UINT32 i = 0; i < n; i++) {
                if (!t) IMFActivate_ActivateObject(acts[i], &IID_IMFTransform, (void **)&t);
                IMFActivate_Release(acts[i]);
            }
            CoTaskMemFree(acts);
        }
    }
    if (!t) CoCreateInstance(&kClsidMsH264Dec, NULL, CLSCTX_INPROC_SERVER, &IID_IMFTransform, (void **)&t);
    return t;
}

// Picks NV12 (or I420) output and records the picture geometry.
static bool set_output_type(H264Dec *d) {
    IMFMediaType *chosen = NULL;
    for (DWORD i = 0;; i++) {
        IMFMediaType *mt = NULL;
        if (FAILED(IMFTransform_GetOutputAvailableType(d->t, 0, i, &mt))) break;
        GUID sub;
        if (SUCCEEDED(IMFMediaType_GetGUID(mt, &MF_MT_SUBTYPE, &sub))) {
            if (IsEqualGUID(&sub, &MFVideoFormat_NV12)) { if (chosen) IMFMediaType_Release(chosen); chosen = mt; break; }
            if (!chosen && (IsEqualGUID(&sub, &MFVideoFormat_I420) || IsEqualGUID(&sub, &MFVideoFormat_IYUV))) { chosen = mt; continue; }
        }
        IMFMediaType_Release(mt);
    }
    if (!chosen) return false;
    HRESULT hr = IMFTransform_SetOutputType(d->t, 0, chosen, 0);
    if (SUCCEEDED(hr)) {
        IMFMediaType_GetGUID(chosen, &MF_MT_SUBTYPE, &d->subtype);
        UINT64 fs = 0;
        if (SUCCEEDED(IMFMediaType_GetUINT64(chosen, &MF_MT_FRAME_SIZE, &fs))) {
            d->frameW = (int)(fs >> 32);
            d->frameH = (int)(fs & 0xffffffffu);
        }
        d->width = d->frameW;
        d->height = d->frameH;
        MFVideoArea area;
        UINT32 got = 0;
        if (SUCCEEDED(IMFMediaType_GetBlob(chosen, &MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), &got)) && got == sizeof(area) &&
            area.Area.cx > 0 && area.Area.cy > 0) {
            d->width = area.Area.cx;
            d->height = area.Area.cy;
        }
        UINT32 stride = 0;
        d->stride = SUCCEEDED(IMFMediaType_GetUINT32(chosen, &MF_MT_DEFAULT_STRIDE, &stride)) ? abs((int)stride) : d->frameW;
        MFT_OUTPUT_STREAM_INFO si;
        memset(&si, 0, sizeof(si));
        IMFTransform_GetOutputStreamInfo(d->t, 0, &si);
        d->providesSamples = (si.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
        if (!d->providesSamples && si.cbSize != d->outSize) {
            if (d->outSample) { IMFSample_Release(d->outSample); d->outSample = NULL; }
            d->outSize = si.cbSize;
        }
    }
    IMFMediaType_Release(chosen);
    return SUCCEEDED(hr);
}

H264Dec *h264dec_create(char *err, size_t errCap) {
    if (!h264dec_available(err, errCap)) return NULL;
    H264Dec *d = (H264Dec *)calloc(1, sizeof(H264Dec));
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    d->coInit = SUCCEEDED(co);
    d->t = create_transform();
    if (!d->t) { snprintf(err, errCap, "Windows has no H.264 decoder (Media Feature Pack missing?)"); h264dec_destroy(d); return NULL; }
    IMFAttributes *attrs = NULL;
    if (SUCCEEDED(IMFTransform_GetAttributes(d->t, &attrs)) && attrs) {
        IMFAttributes_SetUINT32(attrs, &kLowLatency, TRUE);
        IMFAttributes_Release(attrs);
    }
    IMFMediaType *in = NULL;
    HRESULT hr = M.createMediaType(&in);
    if (SUCCEEDED(hr)) {
        IMFMediaType_SetGUID(in, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(in, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
        IMFMediaType_SetUINT32(in, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        hr = IMFTransform_SetInputType(d->t, 0, in, 0);
        IMFMediaType_Release(in);
    }
    if (FAILED(hr)) { snprintf(err, errCap, "the H.264 decoder rejected the stream format (0x%08lX)", (unsigned long)hr); h264dec_destroy(d); return NULL; }
    set_output_type(d);   // may only be possible after the first picture (MF_E_TRANSFORM_STREAM_CHANGE)
    IMFTransform_ProcessMessage(d->t, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    IMFTransform_ProcessMessage(d->t, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return d;
}

// Copies the decoded picture out of the sample into d->buf as packed Y + chroma.
static bool copy_picture(H264Dec *d, IMFSample *s) {
    IMFMediaBuffer *mb = NULL;
    if (FAILED(IMFSample_ConvertToContiguousBuffer(s, &mb))) return false;
    BYTE *p = NULL;
    LONG pitch = 0;
    IMF2DBuffer *b2 = NULL;
    DWORD len = 0;
    bool locked2d = false;
    if (SUCCEEDED(IMFMediaBuffer_QueryInterface(mb, &IID_IMF2DBuffer, (void **)&b2)) && SUCCEEDED(IMF2DBuffer_Lock2D(b2, &p, &pitch))) {
        locked2d = true;
    } else if (SUCCEEDED(IMFMediaBuffer_Lock(mb, &p, NULL, &len))) {
        pitch = d->stride > 0 ? d->stride : d->frameW;
    } else {
        if (b2) IMF2DBuffer_Release(b2);
        IMFMediaBuffer_Release(mb);
        return false;
    }
    if (pitch < 0) pitch = -pitch;   // bottom-up is not used for YUV, but be safe
    int w = d->width, h = d->height, rowsAlloc = d->frameH > 0 ? d->frameH : h;
    size_t need = (size_t)w * (size_t)h * 3 / 2 + (size_t)w * 2;
    if (need > d->bufCap) { free(d->buf); d->buf = (uint8_t *)malloc(need); d->bufCap = d->buf ? need : 0; }
    bool ok = d->buf != NULL;
    if (ok) {
        for (int y = 0; y < h; y++) memcpy(d->buf + (size_t)y * w, p + (size_t)y * pitch, (size_t)w);
        uint8_t *dst = d->buf + (size_t)w * h;
        const BYTE *chroma = p + (size_t)pitch * rowsAlloc;
        int ch = (h + 1) / 2;
        if (IsEqualGUID(&d->subtype, &MFVideoFormat_NV12)) {
            for (int y = 0; y < ch; y++) memcpy(dst + (size_t)y * w, chroma + (size_t)y * pitch, (size_t)w);
        } else {   // I420: U plane then V plane, each pitch/2 wide
            int cw = (w + 1) / 2;
            const BYTE *u = chroma, *v = chroma + (size_t)(pitch / 2) * ((rowsAlloc + 1) / 2);
            for (int y = 0; y < ch; y++) {
                memcpy(dst + (size_t)y * cw, u + (size_t)y * (pitch / 2), (size_t)cw);
                memcpy(dst + (size_t)cw * ch + (size_t)y * cw, v + (size_t)y * (pitch / 2), (size_t)cw);
            }
        }
    }
    if (locked2d) IMF2DBuffer_Unlock2D(b2); else IMFMediaBuffer_Unlock(mb);
    if (b2) IMF2DBuffer_Release(b2);
    IMFMediaBuffer_Release(mb);
    return ok;
}

// Pulls every available picture; returns 1 if at least one was produced.
static int drain(H264Dec *d) {
    int got = 0;
    for (int guard = 0; guard < 16; guard++) {
        if (!d->providesSamples && !d->outSample && d->outSize > 0) {
            IMFMediaBuffer *mb = NULL;
            if (FAILED(M.createBuffer(d->outSize, &mb))) return -1;
            if (FAILED(M.createSample(&d->outSample))) { IMFMediaBuffer_Release(mb); return -1; }
            IMFSample_AddBuffer(d->outSample, mb);
            IMFMediaBuffer_Release(mb);
        }
        MFT_OUTPUT_DATA_BUFFER ob;
        memset(&ob, 0, sizeof(ob));
        ob.dwStreamID = 0;
        ob.pSample = d->providesSamples ? NULL : d->outSample;
        DWORD status = 0;
        HRESULT hr = IMFTransform_ProcessOutput(d->t, 0, 1, &ob, &status);
        if (ob.pEvents) IMFCollection_Release(ob.pEvents);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) break;
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            if (!set_output_type(d)) return -1;
            continue;
        }
        if (FAILED(hr)) return got ? 1 : -1;
        if (ob.pSample) {
            if (copy_picture(d, ob.pSample)) got = 1;
            if (d->providesSamples) IMFSample_Release(ob.pSample);
        }
    }
    return got;
}

int h264dec_decode(H264Dec *d, const uint8_t *data, size_t len, int64_t pts, DecFrame *out) {
    IMFMediaBuffer *mb = NULL;
    IMFSample *s = NULL;
    if (FAILED(M.createBuffer((DWORD)len, &mb))) return -1;
    BYTE *p = NULL;
    if (FAILED(IMFMediaBuffer_Lock(mb, &p, NULL, NULL))) { IMFMediaBuffer_Release(mb); return -1; }
    memcpy(p, data, len);
    IMFMediaBuffer_Unlock(mb);
    IMFMediaBuffer_SetCurrentLength(mb, (DWORD)len);
    if (FAILED(M.createSample(&s))) { IMFMediaBuffer_Release(mb); return -1; }
    IMFSample_AddBuffer(s, mb);
    IMFMediaBuffer_Release(mb);
    IMFSample_SetSampleTime(s, pts * 10);   // microseconds -> 100 ns units

    int got = 0;
    HRESULT hr = IMFTransform_ProcessInput(d->t, 0, s, 0);
    if (hr == MF_E_NOTACCEPTING) {
        int r = drain(d);
        if (r > 0) got = 1;
        hr = IMFTransform_ProcessInput(d->t, 0, s, 0);
    }
    IMFSample_Release(s);
    if (FAILED(hr)) return got ? 1 : -1;
    int r = drain(d);
    if (r < 0 && !got) return -1;
    if (r > 0) got = 1;
    if (!got) return 0;

    memset(out, 0, sizeof(*out));
    out->width = d->width;
    out->height = d->height;
    out->data[0] = d->buf;
    out->stride[0] = d->width;
    if (IsEqualGUID(&d->subtype, &MFVideoFormat_NV12)) {
        out->fmt = DEC_FMT_NV12;
        out->data[1] = d->buf + (size_t)d->width * d->height;
        out->stride[1] = d->width;
    } else {
        int cw = (d->width + 1) / 2, ch = (d->height + 1) / 2;
        out->fmt = DEC_FMT_I420;
        out->data[1] = d->buf + (size_t)d->width * d->height;
        out->data[2] = out->data[1] + (size_t)cw * ch;
        out->stride[1] = out->stride[2] = cw;
    }
    return 1;
}

void h264dec_destroy(H264Dec *d) {
    if (!d) return;
    if (d->t) {
        IMFTransform_ProcessMessage(d->t, MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        IMFTransform_Release(d->t);
    }
    if (d->outSample) IMFSample_Release(d->outSample);
    free(d->buf);
    if (d->coInit) CoUninitialize();
    free(d);
}

#endif
