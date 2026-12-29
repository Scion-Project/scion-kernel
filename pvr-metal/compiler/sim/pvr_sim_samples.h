/* SPDX-License-Identifier: MIT-0 */
/*
 * Where the samples of an image are that has several a pixel. The core has an order of its own for those, and nothing here depends on it,
 * but for how much memory it can take (pvr_layout_samples_bytes()): in this one squares of 32 x 32 pixels come after each other, in them
 * the rows, and in those a pixel's samples.
 */
#ifndef PVR_SIM_SAMPLES_H
#define PVR_SIM_SAMPLES_H

#include <stdint.h>

#define PVR_SIM_SQUARE  32u

/* in texels. width: the image's */
static inline uint64_t
pvr_sim_sample_index(uint32_t width, uint32_t samples_log2, uint32_t x, uint32_t y, uint32_t sample)
{
	const uint64_t square = (uint64_t)(y / PVR_SIM_SQUARE) * ((width + PVR_SIM_SQUARE - 1u) / PVR_SIM_SQUARE) + x / PVR_SIM_SQUARE;

	return (((square * PVR_SIM_SQUARE + y % PVR_SIM_SQUARE) * PVR_SIM_SQUARE + x % PVR_SIM_SQUARE) << samples_log2) + sample;
}

#endif /* PVR_SIM_SAMPLES_H */
