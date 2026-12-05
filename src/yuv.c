// ADBuddy - YUV 4:2:0 to RGBA conversion (fixed point, 16 fractional bits)
#include "yuv.h"

YuvMatrix yuv_default_matrix(int w, int h) {
    if ((w <= 720 && h <= 576) || (h <= 720 && w <= 576)) return YUV_BT601;
    return YUV_BT709;
}

typedef struct Coef { int y, rv, gu, gv, bu, yoff; } Coef;

static Coef coef_for(YuvMatrix m, bool full) {
    // R = Y' + rv*V'   G = Y' - gu*U' - gv*V'   B = Y' + bu*U'   (U' = U-128, V' = V-128)
    // limited range scales Y by 255/219 and chroma by 255/224
    Coef c;
    double kr = m == YUV_BT709 ? 0.2126 : 0.299, kb = m == YUV_BT709 ? 0.0722 : 0.114, kg = 1.0 - kr - kb;
    double ys = full ? 1.0 : 255.0 / 219.0, cs = full ? 1.0 : 255.0 / 224.0;
    c.y = (int)(ys * 65536.0 + 0.5);
    c.rv = (int)(2.0 * (1.0 - kr) * cs * 65536.0 + 0.5);
    c.bu = (int)(2.0 * (1.0 - kb) * cs * 65536.0 + 0.5);
    c.gu = (int)(2.0 * (1.0 - kb) * kb / kg * cs * 65536.0 + 0.5);
    c.gv = (int)(2.0 * (1.0 - kr) * kr / kg * cs * 65536.0 + 0.5);
    c.yoff = full ? 0 : 16;
    return c;
}

// Written for the auto-vectoriser (SSE2/AVX2/NEON at -O2/-O3): per chroma row
// the colour offsets are expanded once to full width, then every luma row is a
// plain element-wise loop that stores packed RGBA words (little endian).
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#error "yuv.c assumes a little-endian CPU"
#endif

#define ROW_CHUNK 2048   // pixels per pass; keeps the offset rows on the stack

static inline int32_t clamp255(int32_t v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static void luma_row(const uint8_t *y, int n, const int32_t *ro, const int32_t *go, const int32_t *bo, Coef c, uint32_t *dst) {
    const int32_t cy = c.y, yoff = c.yoff;
    for (int x = 0; x < n; x++) {
        int32_t yy = cy * ((int32_t)y[x] - yoff);
        uint32_t r = (uint32_t)clamp255((yy + ro[x]) >> 16);
        uint32_t g = (uint32_t)clamp255((yy + go[x]) >> 16);
        uint32_t b = (uint32_t)clamp255((yy + bo[x]) >> 16);
        dst[x] = r | (g << 8) | (b << 16) | 0xff000000u;
    }
}

// One chroma row covers two luma rows. uStep is 1 for planar, 2 for NV12.
static void convert(const uint8_t *yP, int ys, const uint8_t *uP, int us, const uint8_t *vP, int vs, int uStep,
                    int w, int h, uint8_t *dst, int ds, Coef c) {
    int32_t ro[ROW_CHUNK + 1], go[ROW_CHUNK + 1], bo[ROW_CHUNK + 1];   // +1: an odd width writes one past n
    for (int row = 0; row < h; row += 2) {
        const uint8_t *y0 = yP + (long)row * ys;
        const uint8_t *u = uP + (long)(row / 2) * us;
        const uint8_t *v = vP + (long)(row / 2) * vs;
        uint8_t *d0 = dst + (long)row * ds;
        for (int x0 = 0; x0 < w; x0 += ROW_CHUNK) {
            int n = w - x0 < ROW_CHUNK ? w - x0 : ROW_CHUNK;
            // x0 is even (ROW_CHUNK is), so chroma sample k covers pixels 2k and 2k+1
            const uint8_t *uc = u + (x0 >> 1) * uStep, *vc = v + (x0 >> 1) * uStep;
            int pairs = (n + 1) >> 1;
            for (int k = 0; k < pairs; k++) {
                int32_t U = (int32_t)uc[k * uStep] - 128, V = (int32_t)vc[k * uStep] - 128;
                int32_t r = c.rv * V + 32768, g = -c.gu * U - c.gv * V + 32768, b = c.bu * U + 32768;   // + rounding
                ro[2 * k] = ro[2 * k + 1] = r;
                go[2 * k] = go[2 * k + 1] = g;
                bo[2 * k] = bo[2 * k + 1] = b;
            }
            luma_row(y0 + x0, n, ro, go, bo, c, (uint32_t *)(void *)(d0 + (long)x0 * 4));
            if (row + 1 < h) luma_row(y0 + ys + x0, n, ro, go, bo, c, (uint32_t *)(void *)(d0 + ds + (long)x0 * 4));
        }
    }
}

void yuv_i420_to_rgba(const uint8_t *y, int yStride, const uint8_t *u, int uStride, const uint8_t *v, int vStride,
                      int width, int height, uint8_t *dst, int dstStride, YuvMatrix m, bool fullRange) {
    convert(y, yStride, u, uStride, v, vStride, 1, width, height, dst, dstStride, coef_for(m, fullRange));
}

void yuv_nv12_to_rgba(const uint8_t *y, int yStride, const uint8_t *uv, int uvStride,
                      int width, int height, uint8_t *dst, int dstStride, YuvMatrix m, bool fullRange) {
    convert(y, yStride, uv, uvStride, uv + 1, uvStride, 2, width, height, dst, dstStride, coef_for(m, fullRange));
}
