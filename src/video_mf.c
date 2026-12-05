// ADBuddy - video playback through Windows Media Foundation
//
// Uses the codecs that ship with Windows (H.264, HEVC with the store extension,
// VP9, AAC, MP3, ...). mfplat.dll / mfreadwrite.dll are loaded at runtime so the
// executable still starts on "N" editions without the Media Feature Pack.
//
// Two IMFSourceReaders run on their own threads: one decodes video to RGB32
// (frames go into a small queue), the other decodes audio to 16-bit PCM and
// feeds waveOut. The audio device position is the master clock; files without
// audio (or after audio ended) fall back to the wall clock.
#if defined(_WIN32)

#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "video.h"
#include "platform.h"
#include "util.h"

typedef HRESULT (WINAPI *PFN_MFStartup)(ULONG, DWORD);
typedef HRESULT (WINAPI *PFN_MFCreateAttributes)(IMFAttributes **, UINT32);
typedef HRESULT (WINAPI *PFN_MFCreateMediaType)(IMFMediaType **);
typedef HRESULT (WINAPI *PFN_MFCreateSourceReaderFromURL)(LPCWSTR, IMFAttributes *, IMFSourceReader **);

static struct {
    bool tried, ok;
    char why[256];
    PFN_MFCreateAttributes          createAttributes;
    PFN_MFCreateMediaType           createMediaType;
    PFN_MFCreateSourceReaderFromURL createReader;
} M;

static bool load_mf(void) {
    if (M.tried) return M.ok;
    M.tried = true;
    HMODULE plat = LoadLibraryW(L"mfplat.dll");
    HMODULE rw = LoadLibraryW(L"mfreadwrite.dll");
    if (!plat || !rw) {
        snprintf(M.why, sizeof(M.why), "Windows Media Foundation is not available (Windows N editions need the Media Feature Pack)");
        return false;
    }
    PFN_MFStartup startup = (PFN_MFStartup)(void *)GetProcAddress(plat, "MFStartup");
    M.createAttributes = (PFN_MFCreateAttributes)(void *)GetProcAddress(plat, "MFCreateAttributes");
    M.createMediaType = (PFN_MFCreateMediaType)(void *)GetProcAddress(plat, "MFCreateMediaType");
    M.createReader = (PFN_MFCreateSourceReaderFromURL)(void *)GetProcAddress(rw, "MFCreateSourceReaderFromURL");
    if (!startup || !M.createAttributes || !M.createMediaType || !M.createReader) {
        snprintf(M.why, sizeof(M.why), "This version of Windows Media Foundation is too old");
        return false;
    }
    HRESULT hr = startup(MF_VERSION, 1 /* MFSTARTUP_LITE: no network sources */);
    if (FAILED(hr)) {
        snprintf(M.why, sizeof(M.why), "Windows Media Foundation failed to start (0x%08lX)", (unsigned long)hr);
        return false;
    }
    M.ok = true;
    return true;
}

const char *video_backend_name(void) { return "Windows Media Foundation"; }

bool video_backend_available(char *why, size_t cap) {
    bool ok = load_mf();
    if (!ok && why && cap) str_copy(why, cap, M.why);
    return ok;
}

// ---------------------------------------------------------------------------
#define VQ 4
#define AUDIO_MAX_HDRS 24

typedef struct VFrame {
    double         pts;
    unsigned char *px;
    size_t         cap;
    int            w, h;
} VFrame;

struct Video {
    PlatMutex *mu;
    PlatCond  *cv;
    int        refs;
    bool       quit;
    wchar_t   *wpath;

    int        vInit, aInit;   // 0 pending, 1 ok, -1 none / failed
    HRESULT    vHr;
    double     duration;

    VFrame     q[VQ];
    int        qHead, qCount;
    VFrame     cur;
    bool       vEos;

    int        seekGen, vGen, aGen;
    double     seekTarget;
    bool       seekAccurate;
    bool       needFrame;      // show the first decoded frame after a seek even if paused

    bool       paused;
    bool       ended;
    bool       gotFrame;
    double     wallBase;
    uint64_t   wallAt;
    uint64_t   waitSince;      // waiting for audio to start (clock frozen)

    bool       aStarted, aEos, aDrained;
    double     aClock;
    uint64_t   aClockAt;
    float      volume;
    bool       muted;

    double     lastPos;
    char       err[300];
};

static void video_free(Video *v) {
    for (int i = 0; i < VQ; i++) free(v->q[i].px);
    free(v->cur.px);
    free(v->wpath);
    plat_cond_destroy(v->cv);
    plat_mutex_destroy(v->mu);
    free(v);
}

static void video_unref(Video *v) {
    plat_mutex_lock(v->mu);
    int left = --v->refs;
    plat_cond_broadcast(v->cv);
    plat_mutex_unlock(v->mu);
    if (left == 0) video_free(v);
}

static const GUID kGuidNull;   // GUID_NULL: position in 100 ns units

static void seek_reader(IMFSourceReader *r, double t) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    pv.vt = VT_I8;
    pv.hVal.QuadPart = (LONGLONG)(t * 1e7);
    IMFSourceReader_SetCurrentPosition(r, &kGuidNull, &pv);
    PropVariantClear(&pv);
}

static double reader_duration(IMFSourceReader *r) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    double d = 0;
    if (SUCCEEDED(IMFSourceReader_GetPresentationAttribute(r, (DWORD)MF_SOURCE_READER_MEDIASOURCE, &MF_PD_DURATION, &pv)))
        d = (double)pv.uhVal.QuadPart / 1e7;
    PropVariantClear(&pv);
    return d;
}

static HRESULT create_reader(const wchar_t *path, bool video, IMFSourceReader **out) {
    *out = NULL;
    HRESULT hr = E_FAIL;
    for (int attempt = 0; attempt < 2; attempt++) {
        IMFAttributes *attr = NULL;
        if (FAILED(M.createAttributes(&attr, 1))) return E_OUTOFMEMORY;
        if (video) IMFAttributes_SetUINT32(attr, attempt == 0 ? &MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING
                                                              : &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        hr = M.createReader(path, attr, out);
        IMFAttributes_Release(attr);
        if (SUCCEEDED(hr) || !video) break;
    }
    return hr;
}

// ---- video ----------------------------------------------------------------
typedef struct VideoFormat { int w, h, cropX, cropY, cropW, cropH; LONG stride; } VideoFormat;

static bool read_video_format(IMFSourceReader *r, VideoFormat *f) {
    IMFMediaType *mt = NULL;
    if (FAILED(IMFSourceReader_GetCurrentMediaType(r, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &mt))) return false;
    UINT64 size = 0;
    UINT32 stride = 0;
    bool ok = SUCCEEDED(IMFMediaType_GetUINT64(mt, &MF_MT_FRAME_SIZE, &size));
    f->w = (int)(size >> 32);
    f->h = (int)(size & 0xFFFFFFFF);
    if (SUCCEEDED(IMFMediaType_GetUINT32(mt, &MF_MT_DEFAULT_STRIDE, &stride))) f->stride = (LONG)(INT32)stride;
    else f->stride = (LONG)f->w * 4;
    f->cropX = f->cropY = 0;
    f->cropW = f->w;
    f->cropH = f->h;
    MFVideoArea area;
    UINT32 blobSize = 0;
    if (SUCCEEDED(IMFMediaType_GetBlob(mt, &MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), &blobSize)) && blobSize == sizeof(area)) {
        int x = area.OffsetX.value, y = area.OffsetY.value, w = (int)area.Area.cx, h = (int)area.Area.cy;
        if (x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= f->w && y + h <= f->h) { f->cropX = x; f->cropY = y; f->cropW = w; f->cropH = h; }
    }
    IMFMediaType_Release(mt);
    return ok && f->w > 0 && f->h > 0;
}

static DWORD WINAPI video_thread(LPVOID arg) {
    Video *v = (Video *)arg;
    HRESULT coHr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMFSourceReader *r = NULL;
    VideoFormat fmt;
    memset(&fmt, 0, sizeof(fmt));
    HRESULT hr = create_reader(v->wpath, true, &r);
    if (SUCCEEDED(hr)) {
        IMFSourceReader_SetStreamSelection(r, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        hr = IMFSourceReader_SetStreamSelection(r, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    }
    if (SUCCEEDED(hr)) {
        IMFMediaType *mt = NULL;
        hr = M.createMediaType(&mt);
        if (SUCCEEDED(hr)) {
            IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
            IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
            hr = IMFSourceReader_SetCurrentMediaType(r, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, mt);
            IMFMediaType_Release(mt);
        }
    }
    if (SUCCEEDED(hr) && !read_video_format(r, &fmt)) hr = MF_E_INVALIDMEDIATYPE;
    double duration = SUCCEEDED(hr) ? reader_duration(r) : 0;

    plat_mutex_lock(v->mu);
    v->vInit = SUCCEEDED(hr) ? 1 : -1;
    v->vHr = hr;
    if (duration > 0) v->duration = duration;
    plat_cond_broadcast(v->cv);
    plat_mutex_unlock(v->mu);

    int myGen = 0;
    double skipBefore = -1;
    while (SUCCEEDED(hr)) {
        plat_mutex_lock(v->mu);
        if (v->quit) { plat_mutex_unlock(v->mu); break; }
        if (v->seekGen != myGen) {
            myGen = v->seekGen;
            double target = v->seekTarget;
            bool accurate = v->seekAccurate;
            v->qCount = 0;
            v->vEos = false;
            plat_mutex_unlock(v->mu);
            seek_reader(r, target);
            skipBefore = accurate ? target - 0.02 : -1;
            plat_mutex_lock(v->mu);
            v->vGen = myGen;
            plat_mutex_unlock(v->mu);
            continue;
        }
        if (v->qCount >= VQ || v->vEos) {
            plat_cond_wait(v->cv, v->mu, 20);
            plat_mutex_unlock(v->mu);
            continue;
        }
        int slot = (v->qHead + v->qCount) % VQ;
        plat_mutex_unlock(v->mu);

        DWORD stream = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample *s = NULL;
        HRESULT rh = IMFSourceReader_ReadSample(r, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &stream, &flags, &ts, &s);
        if (FAILED(rh) || (flags & MF_SOURCE_READERF_ERROR)) {
            if (s) IMFSample_Release(s);
            plat_mutex_lock(v->mu);
            if (!v->gotFrame && !v->err[0]) snprintf(v->err, sizeof(v->err), "Windows could not decode this video (0x%08lX)", (unsigned long)rh);
            v->vEos = true;
            plat_mutex_unlock(v->mu);
            continue;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) read_video_format(r, &fmt);
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (s) IMFSample_Release(s);
            plat_mutex_lock(v->mu);
            if (myGen == v->seekGen) v->vEos = true;
            plat_mutex_unlock(v->mu);
            continue;
        }
        if (!s) continue;
        double pts = (double)ts / 1e7;
        if (pts < skipBefore) { IMFSample_Release(s); continue; }
        skipBefore = -1;

        IMFMediaBuffer *buf = NULL;
        BYTE *data = NULL;
        DWORD maxLen = 0, len = 0;
        bool pushed = false;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(s, &buf)) && SUCCEEDED(IMFMediaBuffer_Lock(buf, &data, &maxLen, &len))) {
            LONG absStride = fmt.stride < 0 ? -fmt.stride : fmt.stride;
            if (absStride >= fmt.w * 4 && (size_t)len >= (size_t)absStride * (size_t)fmt.h) {
                VFrame *f = &v->q[slot];
                size_t need = (size_t)fmt.cropW * (size_t)fmt.cropH * 4;
                if (f->cap < need) {
                    unsigned char *np = (unsigned char *)realloc(f->px, need);
                    if (np) { f->px = np; f->cap = need; }
                }
                if (f->cap >= need) {
                    for (int y = 0; y < fmt.cropH; y++) {
                        int sy = y + fmt.cropY;
                        const BYTE *src = fmt.stride >= 0 ? data + (size_t)sy * (size_t)absStride
                                                          : data + (size_t)(fmt.h - 1 - sy) * (size_t)absStride;
                        src += (size_t)fmt.cropX * 4;
                        unsigned char *dst = f->px + (size_t)y * (size_t)fmt.cropW * 4;
                        for (int x = 0; x < fmt.cropW; x++) {   // BGRX -> RGBA
                            dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255;
                            dst += 4; src += 4;
                        }
                    }
                    f->w = fmt.cropW;
                    f->h = fmt.cropH;
                    f->pts = pts;
                    pushed = true;
                }
            }
            IMFMediaBuffer_Unlock(buf);
        }
        if (buf) IMFMediaBuffer_Release(buf);
        IMFSample_Release(s);
        if (pushed) {
            plat_mutex_lock(v->mu);
            if (myGen == v->seekGen && !v->quit) v->qCount++;
            plat_cond_broadcast(v->cv);
            plat_mutex_unlock(v->mu);
        }
    }
    if (r) IMFSourceReader_Release(r);
    if (SUCCEEDED(coHr)) CoUninitialize();
    video_unref(v);
    return 0;
}

// ---- audio ----------------------------------------------------------------
static DWORD WINAPI audio_thread(LPVOID arg) {
    Video *v = (Video *)arg;
    HRESULT coHr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMFSourceReader *r = NULL;
    HWAVEOUT wo = NULL;
    UINT32 rate = 0, srcCh = 0, bits = 0;
    HRESULT hr = create_reader(v->wpath, false, &r);
    if (SUCCEEDED(hr)) {
        IMFSourceReader_SetStreamSelection(r, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        hr = IMFSourceReader_SetStreamSelection(r, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    }
    if (SUCCEEDED(hr)) {
        for (int attempt = 0; attempt < 2; attempt++) {
            IMFMediaType *mt = NULL;
            hr = M.createMediaType(&mt);
            if (FAILED(hr)) break;
            IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
            IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
            IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            if (attempt == 0) IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_NUM_CHANNELS, 2);
            hr = IMFSourceReader_SetCurrentMediaType(r, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, mt);
            IMFMediaType_Release(mt);
            if (SUCCEEDED(hr)) break;
        }
    }
    if (SUCCEEDED(hr)) {
        IMFMediaType *cur = NULL;
        hr = IMFSourceReader_GetCurrentMediaType(r, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &cur);
        if (SUCCEEDED(hr)) {
            IMFMediaType_GetUINT32(cur, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
            IMFMediaType_GetUINT32(cur, &MF_MT_AUDIO_NUM_CHANNELS, &srcCh);
            IMFMediaType_GetUINT32(cur, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
            IMFMediaType_Release(cur);
            if (rate == 0 || srcCh == 0 || bits != 16) hr = MF_E_INVALIDMEDIATYPE;
        }
    }
    UINT32 outCh = srcCh > 2 ? 2 : srcCh;
    if (SUCCEEDED(hr)) {
        WAVEFORMATEX wf;
        memset(&wf, 0, sizeof(wf));
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = (WORD)outCh;
        wf.nSamplesPerSec = rate;
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = (WORD)(outCh * 2);
        wf.nAvgBytesPerSec = rate * wf.nBlockAlign;
        if (waveOutOpen(&wo, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { wo = NULL; hr = E_FAIL; }
    }
    double duration = SUCCEEDED(hr) ? reader_duration(r) : 0;

    plat_mutex_lock(v->mu);
    v->aInit = SUCCEEDED(hr) ? 1 : -1;
    if (duration > v->duration) v->duration = duration;
    plat_cond_broadcast(v->cv);
    plat_mutex_unlock(v->mu);

    WAVEHDR *hdrs[AUDIO_MAX_HDRS];
    int hdrCount = 0;
    int myGen = 0;
    bool devPaused = false;
    float appliedVol = -1;
    double base = 0, trimUntil = -1;
    uint64_t written = 0;   // frames written since the last reset
    bool eos = false;

    while (SUCCEEDED(hr)) {
        plat_mutex_lock(v->mu);
        if (v->quit) { plat_mutex_unlock(v->mu); break; }
        if (v->seekGen != myGen) {
            myGen = v->seekGen;
            double target = v->seekTarget;
            plat_mutex_unlock(v->mu);
            waveOutReset(wo);
            for (int i = 0; i < hdrCount; i++) { waveOutUnprepareHeader(wo, hdrs[i], sizeof(WAVEHDR)); free(hdrs[i]); }
            hdrCount = 0;
            seek_reader(r, target);
            base = target;
            trimUntil = target;
            written = 0;
            eos = false;
            devPaused = !devPaused;   // force re-applying the pause state below
            plat_mutex_lock(v->mu);
            v->aGen = myGen;
            v->aStarted = v->aEos = v->aDrained = false;
            v->aClock = target;
            v->aClockAt = plat_time_ms();
            plat_mutex_unlock(v->mu);
            continue;
        }
        bool wantPause = v->paused || v->ended;
        float vol = v->muted ? 0.0f : v->volume;
        plat_mutex_unlock(v->mu);

        if (wantPause != devPaused) {
            if (wantPause) waveOutPause(wo); else waveOutRestart(wo);
            devPaused = wantPause;
        }
        if (vol != appliedVol) {
            DWORD lv = (DWORD)(vol * 65535.0f);
            waveOutSetVolume(wo, lv | (lv << 16));
            appliedVol = vol;
        }
        // recycle finished buffers
        for (int i = 0; i < hdrCount;) {
            if (hdrs[i]->dwFlags & WHDR_DONE) {
                waveOutUnprepareHeader(wo, hdrs[i], sizeof(WAVEHDR));
                free(hdrs[i]);
                hdrs[i] = hdrs[--hdrCount];
            } else {
                i++;
            }
        }
        MMTIME mm;
        memset(&mm, 0, sizeof(mm));
        mm.wType = TIME_SAMPLES;
        double played = 0;
        if (waveOutGetPosition(wo, &mm, sizeof(mm)) == MMSYSERR_NOERROR) {
            if (mm.wType == TIME_SAMPLES) played = (double)mm.u.sample / rate;
            else if (mm.wType == TIME_BYTES) played = (double)mm.u.cb / (rate * outCh * 2);
        }
        plat_mutex_lock(v->mu);
        if (myGen == v->seekGen) {
            v->aClock = base + played;
            v->aClockAt = plat_time_ms();
            v->aDrained = eos && hdrCount == 0;
        }
        plat_mutex_unlock(v->mu);

        double ahead = (double)written / rate - played;
        if (eos || hdrCount >= AUDIO_MAX_HDRS || ahead > 0.5) { plat_sleep_ms(5); continue; }

        DWORD stream = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample *s = NULL;
        HRESULT rh = IMFSourceReader_ReadSample(r, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &stream, &flags, &ts, &s);
        if (FAILED(rh) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) {
            if (s) IMFSample_Release(s);
            eos = true;
            plat_mutex_lock(v->mu);
            if (myGen == v->seekGen) v->aEos = true;
            plat_mutex_unlock(v->mu);
            continue;
        }
        if (!s) continue;
        IMFMediaBuffer *buf = NULL;
        BYTE *data = NULL;
        DWORD maxLen = 0, len = 0;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(s, &buf)) && SUCCEEDED(IMFMediaBuffer_Lock(buf, &data, &maxLen, &len))) {
            const int16_t *src = (const int16_t *)data;
            size_t frames = len / (srcCh * 2);
            size_t skip = 0;
            double pts = (double)ts / 1e7;
            if (trimUntil >= 0) {
                if (pts < trimUntil) skip = (size_t)((trimUntil - pts) * rate);
                if (skip >= frames) skip = frames;
                else {
                    if (written == 0 && pts > trimUntil) base = pts;   // gap after the seek point
                    trimUntil = -1;
                }
            }
            size_t n = frames - skip;
            if (n > 0) {
                WAVEHDR *h = (WAVEHDR *)malloc(sizeof(WAVEHDR) + n * outCh * 2);
                if (h) {
                    memset(h, 0, sizeof(*h));
                    int16_t *dst = (int16_t *)(h + 1);
                    for (size_t i = 0; i < n; i++) {
                        const int16_t *in = src + (skip + i) * srcCh;
                        if (srcCh <= 2) {
                            for (UINT32 c = 0; c < outCh; c++) dst[i * outCh + c] = in[c];
                        } else {   // simple 5.1/7.1 -> stereo downmix (FL FR C ...)
                            int l = in[0] + (in[2] * 7) / 10, rr = in[1] + (in[2] * 7) / 10;
                            dst[i * 2] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
                            dst[i * 2 + 1] = (int16_t)(rr > 32767 ? 32767 : rr < -32768 ? -32768 : rr);
                        }
                    }
                    h->lpData = (LPSTR)dst;
                    h->dwBufferLength = (DWORD)(n * outCh * 2);
                    if (waveOutPrepareHeader(wo, h, sizeof(WAVEHDR)) == MMSYSERR_NOERROR && waveOutWrite(wo, h, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                        hdrs[hdrCount++] = h;
                        written += n;
                        plat_mutex_lock(v->mu);
                        if (myGen == v->seekGen && !v->aStarted) { v->aStarted = true; v->aClock = base; v->aClockAt = plat_time_ms(); }
                        plat_mutex_unlock(v->mu);
                    } else {
                        free(h);
                    }
                }
            }
            IMFMediaBuffer_Unlock(buf);
        }
        if (buf) IMFMediaBuffer_Release(buf);
        IMFSample_Release(s);
    }
    if (wo) {
        waveOutReset(wo);
        for (int i = 0; i < hdrCount; i++) { waveOutUnprepareHeader(wo, hdrs[i], sizeof(WAVEHDR)); free(hdrs[i]); }
        waveOutClose(wo);
    }
    if (r) IMFSourceReader_Release(r);
    if (SUCCEEDED(coHr)) CoUninitialize();
    video_unref(v);
    return 0;
}

// ---------------------------------------------------------------------------
static const char *hr_message(HRESULT hr) {
    switch ((unsigned long)hr) {
    case 0xC00D36C4UL: return "This file type is not supported by Windows";                       // MF_E_UNSUPPORTED_BYTESTREAM_TYPE
    case 0xC00D36B4UL:                                                                              // MF_E_INVALIDMEDIATYPE
    case 0xC00D5212UL: return "No decoder for this format is installed (HEVC/H.265 videos need the HEVC Video Extensions from the Microsoft Store)"; // MF_E_TOPO_CODEC_NOT_FOUND
    case 0x80070002UL: return "The file could not be found";
    default: return NULL;
    }
}

Video *video_open(const char *path, bool autoplay, char *err, size_t errCap) {
    if (!load_mf()) { if (err) str_copy(err, errCap, M.why); return NULL; }
    Video *v = (Video *)calloc(1, sizeof(Video));
    if (!v) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    v->wpath = (wchar_t *)calloc((size_t)(n > 0 ? n : 1), sizeof(wchar_t));
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, path, -1, v->wpath, n);
    v->mu = plat_mutex_create();
    v->cv = plat_cond_create();
    v->refs = 3;
    v->paused = !autoplay;
    v->volume = 1.0f;
    v->wallAt = plat_time_ms();
    v->waitSince = v->wallAt;
    v->needFrame = true;

    HANDLE th[2] = { CreateThread(NULL, 0, video_thread, v, 0, NULL), CreateThread(NULL, 0, audio_thread, v, 0, NULL) };
    for (int i = 0; i < 2; i++) {
        if (th[i]) CloseHandle(th[i]);
        else {   // thread didn't start: drop its reference and mark the stream as absent
            plat_mutex_lock(v->mu);
            v->refs--;
            if (i == 0) v->vInit = -1; else v->aInit = -1;
            plat_mutex_unlock(v->mu);
        }
    }
    // wait (bounded) until both readers have opened the file
    uint64_t start = plat_time_ms();
    plat_mutex_lock(v->mu);
    while ((v->vInit == 0 || v->aInit == 0) && plat_time_ms() - start < 8000) plat_cond_wait(v->cv, v->mu, 50);
    bool failed = v->vInit < 0 && v->aInit < 0;
    HRESULT vhr = v->vHr;
    plat_mutex_unlock(v->mu);
    if (failed) {
        if (err) {
            const char *m = hr_message(vhr);
            if (m) str_copy(err, errCap, m);
            else snprintf(err, errCap, "Windows could not open this file (error 0x%08lX)", (unsigned long)vhr);
        }
        video_close(v);
        return NULL;
    }
    return v;
}

void video_close(Video *v) {
    if (!v) return;
    plat_mutex_lock(v->mu);
    v->quit = true;
    plat_cond_broadcast(v->cv);
    plat_mutex_unlock(v->mu);
    video_unref(v);   // threads free the object when they exit
}

// Playback clock in seconds (call with the lock held).
static double clock_locked(Video *v) {
    uint64_t now = plat_time_ms();
    double t;
    bool audioLive = v->aInit == 1 && !v->aDrained && !v->ended;
    if (audioLive && v->aGen == v->seekGen && v->aStarted) {
        t = v->aClock;
        if (!v->paused) {
            double extra = (double)(now - v->aClockAt) / 1000.0;
            t += extra > 0.1 ? 0.1 : extra;
        }
        v->wallBase = t;
        v->wallAt = now;
        v->waitSince = now;
    } else if (!audioLive && v->vInit == 1 && !v->gotFrame) {
        t = v->wallBase;   // nothing on screen yet: start the clock with the first frame
        v->wallAt = now;
    } else if (audioLive && now - v->waitSince < 750) {
        t = v->wallBase;   // waiting for the audio device to start: hold the clock
        v->wallAt = now;
    } else {
        t = v->wallBase + (v->paused || v->ended ? 0.0 : (double)(now - v->wallAt) / 1000.0);
        v->wallBase = t;
        v->wallAt = now;
    }
    if (v->duration > 0 && t > v->duration) t = v->duration;
    return t;
}

bool video_update(Video *v, const unsigned char **rgba, int *width, int *height) {
    if (!v) return false;
    bool fresh = false;
    plat_mutex_lock(v->mu);
    double clock = clock_locked(v);
    while (v->qCount > 0 && (v->q[v->qHead].pts <= clock + 0.008 || v->needFrame)) {
        VFrame tmp = v->cur;
        v->cur = v->q[v->qHead];
        v->q[v->qHead] = tmp;
        v->qHead = (v->qHead + 1) % VQ;
        v->qCount--;
        v->needFrame = false;
        fresh = true;
    }
    if (fresh) { v->gotFrame = true; plat_cond_broadcast(v->cv); }
    v->lastPos = fresh ? v->cur.pts : clock;
    if (v->lastPos < 0) v->lastPos = 0;
    bool videoDone = v->vInit != 1 || (v->vEos && v->qCount == 0 && v->vGen == v->seekGen);
    bool audioDone = v->aInit != 1 || (v->aDrained && v->aGen == v->seekGen);
    if (!v->ended && videoDone && audioDone && (v->gotFrame || v->aInit == 1)) {
        v->ended = true;
        if (v->duration > 0) v->lastPos = v->duration;
    }
    plat_mutex_unlock(v->mu);
    if (fresh && rgba) { *rgba = v->cur.px; *width = v->cur.w; *height = v->cur.h; }
    return fresh;
}

VideoState video_state(Video *v) {
    if (!v) return VIDEO_ERROR;
    plat_mutex_lock(v->mu);
    VideoState s;
    if (v->err[0] && !v->gotFrame && v->aInit != 1) s = VIDEO_ERROR;
    else if (v->ended) s = VIDEO_ENDED;
    else if (!v->gotFrame && v->vInit != -1) s = VIDEO_LOADING;
    else s = v->paused ? VIDEO_PAUSED : VIDEO_PLAYING;
    plat_mutex_unlock(v->mu);
    return s;
}

const char *video_error(Video *v) { return v ? v->err : ""; }

bool video_has_video(Video *v) {
    if (!v) return false;
    plat_mutex_lock(v->mu);
    bool r = v->vInit != -1;
    plat_mutex_unlock(v->mu);
    return r;
}

static void seek_locked(Video *v, double t, bool accurate) {
    if (t < 0) t = 0;
    if (v->duration > 0 && t > v->duration) t = v->duration;
    v->seekGen++;
    v->seekTarget = t;
    v->seekAccurate = accurate;
    v->qCount = 0;
    v->vEos = false;
    v->ended = false;
    v->needFrame = true;
    v->wallBase = t;
    v->wallAt = plat_time_ms();
    v->waitSince = v->wallAt;
    v->lastPos = t;
    plat_cond_broadcast(v->cv);
}

void video_play(Video *v) {
    if (!v) return;
    plat_mutex_lock(v->mu);
    if (v->ended) seek_locked(v, 0, false);
    v->paused = false;
    v->wallAt = plat_time_ms();
    plat_mutex_unlock(v->mu);
}

void video_pause(Video *v) {
    if (!v) return;
    plat_mutex_lock(v->mu);
    clock_locked(v);
    v->paused = true;
    plat_mutex_unlock(v->mu);
}

double video_position(Video *v) {
    if (!v) return 0;
    plat_mutex_lock(v->mu);
    double p = v->lastPos;
    plat_mutex_unlock(v->mu);
    return p;
}

double video_duration(Video *v) {
    if (!v) return 0;
    plat_mutex_lock(v->mu);
    double d = v->duration;
    plat_mutex_unlock(v->mu);
    return d;
}

void video_seek(Video *v, double seconds, bool accurate) {
    if (!v) return;
    plat_mutex_lock(v->mu);
    seek_locked(v, seconds, accurate);
    plat_mutex_unlock(v->mu);
}

void video_set_volume(Video *v, float volume, bool muted) {
    if (!v) return;
    plat_mutex_lock(v->mu);
    v->volume = volume;
    v->muted = muted;
    plat_mutex_unlock(v->mu);
}

#endif
