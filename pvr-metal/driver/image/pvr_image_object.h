/* SPDX-License-Identifier: MIT-0 */
/*
 * A texture, a render target, or a view of one (struct mm_image of native-metal's mm_image.h): where it is in memory,
 * and its state, which shaders name by a handle.
 */
#ifndef PVR_IMAGE_OBJECT_H
#define PVR_IMAGE_OBJECT_H

#include "mm_image.h"

#include "pvr_bindings.h"
#include "pvr_formats.h"
#include "pvr_image.h"
#include "pvr_layout.h"
#include "pvr_slots.h"

/* A state in memory. A picture may still read the one before when a texture gets another swizzle, so that one stays
 * until the texture goes */
struct pvr_image_state_slot {
	struct pvr_slot slot;
	struct pvr_image_state_slot *before;
};

struct mm_image {
	struct mm_device *device;
	const struct pvr_format *format;
	struct pvr_image seen;          /* all of it as the core is told; `address` with the first layer in it */
	struct pvr_layout layout;       /* of the whole texture; not for one in rows */
	uint64_t base;                  /* where the texture's memory starts. 0: it has none, and lives in tiles only */
	uint32_t row;                   /* bytes from one row to the next; 0: in the core's order */
	uint32_t first_layer, layers;   /* a cube's are its six sides */
	uint32_t swizzle;               /* Metal's, or 0 */
	struct pvr_image_state_slot *state;     /* NULL: no memory, no state */
	struct pvr_texture_words words; /* what a shader is given of it */
};

/* The state written again, as the image is now. False, with the error set: the core cannot be told that, or no memory */
bool pvr_image_tell(struct mm_image *image);

#endif /* PVR_IMAGE_OBJECT_H */
