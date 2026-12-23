/* SPDX-License-Identifier: MIT-0 */
/* Texels copied by the CPU between an image in the core's order (state/pvr_layout.h) and rows of bytes. */
#ifndef PVR_TEXELS_H
#define PVR_TEXELS_H

#include "pvr_layout.h"

/* in texels, or blocks of a compressed format */
struct pvr_texel_box {
	uint32_t x, y, z, width, height, depth;
};

struct pvr_texel_rows {
	uint8_t *at;
	uint64_t row, image;
};

/* `memory`: where the layer starts. in: from the rows to the image */
void pvr_texels_copy(const struct pvr_layout *layout, uint32_t level, uint8_t *memory, const struct pvr_texel_box *box,
    const struct pvr_texel_rows *rows, bool in);

#endif /* PVR_TEXELS_H */
