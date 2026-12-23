/* SPDX-License-Identifier: MIT-0 */
/*
 * How a target's pixels get out of the core into memory. A fragment shader keeps them there in one of three ways, which the
 * compiler chose by the format (compiler/graphics/pvr_storage.h): as bytes, as halves, or as the image has them in memory.
 * The core packs the first two itself.
 */
#ifndef PVR_PIXEL_STORE_H
#define PVR_PIXEL_STORE_H

#include "hakios.pvr_target.h"
#include "pvr_pixel.h"

#include <stdbool.h>
#include <stdint.h>

/* ->pack, ->normalised, ->halves, ->srgb and ->swizzle; the rest is left. How many of the core's words a pixel takes, or 0:
 * nothing can be drawn to that */
uint32_t pvr_pixel_store(enum pvr_pixel pixel, struct pvr_store *store);

#endif /* PVR_PIXEL_STORE_H */
