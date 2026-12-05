// Decodes tests/fixtures/mirror-360x640.h264pk with the platform decoder
// (h264dec.h) and checks the converted pixels. Exit code 77 = skipped (no decoder).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "h264dec.h"
#include "yuv.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static unsigned rd32(const unsigned char *p) { return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3]; }

static int near(const unsigned char *px, int r, int g, int b) {
    return abs(px[0] - r) < 40 && abs(px[1] - g) < 40 && abs(px[2] - b) < 40 && px[3] == 255;
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "tests/fixtures/mirror-360x640.h264pk";
    char why[256];
    if (!h264dec_available(why, sizeof(why))) { printf("SKIP: no H.264 decoder (%s)\n", why); return 77; }
    printf("decoder: %s\n", h264dec_backend());
    FILE *f = fopen(path, "rb");
    if (!f) { printf("cannot open %s\n", path); return 1; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc((size_t)size);
    if (fread(buf, 1, (size_t)size, f) != (size_t)size) return 1;
    fclose(f);
    if (size < 16 || memcmp(buf, "AH264PK1", 8)) { printf("bad fixture\n"); return 1; }
    int W = (int)rd32(buf + 8), H = (int)rd32(buf + 12);

    char err[256];
    H264Dec *d = h264dec_create(err, sizeof(err));
    if (!d) { printf("FAIL: h264dec_create: %s\n", err); return 1; }
    unsigned char *rgba = malloc((size_t)W * H * 4);
    unsigned char *pkt = malloc((size_t)size);
    size_t configLen = 0;
    int frame = 0, pictures = 0;
    long pos = 16;
    while (pos + 5 <= size) {
        int flags = buf[pos];
        size_t len = rd32(buf + pos + 1);
        const unsigned char *data = buf + pos + 5;
        pos += 5 + (long)len;
        if (flags & 1) { memcpy(pkt, data, len); configLen = len; continue; }   // prepend to the next packet
        memcpy(pkt + configLen, data, len);
        DecFrame fr;
        int r = h264dec_decode(d, pkt, configLen + len, frame * 33333, &fr);
        configLen = 0;
        CHECK(r >= 0, "decode error at frame %d", frame);
        if (r == 1) {
            CHECK(fr.width == W && fr.height == H, "picture %dx%d, want %dx%d", fr.width, fr.height, W, H);
            if (fr.width == W && fr.height == H) {
                YuvMatrix m = yuv_default_matrix(W, H);
                if (fr.fmt == DEC_FMT_NV12)
                    yuv_nv12_to_rgba(fr.data[0], fr.stride[0], fr.data[1], fr.stride[1], W, H, rgba, W * 4, m, fr.fullRange);
                else
                    yuv_i420_to_rgba(fr.data[0], fr.stride[0], fr.data[1], fr.stride[1], fr.data[2], fr.stride[2], W, H, rgba, W * 4, m, fr.fullRange);
                // the decoder runs with low delay, so picture n belongs to packet n
                int seg = pictures / 20;
                static const int col[3][3] = { { 220, 30, 30 }, { 30, 200, 60 }, { 40, 60, 230 } };
                if (pictures % 20 == 10) {
                    const unsigned char *bg = rgba + ((size_t)300 * W + 180) * 4;
                    const unsigned char *bar = rgba + ((size_t)70 * W + 180) * 4;
                    const unsigned char *edge = rgba + ((size_t)(H - 1) * W + (W - 1)) * 4;   // last pixel (cropping)
                    int x = 20 + (pictures * 5) % (W - 100) + 30;
                    const unsigned char *box = rgba + ((size_t)(H - 90) * W + x) * 4;
                    CHECK(near(bg, col[seg][0], col[seg][1], col[seg][2]), "picture %d background %d,%d,%d", pictures, bg[0], bg[1], bg[2]);
                    CHECK(near(bar, 255, 255, 255), "picture %d bar %d,%d,%d", pictures, bar[0], bar[1], bar[2]);
                    CHECK(near(box, 0, 0, 0), "picture %d box %d,%d,%d", pictures, box[0], box[1], box[2]);
                    CHECK(near(edge, col[seg][0], col[seg][1], col[seg][2]), "picture %d corner %d,%d,%d", pictures, edge[0], edge[1], edge[2]);
                }
            }
            pictures++;
        }
        frame++;
    }
    CHECK(frame == 60, "frames %d", frame);
    CHECK(pictures >= 58, "only %d pictures decoded from %d packets", pictures, frame);
    h264dec_destroy(d);
    free(buf); free(rgba); free(pkt);
    printf("%d packets, %d pictures, %d failures\n", frame, pictures, failures);
    return failures ? 1 : 0;
}
