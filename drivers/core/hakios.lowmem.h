// SPDX-License-Identifier: MIT-0
/*
 * Memory below an address for a device whose DMA takes fewer address bits than the phone has RAM (the Galaxy S9: the
 * video codec block, the display, the camera's WDMA and ABOX take 32; the kernel's own RAM starts at 0x880000000 and
 * the 2 GB bank below 4 GB reaches it only as "extra RAM", page by page, beside the VM's page array).
 *
 * The rule these functions serve, on both sides of it (the VM's allocator in the fork, osfmk/vm/vm_resident.c, and
 * IOKit's, iokit/Kernel/IOLib.cpp): a request that names a highest physical address is given memory every byte of which
 * is at or below it, or nothing. Never memory above it without a word, which is what the stock allocators did here:
 * a one-page or not-contiguous buffer with a 32-bit mask came back at 0x8xxxxxxxx (phone 2, 12 Dec 2026).
 *
 * Page numbers are in the kernel's pages (16 KB on the S9); `shift` says so. Nothing here allocates or locks: the
 * functions answer "which page is scan index N", "can this request be met from the page array at all", and "does this
 * memory keep to its ceiling". Host test: tools/lowmem-test.sh.
 */
#ifndef HAKIOS_LOWMEM_H
#define HAKIOS_LOWMEM_H

#include <stdbool.h>
#include <stdint.h>

/* a run of RAM beside the VM's page array: `pages` pages from page number `first` (first != 0) */
struct hakios_lowmem_range {
	uint64_t first;
	uint64_t pages;
};

/* how many pages the ranges hold: the length of the scan */
static inline uint64_t
hakios_lowmem_pages(const struct hakios_lowmem_range *r, unsigned n)
{
	uint64_t total = 0;

	for (unsigned i = 0; i < n; i++) {
		total += r[i].pages;
	}
	return total;
}

/*
 * The page number at scan index `index` (ranges in the order given, each from its first page up), or 0 past the end.
 * Two indexes one apart are physically adjacent only inside one range: the caller's run ends where the page number
 * does not follow, as it does in the array.
 */
static inline uint64_t
hakios_lowmem_page(const struct hakios_lowmem_range *r, unsigned n, uint64_t index)
{
	for (unsigned i = 0; i < n; i++) {
		if (index < r[i].pages) {
			return r[i].first + index;
		}
		index -= r[i].pages;
	}
	return 0;
}

/*
 * A request whose highest page number is `max_pnum` (inclusive; 0: none named) against a page array that starts at
 * page `array_first`: true when no page of the array can serve it, so only the ranges beside the array can.
 */
static inline bool
hakios_lowmem_only_beside(uint64_t max_pnum, uint64_t array_first)
{
	return max_pnum != 0 && max_pnum < array_first;
}

/* every byte of page `pnum` at or below `max_phys` (the highest address allowed, inclusive) */
static inline bool
hakios_lowmem_page_fits(uint64_t pnum, unsigned shift, uint64_t max_phys)
{
	uint64_t size = (uint64_t)1 << shift;

	if (pnum == 0 || pnum > (UINT64_MAX >> shift)) {
		return false;
	}
	return (pnum << shift) <= max_phys && max_phys - (pnum << shift) >= size - 1;
}

/*
 * Whether a ceiling can be broken at all: RAM the kernel manages ends at `ram_top` (exclusive, the highest of the
 * array's end and the ranges' ends). A ceiling at or above the last byte holds whatever is given.
 */
static inline bool
hakios_lowmem_ceiling_binds(uint64_t max_phys, uint64_t ram_top)
{
	return max_phys != 0 && ram_top != 0 && max_phys < ram_top - 1;
}

/*
 * The check after an allocation: `bytes` of memory whose page at byte offset `at` has page number page_of(ctx, at)
 * (0: not there). The offset of the first page that is not wholly at or below max_phys, or -1 when all are.
 */
typedef uint64_t (*hakios_lowmem_page_of_t)(void *ctx, uint64_t at);

static inline int64_t
hakios_lowmem_first_above(hakios_lowmem_page_of_t page_of, void *ctx, uint64_t bytes, unsigned shift, uint64_t max_phys)
{
	uint64_t size = (uint64_t)1 << shift;

	for (uint64_t at = 0; at < bytes; at += size) {
		if (!hakios_lowmem_page_fits(page_of(ctx, at), shift, max_phys)) {
			return (int64_t)at;
		}
	}
	return -1;
}

#endif /* HAKIOS_LOWMEM_H */
