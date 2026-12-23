/* SPDX-License-Identifier: MIT */
/*
 * Where an image's texels are. A back end whose images are all rows of texels says so (MM_IMAGES_IN_ROWS 1 in its
 * mm_driver.h), and the CPU goes to them by an offset and a row pitch. Another keeps some in an order of the GPU's own:
 * the CPU copies those through the back end (mm_image_copy), and nothing else of the object layer looks into them.
 */
#ifndef MM_TEXELS_H
#define MM_TEXELS_H

#include "mm_driver.h"
#include "mm_image.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A box of one level and layer of an image, in texels; of a compressed format, whole blocks or up to the level's edge */
struct mm_image_box {
   uint32_t level, layer, x, y, z, width, height, depth;
};

#if MM_IMAGES_IN_ROWS

static inline bool
mm_image_in_rows(uint64_t mtl_format, unsigned levels)
{
   (void)mtl_format;
   (void)levels;
   return true;
}

static inline bool
mm_image_ordered(const struct mm_image *image)
{
   (void)image;
   return false;
}

static inline uint64_t
mm_image_level_bytes(const struct mm_image *image, unsigned level)
{
   (void)image;
   (void)level;
   return 0;
}

static inline void
mm_image_copy(const struct mm_image *image, void *memory, const struct mm_image_box *box, void *bytes,
              uint64_t bytes_per_row, uint64_t bytes_per_image, bool in)
{
   (void)image;
   (void)memory;
   (void)box;
   (void)bytes;
   (void)bytes_per_row;
   (void)bytes_per_image;
   (void)in;
}

#else

/* Whether a 1D or 2D image of so many levels is made in rows */
bool mm_image_in_rows(uint64_t mtl_format, unsigned levels);
/* Whether an image's texels are in the GPU's own order: mm_image_level then says no row pitch (0) */
bool mm_image_ordered(const struct mm_image *image);
/* The bytes of such a level, from mm_image_level's offset on, of one layer */
uint64_t mm_image_level_bytes(const struct mm_image *image, unsigned level);
/* Texels copied between such an image and rows of bytes: in, to the image. memory: the image's memory as the CPU sees it,
 * a view's from the start of the image it was made of. */
void mm_image_copy(const struct mm_image *image, void *memory, const struct mm_image_box *box, void *bytes,
                   uint64_t bytes_per_row, uint64_t bytes_per_image, bool in);

#endif

#ifdef __cplusplus
}
#endif
#endif /* MM_TEXELS_H */
