/* SPDX-License-Identifier: MIT-0 */
/*
 * The eight words of memory that tell a PowerVR 71.x core what an image is.
 *
 * A shader names them with a handle: where they are, counted in 16 bytes from a base the kernel driver sets up.
 *
 * Source: measured, see pvr_pixel.h.
 */
#ifndef PVR_IMAGE_H
#define PVR_IMAGE_H

#include "pvr_pixel.h"

#define PVR_IMAGE_WORDS 8u
/*
 * What a handle becomes by one such state. An instruction that stores says no level, so an image has a state for each: the
 * one of level L is L states behind the first, and tells of the image as a view that starts there.
 */
#define PVR_IMAGE_HANDLES       2u
/*
 * No instruction finds a texel of a cube by its number. Behind the state it is filtered by, a cube has those of an array of all its
 * sides, one for each level as above: so many states on is the first.
 */
#define PVR_IMAGE_SIDES         1u
#define PVR_SAMPLES_LOG2_MOST   3u
#define PVR_SAMPLES_ALIGN       4096u   /* bytes: where an image of several samples may start */

enum pvr_image_type {
	PVR_IMAGE_1D,
	PVR_IMAGE_2D,
	PVR_IMAGE_3D,
	PVR_IMAGE_CUBE,
	PVR_IMAGE_LINEAR,       /* two sides, rows of texels one after another: a texture made of a buffer */
};

struct pvr_image {
	enum pvr_image_type type;
	enum pvr_pixel pixel;
	uint32_t width, height, depth;  /* texels of level 0, also when the view starts at another */
	uint32_t layers;                /* a cube's six sides count as one */
	bool array;                     /* shaders name a layer, also if there is just one */
	uint32_t levels;                /* that are in memory */
	uint32_t first_level, level_count;      /* that a shader sees */
	uint32_t stride;                /* texels from one row to the next: PVR_IMAGE_LINEAR only, else 0 */
	uint8_t swizzle[4];             /* enum pvr_component: what a shader gets as red, green, blue and alpha */
	uint64_t address;               /* of the first layer it sees */
	uint32_t samples_log2;          /* 0: a texel is one. PVR_IMAGE_2D only: 1 to 3, one level, no array */
};

/* false: nothing the core can be told, and no word is written */
bool pvr_image_state(const struct pvr_image *image, uint32_t word[PVR_IMAGE_WORDS]);
/* how many states shaders find behind an image's handle, and state `n` of them. false: as above */
uint32_t pvr_image_states(const struct pvr_image *image);
bool pvr_image_state_of(const struct pvr_image *image, uint32_t n, uint32_t word[PVR_IMAGE_WORDS]);

#endif /* PVR_IMAGE_H */
