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
	uint64_t samples;               /* of several samples a pixel, which live in tiles only: memory passes may use for them, or 0 */
	uint32_t row;                   /* bytes from one row to the next; 0: in the core's order */
	uint32_t first_layer, layers;   /* a cube's are its six sides */
	uint32_t swizzle;               /* Metal's, or 0 */
	struct pvr_image_state_slot *state;     /* NULL: no memory, no state */
	struct pvr_texture_words words; /* what a shader is given of it */
};

/* The state written again, as the image is now. False, with the error set: the core cannot be told that, or no memory */
bool pvr_image_tell(struct mm_image *image);

/* what a shader is given of an image whose state is at `state` */
struct pvr_texture_words pvr_image_words(const struct pvr_image *seen, uint64_t state);
/* where red, green, blue and alpha are for a format this driver looks at in a way of its own */
void pvr_view_components(enum pvr_format_view view, uint8_t from[4]);
/* the memory of the layers it shows, every level of them */
struct pvr_extent {
	uint64_t gpu, bytes;            /* 0: it has none */
};
struct pvr_extent pvr_image_extent(const struct mm_image *image);
/* ... of one level of its first layer alone */
struct pvr_extent pvr_image_level_extent(const struct mm_image *image, unsigned level);

#endif /* PVR_IMAGE_OBJECT_H */
