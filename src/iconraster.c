// ADBuddy - analytic anti-aliased icon rasterizer (see iconraster.h)
#include "iconraster.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef IC_PI
#define IC_PI 3.14159265358979f
#endif

int ic_begin(IconCanvas *c, int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    int need = w * h * 4;
    if (need > c->cap) {
        float *p = (float *)realloc(c->px, sizeof(float) * (size_t)need);
        if (!p) return 0;
        c->px = p;
        c->cap = need;
    }
    c->w = w;
    c->h = h;
    memset(c->px, 0, sizeof(float) * (size_t)need);
    return 1;
}

void ic_free(IconCanvas *c) {
    free(c->px);
    memset(c, 0, sizeof(*c));
}

// Signed distance (negative inside) of a shape at a pixel centre.
typedef float (*SdfFn)(const void *shape, float x, float y);

// Coverage of a pixel from the signed distance at its centre: a 1 px wide linear ramp,
// so edges are as sharp as possible while staying smooth.
static float coverage(float d) {
    float a = 0.5f - d;
    return a <= 0 ? 0 : a >= 1 ? 1 : a;
}

static void fill(IconCanvas *c, float bx0, float by0, float bx1, float by1, SdfFn sdf, const void *shape, IcColor col) {
    if (col.a <= 0) return;
    int x0 = (int)floorf(bx0) - 1, y0 = (int)floorf(by0) - 1, x1 = (int)ceilf(bx1) + 1, y1 = (int)ceilf(by1) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    for (int y = y0; y < y1; y++) {
        float *row = c->px + (size_t)y * (size_t)c->w * 4;
        for (int x = x0; x < x1; x++) {
            float a = coverage(sdf(shape, (float)x + 0.5f, (float)y + 0.5f)) * col.a;
            if (a <= 0) continue;
            float *p = row + x * 4, k = 1.0f - a;
            p[0] = col.r * a + p[0] * k;
            p[1] = col.g * a + p[1] * k;
            p[2] = col.b * a + p[2] * k;
            p[3] = a + p[3] * k;
        }
    }
}

// --- segment (capsule) -------------------------------------------------------
typedef struct { float ax, ay, bx, by, r; } Seg;

static float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    float t = l2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float qx = ax + dx * t - px, qy = ay + dy * t - py;
    return sqrtf(qx * qx + qy * qy);
}

static float sdf_seg(const void *s, float x, float y) {
    const Seg *g = (const Seg *)s;
    return seg_dist(x, y, g->ax, g->ay, g->bx, g->by) - g->r;
}

void ic_capsule(IconCanvas *c, float x1, float y1, float x2, float y2, float width, IcColor col) {
    Seg g = { x1, y1, x2, y2, width * 0.5f };
    fill(c, fminf(x1, x2) - g.r, fminf(y1, y2) - g.r, fmaxf(x1, x2) + g.r, fmaxf(y1, y2) + g.r, sdf_seg, &g, col);
}

// --- circle -----------------------------------------------------------------
typedef struct { float cx, cy, r; } Circ;

static float sdf_circle(const void *s, float x, float y) {
    const Circ *k = (const Circ *)s;
    float dx = x - k->cx, dy = y - k->cy;
    return sqrtf(dx * dx + dy * dy) - k->r;
}

void ic_circle(IconCanvas *c, float cx, float cy, float r, IcColor col) {
    Circ k = { cx, cy, r };
    fill(c, cx - r, cy - r, cx + r, cy + r, sdf_circle, &k, col);
}

typedef struct { float x1, y1, r1, x2, y2, r2; } Cres;

static float sdf_crescent(const void *s, float x, float y) {
    const Cres *k = (const Cres *)s;
    float d1 = sqrtf((x - k->x1) * (x - k->x1) + (y - k->y1) * (y - k->y1)) - k->r1;
    float d2 = sqrtf((x - k->x2) * (x - k->x2) + (y - k->y2) * (y - k->y2)) - k->r2;
    return fmaxf(d1, -d2);
}

void ic_crescent(IconCanvas *c, float cx1, float cy1, float r1, float cx2, float cy2, float r2, IcColor col) {
    Cres k = { cx1, cy1, r1, cx2, cy2, r2 };
    fill(c, cx1 - r1, cy1 - r1, cx1 + r1, cy1 + r1, sdf_crescent, &k, col);
}

// --- ring / sector ----------------------------------------------------------
typedef struct { float cx, cy, mid, half; int partial, wide; float n0x, n0y, n1x, n1y; } Ring;

static float sdf_ring(const void *s, float x, float y) {
    const Ring *g = (const Ring *)s;
    float dx = x - g->cx, dy = y - g->cy;
    float d = fabsf(sqrtf(dx * dx + dy * dy) - g->mid) - g->half;
    if (g->partial) {
        // the wedge between the two angles is the intersection (span <= 180) or the
        // union (span > 180) of two half planes through the centre
        float h0 = dx * g->n0x + dy * g->n0y, h1 = dx * g->n1x + dy * g->n1y;
        float w = g->wide ? fminf(h0, h1) : fmaxf(h0, h1);
        d = fmaxf(d, w);
    }
    return d;
}

void ic_ring(IconCanvas *c, float cx, float cy, float inner, float outer, float a0, float a1, IcColor col) {
    if (outer < inner) { float t = outer; outer = inner; inner = t; }
    if (inner < 0) inner = 0;
    if (outer <= 0 || a0 == a1) return;
    if (a1 < a0) { float t = a0; a0 = a1; a1 = t; }
    Ring g = { cx, cy, (inner + outer) * 0.5f, (outer - inner) * 0.5f, 0, 0, 0, 0, 0, 0 };
    float span = a1 - a0;
    if (span < 360.0f) {
        float r0 = a0 * IC_PI / 180.0f, r1 = a1 * IC_PI / 180.0f;
        g.partial = 1;
        g.wide = span > 180.0f;
        // outward normals of the start and end edges (inside lies towards growing / shrinking angle)
        g.n0x = sinf(r0); g.n0y = -cosf(r0);
        g.n1x = -sinf(r1); g.n1y = cosf(r1);
    }
    fill(c, cx - outer, cy - outer, cx + outer, cy + outer, sdf_ring, &g, col);
}

// --- triangle ---------------------------------------------------------------
typedef struct { float x[3], y[3]; } Tri;

static float sdf_tri(const void *s, float px, float py) {
    const Tri *t = (const Tri *)s;
    float d = 1e9f;
    int pos = 0, neg = 0;
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        float e = seg_dist(px, py, t->x[i], t->y[i], t->x[j], t->y[j]);
        if (e < d) d = e;
        float cr = (t->x[j] - t->x[i]) * (py - t->y[i]) - (t->y[j] - t->y[i]) * (px - t->x[i]);
        if (cr > 0) pos++;
        else if (cr < 0) neg++;
    }
    return (pos == 0 || neg == 0) ? -d : d;   // inside when on the same side of every edge
}

void ic_triangle(IconCanvas *c, float x1, float y1, float x2, float y2, float x3, float y3, IcColor col) {
    Tri t = { { x1, x2, x3 }, { y1, y2, y3 } };
    fill(c, fminf(x1, fminf(x2, x3)), fminf(y1, fminf(y2, y3)), fmaxf(x1, fmaxf(x2, x3)), fmaxf(y1, fmaxf(y2, y3)), sdf_tri, &t, col);
}

// --- rounded rectangles -----------------------------------------------------
typedef struct { float cx, cy, hw, hh, r, t; } RBox;

static float sd_round_box(float px, float py, float cx, float cy, float hw, float hh, float r) {
    if (r > hw) r = hw;
    if (r > hh) r = hh;
    if (r < 0) r = 0;
    float qx = fabsf(px - cx) - hw + r, qy = fabsf(py - cy) - hh + r;
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - r;
}

static float sdf_rbox(const void *s, float x, float y) {
    const RBox *b = (const RBox *)s;
    return sd_round_box(x, y, b->cx, b->cy, b->hw, b->hh, b->r);
}

static float sdf_rbox_stroke(const void *s, float x, float y) {
    const RBox *b = (const RBox *)s;
    float outer = sd_round_box(x, y, b->cx, b->cy, b->hw, b->hh, b->r);
    float ihw = b->hw - b->t, ihh = b->hh - b->t;
    if (ihw <= 0 || ihh <= 0) return outer;   // solid
    float inner = sd_round_box(x, y, b->cx, b->cy, ihw, ihh, b->r - b->t);
    return fmaxf(outer, -inner);
}

void ic_rrect(IconCanvas *c, float x1, float y1, float x2, float y2, float radius, IcColor col) {
    if (x2 < x1) { float t = x1; x1 = x2; x2 = t; }
    if (y2 < y1) { float t = y1; y1 = y2; y2 = t; }
    RBox b = { (x1 + x2) * 0.5f, (y1 + y2) * 0.5f, (x2 - x1) * 0.5f, (y2 - y1) * 0.5f, radius, 0 };
    fill(c, x1, y1, x2, y2, sdf_rbox, &b, col);
}

void ic_rrect_stroke(IconCanvas *c, float x1, float y1, float x2, float y2, float radius, float t, IcColor col) {
    if (x2 < x1) { float k = x1; x1 = x2; x2 = k; }
    if (y2 < y1) { float k = y1; y1 = y2; y2 = k; }
    RBox b = { (x1 + x2) * 0.5f, (y1 + y2) * 0.5f, (x2 - x1) * 0.5f, (y2 - y1) * 0.5f, radius, t };
    fill(c, x1, y1, x2, y2, sdf_rbox_stroke, &b, col);
}

// --- quadratic bezier (as a polyline of capsules) ----------------------------
typedef struct { float x[17], y[17]; int n; float r; } Poly;

static float sdf_poly(const void *s, float x, float y) {
    const Poly *p = (const Poly *)s;
    float d = 1e9f;
    for (int i = 0; i + 1 < p->n; i++) {
        float e = seg_dist(x, y, p->x[i], p->y[i], p->x[i + 1], p->y[i + 1]);
        if (e < d) d = e;
    }
    return d - p->r;
}

void ic_bezier2(IconCanvas *c, float x1, float y1, float cx, float cy, float x2, float y2, float width, IcColor col) {
    Poly p;
    p.n = 17;
    p.r = width * 0.5f;
    float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (int i = 0; i < p.n; i++) {
        float t = (float)i / (float)(p.n - 1), u = 1.0f - t;
        p.x[i] = u * u * x1 + 2 * u * t * cx + t * t * x2;
        p.y[i] = u * u * y1 + 2 * u * t * cy + t * t * y2;
        bx0 = fminf(bx0, p.x[i]); by0 = fminf(by0, p.y[i]);
        bx1 = fmaxf(bx1, p.x[i]); by1 = fmaxf(by1, p.y[i]);
    }
    fill(c, bx0 - p.r, by0 - p.r, bx1 + p.r, by1 + p.r, sdf_poly, &p, col);
}

void ic_to_rgba8(const IconCanvas *c, uint8_t *out) {
    for (int i = 0, n = c->w * c->h; i < n; i++) {
        const float *p = c->px + i * 4;
        float a = p[3];
        if (a <= 0.0005f) { out[i * 4] = out[i * 4 + 1] = out[i * 4 + 2] = out[i * 4 + 3] = 0; continue; }
        for (int k = 0; k < 3; k++) {
            float v = p[k] / a;
            out[i * 4 + k] = (uint8_t)(v >= 1 ? 255 : v <= 0 ? 0 : v * 255.0f + 0.5f);
        }
        out[i * 4 + 3] = (uint8_t)(a >= 1 ? 255 : a * 255.0f + 0.5f);
    }
}
