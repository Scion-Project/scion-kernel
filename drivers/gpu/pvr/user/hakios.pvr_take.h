/* SPDX-License-Identifier: MIT-0 */
/*
 * What a program says of a picture (struct pvr_user_pass), looked at and made the kernel's own description of one
 * (struct pvr_pass). Plain C with no kernel headers (tools/pvr_user_test.c).
 *
 * What keeps programs apart is not here: the core reaches memory through the connection's page tables, whatever address
 * it is given. What is looked at here is what the kernel computes with, and what goes into the core's registers:
 *   a number out of range, a flag or a bit nobody has a use for      refused, not cut to size
 *   an address that is not in the heap it belongs to                 refused: not the core's own lists, for one
 *   what is the kernel's to say (struct pvr_pass's regions, borders, zeros)      not the program's to name; stays 0
 * Places in the programs' and shaders' heaps are 32 bits from where the heap starts, and cannot leave it.
 */
#ifndef _HAKIOS_PVR_TAKE_H_
#define _HAKIOS_PVR_TAKE_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_heap.h"
#include "hakios.pvr_pass.h"
#include "hakios.pvr_user.h"

#define PVR_TAKE_ROW_MOST       0x10000u        /* pixels from one row of an image to the next */
#define PVR_TAKE_LAYER_MOST     0x40000000u     /* bytes of a depth image */
#define PVR_TAKE_SHARED_MOST    0x1000u         /* registers; the core has fewer */

/* what an image job's first 64 bits can hold: the curve, a bit that is always there, which component goes where, the
 * core's own order of pixels and its two sizes */
#define PVR_TAKE_IMAGE_BITS     0x3ff7ffd60ull

static inline bool
pvr_take_in(uint64_t va, uint64_t base, uint64_t size, uint64_t align)
{
	return va >= base && va - base < size && (va & (align - 1)) == 0;
}

/* words that pvr_target_image() can have made for a picture of this size */
static inline bool
pvr_take_image(const uint32_t w[PVR_IMAGE_JOB_WORDS], uint32_t width, uint32_t height)
{
	const uint64_t state = (uint64_t)w[1] << 32 | w[0];

	return (state & ~PVR_TAKE_IMAGE_BITS) == 0 && (state >> 8 & 1) != 0 && w[2] == height - 1 && w[3] == width - 1 && w[4] == 0 &&
	    w[5] >= width - 1 && w[5] < PVR_TAKE_ROW_MOST;
}

static inline bool
pvr_take_stores(struct pvr_stores *to, const struct pvr_user_stores *from, uint32_t width, uint32_t height)
{
	if (from->images > PVR_STORES_MOST) {
		return false;
	}
	to->program = from->program;
	to->images = from->images;
	for (uint32_t i = 0; i < from->images; i++) {
		if (!pvr_take_image(from->image[i], width, height)) {
			return false;
		}
		for (uint32_t k = 0; k < PVR_IMAGE_JOB_WORDS; k++) {
			to->image[i][k] = from->image[i][k];
		}
	}
	return true;
}

static inline bool
pvr_take_background(struct pvr_background *to, const struct pvr_user_background *from)
{
	*to = (struct pvr_background){ .launch = from->launch, .shared_code = from->shared_code, .shared_data = from->shared_data,
		.shared_data_words = from->shared_data_words, .shared_registers = from->shared_registers };
	return from->shared_data_words <= PVR_TAKE_SHARED_MOST && from->shared_registers <= PVR_TAKE_SHARED_MOST;
}

/* one of the two images: here only if its flag is, and nothing said of it otherwise */
static inline bool
pvr_take_plane(struct pvr_plane *to, uint32_t flags, uint32_t here, uint32_t loads, uint32_t stores, uint64_t va)
{
	*to = (struct pvr_plane){ .here = (flags & here) != 0, .loads = (flags & loads) != 0, .stores = (flags & stores) != 0 };
	if (!to->here) {
		return !to->loads && !to->stores && va == 0;
	}
	return pvr_take_in(va, PVR_HEAP_GENERAL_BASE, PVR_HEAP_GENERAL_SIZE, 16);
}

static inline bool
pvr_take_depth(struct pvr_pass_depth *to, const struct pvr_user_pass *from)
{
	if (!pvr_take_plane(&to->depth, from->flags, PVR_USER_DEPTH, PVR_USER_DEPTH_LOADS, PVR_USER_DEPTH_STORES, from->depth) ||
	    !pvr_take_plane(&to->stencil, from->flags, PVR_USER_STENCIL, PVR_USER_STENCIL_LOADS, PVR_USER_STENCIL_STORES, from->stencil) ||
	    from->depth_kind > PVR_DEPTH_32F_STENCIL_8 || from->stencil_clear > 0xff || from->depth_bytes > PVR_TAKE_LAYER_MOST ||
	    from->depth_width > PVR_PASS_SIDE_MOST || from->depth_height > PVR_PASS_SIDE_MOST ||
	    (from->depth_width != 0 && from->depth_width < from->width) || (from->depth_height != 0 && from->depth_height < from->height)) {
		return false;
	}
	to->kind = (enum pvr_depth_kind)from->depth_kind;
	to->va = from->depth;
	to->stencil_va = from->stencil;
	to->width = from->depth_width;
	to->height = from->depth_height;
	to->bytes = from->depth_bytes;
	to->clear = from->depth_clear;
	to->clear_stencil = (uint8_t)from->stencil_clear;
	return true;
}

/* false: refused, and *to is not to be used */
static inline bool
pvr_user_pass_take(struct pvr_pass *to, const struct pvr_user_pass *from)
{
	__builtin_memset(to, 0, sizeof(*to));
	if (from->width - 1 >= PVR_PASS_SIDE_MOST || from->height - 1 >= PVR_PASS_SIDE_MOST || from->samples_log2 > 3 ||
	    from->pixel_words > PVR_PASS_PIXEL_WORDS || (from->flags & ~PVR_USER_PASS_FLAGS) != 0 ||
	    from->vertex_shared > PVR_TAKE_SHARED_MOST ||
	    !pvr_take_in(from->root, PVR_HEAP_GENERAL_BASE, PVR_HEAP_GENERAL_SIZE, 16)) {
		return false;
	}
	to->width = from->width;
	to->height = from->height;
	to->samples_log2 = (uint8_t)from->samples_log2;
	to->pixel_words = (uint8_t)from->pixel_words;
	to->root = from->root;
	to->vertex_shared = from->vertex_shared;
	to->vertex_scratch = from->vertex_scratch;
	to->fragment_scratch = from->fragment_scratch;
	to->everywhere = (from->flags & PVR_USER_EVERYWHERE) != 0;
	to->atomics = (from->flags & PVR_USER_PASS_ATOMICS) != 0;
	return pvr_take_stores(&to->end, &from->end, from->width, from->height) &&
	    pvr_take_stores(&to->spill, &from->spill, from->width, from->height) &&
	    pvr_take_background(&to->background, &from->background) && pvr_take_background(&to->again, &from->again) &&
	    pvr_take_depth(&to->depth, from) && pvr_pass_valid(to);
}

#endif /* _HAKIOS_PVR_TAKE_H_ */
