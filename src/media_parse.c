// ADBuddy - media file classification and header parsers (no raylib dependency,
// so the unit tests can use them directly)
#include "media.h"
#include "util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static bool ext_in(const char *ext, const char *const *list, int n) {
    for (int i = 0; i < n; i++) if (!strcmp(ext, list[i])) return true;
    return false;
}

MediaKind media_kind_for(const char *name) {
    char ext[16];
    path_ext_lower(name, ext, sizeof(ext));
    static const char *img[] = { ".png", ".jpg", ".jpeg", ".jpe", ".jfif", ".bmp", ".gif", ".qoi", ".tga", ".psd", ".pic", ".ppm", ".pgm", ".hdr" };
    static const char *vid[] = { ".mp4", ".m4v", ".mkv", ".webm", ".mov", ".3gp", ".3g2", ".avi", ".wmv", ".ts", ".mts", ".m2ts", ".mpg", ".mpeg", ".ogv", ".flv" };
    static const char *aud[] = { ".mp3", ".m4a", ".aac", ".ogg", ".oga", ".opus", ".flac", ".wav", ".wma", ".amr", ".3ga" };
    if (ext_in(ext, img, (int)(sizeof(img) / sizeof(img[0])))) return MEDIA_IMAGE;
    if (ext_in(ext, vid, (int)(sizeof(vid) / sizeof(vid[0])))) return MEDIA_VIDEO;
    if (ext_in(ext, aud, (int)(sizeof(aud) / sizeof(aud[0])))) return MEDIA_AUDIO;
    return MEDIA_NONE;
}

// ---------------------------------------------------------------------------
// EXIF orientation (JPEG APP1 "Exif" -> TIFF IFD0 tag 0x0112)
// ---------------------------------------------------------------------------
static unsigned rd16(const unsigned char *p, bool le) { return le ? (unsigned)(p[0] | p[1] << 8) : (unsigned)(p[0] << 8 | p[1]); }
static uint32_t rd32(const unsigned char *p, bool le) {
    return le ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
              : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

int media_jpeg_orientation(const unsigned char *d, size_t n) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 1;
    size_t pos = 2;
    while (pos + 4 <= n) {
        if (d[pos] != 0xFF) return 1;
        unsigned marker = d[pos + 1];
        if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01) { pos += 2; continue; }
        if (marker == 0xFF) { pos++; continue; }
        if (marker == 0xDA || marker == 0xD9) return 1;   // start of scan: no EXIF before image data
        size_t len = (size_t)(d[pos + 2] << 8 | d[pos + 3]);
        if (len < 2 || pos + 2 + len > n) return 1;
        const unsigned char *seg = d + pos + 4;
        size_t segLen = len - 2;
        if (marker == 0xE1 && segLen >= 14 && !memcmp(seg, "Exif\0\0", 6)) {
            const unsigned char *t = seg + 6;
            size_t tl = segLen - 6;
            bool le;
            if (t[0] == 'I' && t[1] == 'I') le = true;
            else if (t[0] == 'M' && t[1] == 'M') le = false;
            else return 1;
            if (rd16(t + 2, le) != 42) return 1;
            uint32_t ifd = rd32(t + 4, le);
            if ((size_t)ifd + 2 > tl) return 1;
            unsigned count = rd16(t + ifd, le);
            for (unsigned i = 0; i < count; i++) {
                size_t e = (size_t)ifd + 2 + (size_t)i * 12;
                if (e + 12 > tl) break;
                if (rd16(t + e, le) == 0x0112) {
                    unsigned v = rd16(t + e + 8, le);
                    return v >= 1 && v <= 8 ? (int)v : 1;
                }
            }
            return 1;
        }
        pos += 2 + len;
    }
    return 1;
}

// ---------------------------------------------------------------------------
// GIF frame delays (Graphic Control Extension per frame)
// ---------------------------------------------------------------------------
static bool gif_skip_subblocks(const unsigned char *d, size_t n, size_t *pos) {
    while (*pos < n) {
        unsigned len = d[*pos];
        (*pos)++;
        if (len == 0) return true;
        *pos += len;
    }
    return false;
}

int media_gif_delays(const unsigned char *d, size_t n, int *delays, int maxFrames) {
    if (n < 13 || memcmp(d, "GIF", 3) != 0) return 0;
    size_t pos = 13;
    if (d[10] & 0x80) pos += (size_t)3 << ((d[10] & 7) + 1);   // global colour table
    int frames = 0, pending = 100;
    while (pos < n) {
        unsigned b = d[pos++];
        if (b == 0x3B) break;   // trailer
        if (b == 0x21) {        // extension
            if (pos >= n) break;
            unsigned label = d[pos++];
            if (label == 0xF9 && pos + 5 < n && d[pos] == 4) {
                int cs = (int)(d[pos + 2] | d[pos + 3] << 8);   // 1/100 s
                pending = cs <= 1 ? 100 : cs * 10;              // browsers treat 0/1 as 100 ms
            }
            if (!gif_skip_subblocks(d, n, &pos)) break;
        } else if (b == 0x2C) { // image descriptor
            if (pos + 9 > n) break;
            unsigned flags = d[pos + 8];
            pos += 9;
            if (flags & 0x80) pos += (size_t)3 << ((flags & 7) + 1);
            pos++;              // LZW minimum code size
            if (!gif_skip_subblocks(d, n, &pos)) break;
            if (frames < maxFrames) delays[frames] = pending;
            frames++;
            pending = 100;
        } else {
            break;
        }
    }
    return frames;
}
