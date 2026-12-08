/*
 * A plain C face for Pillow's image code, so C++ never includes Imaging.h (which is C only).
 */
#ifndef FPK_PIL_BRIDGE_H
#define FPK_PIL_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ImagingMemoryInstance *PilHandle;

enum {
    PIL_MODE_L = 1,
    PIL_MODE_RGB = 2,
    PIL_MODE_CMYK = 3,
};

PilHandle pil_new(int mode, int width, int height);
void pil_delete(PilHandle im);
PilHandle pil_copy(PilHandle im);
PilHandle pil_crop(PilHandle im, int left, int top, int right, int bottom);
/* ImagingResample: filter is Pillow's Resampling value; box is float32, as _imaging.c passes it. */
PilHandle pil_resample(PilHandle im, int width, int height, int filter, const float box[4]);
/* ImagingReduce: box is (left, top, width, height). */
PilHandle pil_reduce(PilHandle im, int xscale, int yscale, const int box[4]);

int pil_mode(PilHandle im);
int pil_width(PilHandle im);
int pil_height(PilHandle im);
int pil_pixelsize(PilHandle im);
uint8_t *pil_row(PilHandle im, int y);

#ifdef __cplusplus
}
#endif

#endif
