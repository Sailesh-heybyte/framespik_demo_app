/*
 * Stand-in for Python.h so Pillow's Resample.c and Reduce.c compile without Python.
 * Only the names those files and Imaging.h touch are defined here.
 */
#ifndef FPK_PILLOW_PYTHON_SHIM_H
#define FPK_PILLOW_PYTHON_SHIM_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define HAVE_PROTOTYPES 1
#define STDC_HEADERS 1

typedef ptrdiff_t Py_ssize_t;
typedef struct _object PyObject;

#endif
