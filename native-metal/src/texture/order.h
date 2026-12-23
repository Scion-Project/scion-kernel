/* SPDX-License-Identifier: MIT */
/* The CPU's way to texels that are not in rows (mm_texels.h). */
#ifndef NM_ORDER_H
#define NM_ORDER_H

#include "mm_texels.h"
#include "texture/texture.h"

struct mmd_blit_op;

/* The CPU's bytes of a region ({x, y, z, width, height, depth}) of such an image: in, to it */
static inline void
mo_order_region(const struct mm_image *image, void *memory, const uint64_t region[6], uint64_t level, uint64_t slice,
                void *bytes, uint64_t bytes_per_row, uint64_t bytes_per_image, bool in)
{
   const struct mm_image_box box = {(uint32_t)level, (uint32_t)slice, (uint32_t)region[0], (uint32_t)region[1],
                                    (uint32_t)region[2], (uint32_t)region[3], (uint32_t)region[4],
                                    region[5] ? (uint32_t)region[5] : 1};
   mm_image_copy(image, memory, &box, bytes, bytes_per_row, bytes_per_image, in);
}

/* A blit's texels between two textures, or a texture and bytes, one of them at least in an order of the GPU's own; the
 * other side's rows are at from or to. False: both sides are in rows, and nothing was copied. */
struct mo_rows {
   uint8_t *at;
   uint64_t row, image;
};
bool mo_order_blit(const struct mmd_blit_op *op, const struct mo_rows *from, const struct mo_rows *to);

/* One level's texels in rows, for the CPU to read or write: the texture's own memory where that is rows, a copy
 * elsewhere, which mo_level_close puts back when it was written. False: out of memory. */
struct mo_level {
   const NmbTexture *texture;
   unsigned level;
   uint32_t width, height, pitch;
   uint8_t *texels;
   bool copied;
};
bool mo_level_open(struct mo_level *at, const NmbTexture *t, unsigned level, bool read);
void mo_level_close(struct mo_level *at, bool written);

#endif /* NM_ORDER_H */
