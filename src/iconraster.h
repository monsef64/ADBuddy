// ADBuddy - analytic anti-aliased rasterizer for the vector icons.
//
// Icons used to be drawn with raylib shapes straight onto the screen. Their edges then
// depended on the driver's MSAA (missing on some GPUs/VMs: jagged) and on where the
// icon landed (fractional positions and 1.4 px strokes: blurry). Instead each icon is
// now rasterized once per size and colour on the CPU with exact coverage (signed
// distance -> 1 px ramp, like a browser draws SVG) and drawn 1:1 from a small atlas.
#ifndef ADBUDDY_ICONRASTER_H
#define ADBUDDY_ICONRASTER_H

#include <stdint.h>

typedef struct IcColor { float r, g, b, a; } IcColor;   // straight alpha, 0..1

typedef struct IconCanvas {
    int    w, h;
    float *px;     // premultiplied RGBA, w*h*4
    int    cap;    // allocated floats
} IconCanvas;

// Clears (and grows) the canvas. Returns 0 when out of memory.
int  ic_begin(IconCanvas *c, int w, int h);
void ic_free(IconCanvas *c);

// All coordinates are in pixels; pixel (i, j) covers [i, i+1) x [j, j+1).
// Shapes are composited with "over" in drawing order.
void ic_capsule(IconCanvas *c, float x1, float y1, float x2, float y2, float width, IcColor col);   // line, round caps
void ic_circle(IconCanvas *c, float cx, float cy, float r, IcColor col);
// Ring (or a filled sector when inner == 0) from a0 to a1 degrees; 0 = +x, angles grow
// clockwise on screen (raylib's DrawRing convention).
void ic_ring(IconCanvas *c, float cx, float cy, float inner, float outer, float a0, float a1, IcColor col);
// Disc 1 minus disc 2 (a crescent when they overlap).
void ic_crescent(IconCanvas *c, float cx1, float cy1, float r1, float cx2, float cy2, float r2, IcColor col);
void ic_triangle(IconCanvas *c, float x1, float y1, float x2, float y2, float x3, float y3, IcColor col);
void ic_rrect(IconCanvas *c, float x1, float y1, float x2, float y2, float radius, IcColor col);
// Outline of width t lying inside the rectangle (raylib 6 DrawRectangleRoundedLinesEx).
void ic_rrect_stroke(IconCanvas *c, float x1, float y1, float x2, float y2, float radius, float t, IcColor col);
void ic_bezier2(IconCanvas *c, float x1, float y1, float cx, float cy, float x2, float y2, float width, IcColor col);

// Straight-alpha RGBA8 copy of the canvas (w*h*4 bytes).
void ic_to_rgba8(const IconCanvas *c, uint8_t *out);

#endif
