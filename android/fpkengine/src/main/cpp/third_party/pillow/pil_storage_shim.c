/*
 * Image storage for Pillow's Resample.c and Reduce.c, without Python.
 *
 * Replaces Pillow's Storage.c for the modes the engine uses: L (1 byte a pixel),
 * RGB (stored as 4 bytes a pixel, like Pillow), I;16 and F. Each image is one block,
 * so the resampling code sees exactly the memory layout it was written for.
 */
#include "Imaging.h"

#include <limits.h>

static void
fpk_destroy(Imaging im) {
    (void)im;
}

static Imaging
fpk_new(ModeID mode, int xsize, int ysize) {
    Imaging im;
    int y;

    if (xsize <= 0 || ysize <= 0 || xsize > (INT_MAX / 4) - 1) {
        return NULL;
    }
    im = (Imaging)calloc(1, sizeof(struct ImagingMemoryInstance));
    if (!im) {
        return NULL;
    }
    im->mode = mode;
    im->xsize = xsize;
    im->ysize = ysize;
    im->refcount = 1;
    im->type = IMAGING_TYPE_UINT8;

    if (mode == IMAGING_MODE_L) {
        im->bands = im->pixelsize = 1;
    } else if (mode == IMAGING_MODE_RGB) {
        im->bands = 3;
        im->pixelsize = 4;
    } else if (mode == IMAGING_MODE_RGBA || mode == IMAGING_MODE_RGBX || mode == IMAGING_MODE_CMYK) {
        im->bands = im->pixelsize = 4;
    } else if (mode == IMAGING_MODE_F) {
        im->bands = 1;
        im->pixelsize = 4;
        im->type = IMAGING_TYPE_FLOAT32;
    } else if (mode == IMAGING_MODE_I) {
        im->bands = 1;
        im->pixelsize = 4;
        im->type = IMAGING_TYPE_INT32;
    } else if (isModeI16(mode)) {
        im->bands = 1;
        im->pixelsize = 2;
        im->type = IMAGING_TYPE_SPECIAL;
    } else {
        free(im);
        return NULL;
    }
    im->linesize = xsize * im->pixelsize;
    im->depth = 8;

    im->image = (char **)calloc((size_t)ysize, sizeof(char *));
    im->block = (char *)malloc((size_t)im->linesize * (size_t)ysize);
    if (!im->image || !im->block) {
        free(im->image);
        free(im->block);
        free(im);
        return NULL;
    }
    for (y = 0; y < ysize; y++) {
        im->image[y] = im->block + (size_t)y * (size_t)im->linesize;
    }
    if (im->pixelsize == 1) {
        im->image8 = (UINT8 **)im->image;
    } else {
        im->image32 = (INT32 **)im->image;
    }
    im->destroy = fpk_destroy;
    return im;
}

Imaging
ImagingNewDirty(ModeID mode, int xsize, int ysize) {
    return fpk_new(mode, xsize, ysize);
}

Imaging
ImagingNew(ModeID mode, int xsize, int ysize) {
    Imaging im = fpk_new(mode, xsize, ysize);
    if (im) {
        memset(im->block, 0, (size_t)im->linesize * (size_t)ysize);
    }
    return im;
}

void
ImagingDelete(Imaging im) {
    if (!im) {
        return;
    }
    free(im->image);
    free(im->block);
    free(im);
}

Imaging
ImagingCopy(Imaging src) {
    Imaging out;
    if (!src) {
        return NULL;
    }
    out = fpk_new(src->mode, src->xsize, src->ysize);
    if (out) {
        memcpy(out->block, src->block, (size_t)src->linesize * (size_t)src->ysize);
    }
    return out;
}

void
ImagingSectionEnter(ImagingSectionCookie *cookie) {
    (void)cookie;
}

void
ImagingSectionLeave(ImagingSectionCookie *cookie) {
    (void)cookie;
}

void *
ImagingError_MemoryError(void) {
    return NULL;
}

void *
ImagingError_ModeError(void) {
    return NULL;
}

void *
ImagingError_ValueError(const char *message) {
    (void)message;
    return NULL;
}

void *
ImagingError_Mismatch(void) {
    return NULL;
}
