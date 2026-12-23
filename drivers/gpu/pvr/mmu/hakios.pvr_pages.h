/* SPDX-License-Identifier: MIT-0 */
/*
 * The kernel's own memory for a PowerVR core: 4 KiB pages from wherever there are some, and put behind an address of the
 * GPU's. Where they come from is the caller's (an allocator, a program's memory); here is only what this driver has to
 * know of them. Plain C with no kernel headers (tools/pvr_render_test.c).
 */
#ifndef _HAKIOS_PVR_PAGES_H_
#define _HAKIOS_PVR_PAGES_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_vm.h"

/* the kernel's pages are 16 KiB, and so may the GPU's be */
#define PVR_PAGES_TOGETHER      4u
#define PVR_PAGES_BYTES         (PVR_PAGES_TOGETHER * PVR_POOL_PAGE)

/* the first and every fourth after it lies at a multiple of 16 KiB, with the next three behind it */
struct pvr_pages {
	void *owner;
	uint32_t pages;
};

struct pvr_pages_io {
	/* zeros, with nothing of them left in the CPU's caches. false: there is no memory, and p->pages is 0 */
	bool (*take)(void *ctx, struct pvr_pages *p, uint32_t pages);
	uint64_t (*address)(void *ctx, const struct pvr_pages *p, uint32_t page);       /* in memory, as the GPU reaches it */
	void (*give)(void *ctx, struct pvr_pages *p);                                   /* p->pages is 0 afterwards */
	void *ctx;
};

/* those from `first` on put behind all of a buffer, whose size is a multiple of 16 KiB */
static inline int
pvr_pages_map(struct pvr_vm *vm, const struct pvr_buffer *b, const struct pvr_pages_io *io, const struct pvr_pages *p, uint32_t first,
    bool read_only)
{
	int why = PVR_MMU_OK;

	for (uint64_t off = 0; off < b->range.size && why == PVR_MMU_OK; off += PVR_PAGES_BYTES) {
		why = pvr_vm_back(vm, b, off, io->address(io->ctx, p, first + (uint32_t)(off / PVR_POOL_PAGE)), PVR_PAGES_BYTES, read_only);
	}
	return why;
}

#endif /* _HAKIOS_PVR_PAGES_H_ */
