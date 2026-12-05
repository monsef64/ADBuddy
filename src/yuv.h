// ADBuddy - YUV 4:2:0 to RGBA conversion for decoded video frames
#ifndef ADBUDDY_YUV_H
#define ADBUDDY_YUV_H

#include <stdint.h>
#include <stdbool.h>

typedef enum YuvMatrix { YUV_BT601, YUV_BT709 } YuvMatrix;

// Matrix Android's encoders use when the stream does not say: BT.601 for SD
// sizes, BT.709 for everything larger (MediaCodec's default colour aspects).
YuvMatrix yuv_default_matrix(int width, int height);

// Planar I420 (separate U and V planes). dst receives width*height RGBA pixels
// (alpha 255) with dstStride bytes per row. Odd sizes are handled.
void yuv_i420_to_rgba(const uint8_t *y, int yStride, const uint8_t *u, int uStride, const uint8_t *v, int vStride,
                      int width, int height, uint8_t *dst, int dstStride, YuvMatrix m, bool fullRange);
// Semi-planar NV12 (interleaved UV plane).
void yuv_nv12_to_rgba(const uint8_t *y, int yStride, const uint8_t *uv, int uvStride,
                      int width, int height, uint8_t *dst, int dstStride, YuvMatrix m, bool fullRange);

#endif
