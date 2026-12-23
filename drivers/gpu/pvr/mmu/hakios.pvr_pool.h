/* SPDX-License-Identifier: MIT-0 */
/*
 * 4 KiB pages out of what hakios.pvr_fwshare.h left of a PowerVR core's reserved memory: for page tables, and for
 * the queues and contexts the firmware reads. Plain C with no kernel headers (tools/pvr_mmu_test.c).
 *
 * That memory is mapped uncached on this side and reached by its physical address on the GPU's, so nothing taken from
 * it needs its cache cleaned, only its writes ordered. A page is zeroed when it is given out, not when it comes back:
 * whoever gives one back has made sure the GPU no longer reads it, and what it held can still be looked at till then.
 *
 * Offsets are from the start of the reserved range, as everywhere here; 0 is never one of these pages.
 */
#ifndef _HAKIOS_PVR_POOL_H_
#define _HAKIOS_PVR_POOL_H_

#include <stdint.h>
#include "hakios.pvr_fwshare.h"

#define PVR_POOL_PAGE           0x1000u
#define PVR_POOL_WORDS          (PVR71_RAW_SIZE / PVR_POOL_PAGE / 32u)

struct pvr_pool {
	const struct pvr_share_io *io;
	uint32_t first, end;                    /* page numbers: [first, end) are the pool's */
	uint32_t taken;
	uint32_t used[PVR_POOL_WORDS];          /* a bit a page of the whole reserved range */
};

/* from: the first offset not given out (struct pvr_share's end) */
static inline int
pvr_pool_init(struct pvr_pool *p, const struct pvr_share_io *io, uint32_t from)
{
	if (from < PVR71_MAIN_HEAP || from >= PVR71_CONFIG_HEAP || (from & (PVR_POOL_PAGE - 1)) != 0) {
		return -1;
	}
	__builtin_memset(p, 0, sizeof(*p));
	p->io = io;
	p->first = from / PVR_POOL_PAGE;
	p->end = PVR71_CONFIG_HEAP / PVR_POOL_PAGE;
	return 0;
}

static inline int
pvr_pool_is_used(const struct pvr_pool *p, uint32_t page)
{
	return (int)((p->used[page / 32] >> (page % 32)) & 1u);
}

static inline uint32_t
pvr_pool_left(const struct pvr_pool *p)
{
	return p->end - p->first - p->taken;
}

/* `pages` zeroed pages in a row, the first at a multiple of `every` pages in memory whose address is `pa` (the reserved
 * range's); their offset, or 0: there are not that many */
static inline uint32_t
pvr_pool_take_at(struct pvr_pool *p, uint32_t pages, uint32_t every, uint64_t pa)
{
	uint32_t run = 0;

	if (pages == 0) {
		return 0;
	}
	for (uint32_t page = p->first; page < p->end; page++) {
		if (run == 0 && (pa / PVR_POOL_PAGE + page) % every != 0) {
			continue;
		}
		run = pvr_pool_is_used(p, page) ? 0 : run + 1;
		if (run == pages) {
			const uint32_t start = page + 1 - pages;
			for (uint32_t i = start; i <= page; i++) {
				p->used[i / 32] |= 1u << (i % 32);
			}
			p->taken += pages;
			pvr_share_zero(p->io, start * PVR_POOL_PAGE, pages * PVR_POOL_PAGE);
			return start * PVR_POOL_PAGE;
		}
	}
	return 0;
}

static inline uint32_t
pvr_pool_take(struct pvr_pool *p, uint32_t pages)
{
	return pvr_pool_take_at(p, pages, 1, 0);
}

/* 0, or -1 with nothing changed: not pages of this pool, or not all given out */
static inline int
pvr_pool_give(struct pvr_pool *p, uint32_t off, uint32_t pages)
{
	const uint32_t start = off / PVR_POOL_PAGE;

	if ((off & (PVR_POOL_PAGE - 1)) != 0 || pages == 0 || start < p->first || start >= p->end || pages > p->end - start) {
		return -1;
	}
	for (uint32_t i = start; i < start + pages; i++) {
		if (!pvr_pool_is_used(p, i)) {
			return -1;
		}
	}
	for (uint32_t i = start; i < start + pages; i++) {
		p->used[i / 32] &= ~(1u << (i % 32));
	}
	p->taken -= pages;
	return 0;
}

#endif /* _HAKIOS_PVR_POOL_H_ */
