/* SPDX-License-Identifier: MIT-0 */
/*
 * The four words of memory that tell a PowerVR 71.x core how to filter an image. A shader names them with a handle, as it
 * does an image.
 *
 * Source: measured, see pvr_pixel.h.
 */
#ifndef PVR_SAMPLER_H
#define PVR_SAMPLER_H

#include <stdbool.h>
#include <stdint.h>

#define PVR_SAMPLER_WORDS 4u

enum pvr_address_mode {
	PVR_ADDRESS_REPEAT, PVR_ADDRESS_MIRROR, PVR_ADDRESS_CLAMP, PVR_ADDRESS_MIRROR_CLAMP, PVR_ADDRESS_BORDER,
};

enum pvr_sampler_compare {
	/* the value the shader brings, compared with the texel */
	PVR_SAMPLER_NEVER, PVR_SAMPLER_LESS, PVR_SAMPLER_EQUAL, PVR_SAMPLER_LESS_EQUAL, PVR_SAMPLER_GREATER,
	PVR_SAMPLER_NOT_EQUAL, PVR_SAMPLER_GREATER_EQUAL, PVR_SAMPLER_ALWAYS,
};

/* which colour of the table the kernel driver gives the core */
enum pvr_border {
	PVR_BORDER_CLEAR, PVR_BORDER_BLACK, PVR_BORDER_WHITE,
};

struct pvr_sampler {
	bool mag_linear, min_linear, mip_linear;
	enum pvr_address_mode address[3];
	enum pvr_sampler_compare compare;       /* only for a shader that asks to compare */
	enum pvr_border border;
	uint32_t anisotropy;            /* 1, 2, 4, 8 or 16 samples */
	float least_level, most_level, bias;
	bool texels;                    /* coordinates count texels instead of going from 0 to 1 */
};

/* the filter fetches of single texels go through: the nearest, nothing but 0 outside, coordinates in texels */
extern const struct pvr_sampler pvr_sampler_fetch;

/* false: nothing the core can be told, and no word is written */
bool pvr_sampler_state(const struct pvr_sampler *sampler, uint32_t word[PVR_SAMPLER_WORDS]);

#endif /* PVR_SAMPLER_H */
