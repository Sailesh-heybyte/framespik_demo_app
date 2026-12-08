#include "pil_bridge.h"

#include "Imaging.h"

static ModeID
to_mode(int mode) {
    switch (mode) {
        case PIL_MODE_L:
            return IMAGING_MODE_L;
        case PIL_MODE_RGB:
            return IMAGING_MODE_RGB;
        case PIL_MODE_CMYK:
            return IMAGING_MODE_CMYK;
        default:
            return IMAGING_MODE_UNKNOWN;
    }
}

PilHandle
pil_new(int mode, int width, int height) {
    return ImagingNewDirty(to_mode(mode), width, height);
}

void
pil_delete(PilHandle im) {
    ImagingDelete(im);
}

PilHandle
pil_copy(PilHandle im) {
    return ImagingCopy(im);
}

PilHandle
pil_crop(PilHandle im, int left, int top, int right, int bottom) {
    /* ImagingCrop for a region inside the picture. */
    int y;
    Imaging out = ImagingNewDirty(im->mode, right - left, bottom - top);
    if (!out) {
        return NULL;
    }
    for (y = 0; y < bottom - top; y++) {
        memcpy(
            out->image[y],
            im->image[y + top] + (size_t)left * im->pixelsize,
            (size_t)(right - left) * im->pixelsize
        );
    }
    return out;
}

PilHandle
pil_resample(PilHandle im, int width, int height, int filter, const float box[4]) {
    float copy[4] = {box[0], box[1], box[2], box[3]};
    return ImagingResample(im, width, height, filter, copy);
}

PilHandle
pil_reduce(PilHandle im, int xscale, int yscale, const int box[4]) {
    int copy[4] = {box[0], box[1], box[2], box[3]};
    return ImagingReduce(im, xscale, yscale, copy);
}

int
pil_mode(PilHandle im) {
    if (im->mode == IMAGING_MODE_L) {
        return PIL_MODE_L;
    }
    if (im->mode == IMAGING_MODE_RGB) {
        return PIL_MODE_RGB;
    }
    if (im->mode == IMAGING_MODE_CMYK) {
        return PIL_MODE_CMYK;
    }
    return 0;
}

int
pil_width(PilHandle im) {
    return im->xsize;
}

int
pil_height(PilHandle im) {
    return im->ysize;
}

int
pil_pixelsize(PilHandle im) {
    return im->pixelsize;
}

uint8_t *
pil_row(PilHandle im, int y) {
    return (uint8_t *)im->image[y];
}
