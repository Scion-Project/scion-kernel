/* SPDX-License-Identifier: MIT-0 */
/* Images as the simulated core sees them: the words of a state read again, and single texels. */
#ifndef PVR_SIM_IMAGE_H
#define PVR_SIM_IMAGE_H

#include "pvr_sim_parts.h"

#include "pvr_image.h"
#include "pvr_layout.h"

/* where the driver keeps the states: a handle counts 16 bytes from here */
#define PVR_SIM_STATES  0xf000000000ull

struct pvr_sim_image {
	enum pvr_image_type type;
	uint32_t code;
	struct pvr_size size;           /* of level 0 */
	uint32_t layers;                /* or cubes; one cube alone: its six sides */
	uint32_t stride;                /* PVR_IMAGE_LINEAR */
	uint32_t first_level, levels;
	uint32_t samples_log2;
	uint8_t from[4];
	bool srgb;
	uint64_t address;
	struct pvr_layout layout;
};

/* the image a handle in a register names */
bool pvr_sim_image_get(struct pvr_sim *sim, uint32_t bank, uint32_t index, struct pvr_sim_image *image);
/* how large a level is that a shader calls `level` */
struct pvr_size pvr_sim_image_size(const struct pvr_sim_image *image, uint32_t level);
/* where a texel is that is there */
uint64_t pvr_sim_image_texel(const struct pvr_sim_image *image, uint32_t level, uint32_t x, uint32_t y, uint32_t z, uint32_t layer);
/* ... where a sample of it is, of an image that has several. The core has an order of its own for those, and nothing here
 * depends on it: in this one they are texels next to each other, two in a row */
uint64_t pvr_sim_image_sample(const struct pvr_sim_image *image, uint32_t x, uint32_t y, uint32_t sample);
/* its four components as a shader gets them: floats, or numbers as they are. false: stopped */
bool pvr_sim_image_read(struct pvr_sim *sim, const struct pvr_sim_image *image, uint64_t address, bool as_float, uint32_t to[4]);
/* components where the image has them put in the shader's order */
void pvr_sim_image_order(const struct pvr_sim_image *image, bool as_float, const uint32_t from[4], uint32_t to[4]);

/* the size of a texel by its format's number; 0: not known, or none by itself */
uint32_t pvr_sim_texel_bytes(uint32_t code);

#endif /* PVR_SIM_IMAGE_H */
