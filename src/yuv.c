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

static inline uint8_t clamp8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

static inline void put_px(uint8_t *d, int yy, int r0, int g0, int b0) {
    d[0] = clamp8((yy + r0) >> 16);
    d[1] = clamp8((yy + g0) >> 16);
    d[2] = clamp8((yy + b0) >> 16);
    d[3] = 255;
}

// One chroma row covers two luma rows. uStep is 1 for planar, 2 for NV12.
static void convert(const uint8_t *yP, int ys, const uint8_t *uP, int us, const uint8_t *vP, int vs, int uStep,
                    int w, int h, uint8_t *dst, int ds, Coef c) {
    for (int row = 0; row < h; row += 2) {
        const uint8_t *y0 = yP + (long)row * ys;
        const uint8_t *y1 = row + 1 < h ? y0 + ys : y0;
        const uint8_t *u = uP + (long)(row / 2) * us;
        const uint8_t *v = vP + (long)(row / 2) * vs;
        uint8_t *d0 = dst + (long)row * ds;
        uint8_t *d1 = row + 1 < h ? d0 + ds : 0;
        for (int x = 0; x < w; x += 2) {
            int U = u[(x / 2) * uStep] - 128, V = v[(x / 2) * uStep] - 128;
            int r0 = c.rv * V, g0 = -c.gu * U - c.gv * V, b0 = c.bu * U;
            r0 += 32768; g0 += 32768; b0 += 32768;   // rounding
            int a = c.y * (y0[x] - c.yoff);
            put_px(d0 + x * 4, a, r0, g0, b0);
            if (x + 1 < w) put_px(d0 + x * 4 + 4, c.y * (y0[x + 1] - c.yoff), r0, g0, b0);
            if (d1) {
                put_px(d1 + x * 4, c.y * (y1[x] - c.yoff), r0, g0, b0);
                if (x + 1 < w) put_px(d1 + x * 4 + 4, c.y * (y1[x + 1] - c.yoff), r0, g0, b0);
            }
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
