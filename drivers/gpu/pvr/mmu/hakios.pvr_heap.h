/* SPDX-License-Identifier: MIT-0 */
/*
 * Which GPU address a buffer gets on a PowerVR core. The addresses are cut into heaps, each for one kind of thing,
 * because the hardware takes a shader's address as an offset from a fixed base: 32 bits of it reach the heap and
 * nothing else. Plain C with no kernel headers (tools/pvr_mmu_test.c).
 *
 * A heap is a list of what is in it, in order of address, whose entries are the callers' own (one in each buffer), so
 * there is no limit on their number here. A new one goes into the first gap that holds it behind the last one given
 * out, and from the bottom again after that, so an address just freed is not somebody else's at once. A page is left
 * unmapped behind each: an overrun faults instead of writing into the next.
 */
#ifndef _HAKIOS_PVR_HEAP_H_
#define _HAKIOS_PVR_HEAP_H_

#include <stddef.h>
#include <stdint.h>

/* the heaps of the 71.x cores (the bases are also in hakios.pvr_fwif_71.h, for the firmware) */
#define PVR_HEAP_GENERAL_BASE   0xb800000000ull         /* buffers and images */
#define PVR_HEAP_GENERAL_SIZE   0x800000000ull          /* 32 GiB */
#define PVR_HEAP_PDS_BASE       0xda00000000ull         /* the small programs that load a shader's data */
#define PVR_HEAP_PDS_SIZE       0x100000000ull
#define PVR_HEAP_USC_BASE       0xe000000000ull         /* shaders; its last 32 MiB are the firmware's for breakpoints */
#define PVR_HEAP_USC_SIZE       0xfe000000ull
/* ... of a picture: the lists of what is drawn, the records that start fragment shaders, and what is said of textures and
 * samplers. A list, a draw's state and a shader's register name a place in them by its offset */
#define PVR_HEAP_LISTS_BASE     0xeb00000000ull
#define PVR_HEAP_LISTS_SIZE     0x100000000ull
#define PVR_HEAP_RECORDS_BASE   0xed00000000ull
#define PVR_HEAP_RECORDS_SIZE   0x1000000ull
#define PVR_HEAP_STATES_BASE    0xf000000000ull
#define PVR_HEAP_STATES_SIZE    0x100000000ull
/* the core's own: PVR_MMU_KEEPS_BASE and PVR_MMU_PAGES_BASE (hakios.pvr_mmu.h) */

struct pvr_range {
	struct pvr_range *next;
	uint64_t va, size;              /* size 0: not in a heap */
};

struct pvr_heap {
	uint64_t base, size, page;
	struct pvr_range *first;
	uint64_t after;                 /* where the next search starts */
};

static inline void
pvr_heap_init(struct pvr_heap *h, uint64_t base, uint64_t size, uint64_t page)
{
	*h = (struct pvr_heap){ .base = base, .size = size, .page = page, .after = base };
}

/* the first gap at or behind `from` for `need` bytes at a multiple of `align`; where in the list it goes in *link */
static inline uint64_t
pvr_heap_gap(struct pvr_heap *h, uint64_t from, uint64_t need, uint64_t align, struct pvr_range ***link)
{
	struct pvr_range **at = &h->first;
	uint64_t va = (from + align - 1) & ~(align - 1);

	for (; *at != NULL; at = &(*at)->next) {
		if ((*at)->va >= va && (*at)->va - va >= need) {
			break;
		}
		if ((*at)->va + (*at)->size + h->page > va) {
			va = ((*at)->va + (*at)->size + h->page + align - 1) & ~(align - 1);
		}
	}
	*link = at;
	return va >= h->base && va - h->base <= h->size && h->size - (va - h->base) >= need ? va : 0;
}

/* `size` bytes, rounded up to pages, at a multiple of `align` (a power of two; at least a page). 0, or -1: no room */
static inline int
pvr_heap_take(struct pvr_heap *h, struct pvr_range *r, uint64_t size, uint64_t align)
{
	struct pvr_range **link;
	uint64_t va;

	align = align < h->page ? h->page : align;
	if (size == 0 || size > h->size || (align & (align - 1)) != 0 || align > h->size) {
		return -1;
	}
	size = (size + h->page - 1) & ~(h->page - 1);
	va = pvr_heap_gap(h, h->after, size + h->page, align, &link);
	if (va == 0) {
		va = pvr_heap_gap(h, h->base, size + h->page, align, &link);
	}
	if (va == 0) {
		return -1;
	}
	*r = (struct pvr_range){ .next = *link, .va = va, .size = size };
	*link = r;
	h->after = va + size + h->page;
	return 0;
}

/* 0, or -1: it is not in this heap */
static inline int
pvr_heap_give(struct pvr_heap *h, struct pvr_range *r)
{
	for (struct pvr_range **at = &h->first; *at != NULL; at = &(*at)->next) {
		if (*at == r) {
			*at = r->next;
			*r = (struct pvr_range){ 0 };
			return 0;
		}
	}
	return -1;
}

#endif /* _HAKIOS_PVR_HEAP_H_ */
