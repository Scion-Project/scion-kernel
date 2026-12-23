/* SPDX-License-Identifier: MIT-0 */
/*
 * Where a PowerVR core keeps the triangles of pictures between their two halves. The first half sorts them into tiles of
 * 32 x 32 pixels: a list for each tile, in pages the core takes from its lists of free ones (hakios.pvr_freelist.h).
 * The second reads the lists and lets the pages go. Plain C with no kernel headers (tools/pvr_render_test.c).
 *
 * One of these serves every picture that is not larger than it was made for, and two at once: the second picture's
 * triangles are sorted while the first one is coloured. For each of the two the core has
 *   the target    the firmware's notes about it
 *   a state       the core's own, and a list of the pages in use, both where no shader can write
 *   the regions   8 bytes for each tile and sample: where its list starts
 * and both share the ends of all tiles' lists, and a small list of free pages of their own for when the large one that
 * all pictures share is used up: a picture can always be brought to an end with those.
 *
 * A word for each half says how far its last picture is: 2N free for picture N, 2N + 1 its triangles are there, 2N + 2
 * coloured. The firmware writes it and waits for it, so pictures can be sent long before their turn.
 *
 * Sources: Google's dual MIT/GPL kernel module for this core (used under MIT, see NOTICE) for the target's layout; the
 * sizes, the sharing and the words measured on the stock driver. Not run on a phone.
 */
#ifndef _HAKIOS_PVR_TILES_H_
#define _HAKIOS_PVR_TILES_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_let_go.h"
#include "hakios.pvr_lists.h"

#define PVR_TILES_HALVES        2u
#define PVR_TILES_SIDE_MOST     256u            /* tiles: 8192 pixels */

/* in the page the firmware sees */
#define PVR_TILES_LIST          (2u * PVR71_SZ_TARGET)
#define PVR_TILES_WORDS         0x300u

/* in the core's own part: two lists of pages in use, the states behind them. The size of a list is the stock driver's
 * for all the pages both lists of free ones can have */
#define PVR_TILES_USED_BYTES    0x2000u
#define PVR_TILES_STATES        (2u * PVR_TILES_USED_BYTES)
#define PVR_TILES_KEEPS_PAGES   8u

enum pvr_tiles_phase {
	PVR_TILES_NONE,
	PVR_TILES_OPEN,
	PVR_TILES_FIRST, PVR_TILES_SECOND,      /* the firmware is asked to let go of one half, then the other */
	PVR_TILES_LEAVING,                      /* nothing knows it any more but page tables the GPU may remember */
};

struct pvr_tiles {
	enum pvr_tiles_phase phase;
	struct pvr_vm *vm;
	struct pvr_lists *lists;
	const struct pvr_pages_io *io;
	uint32_t side, samples_log2;            /* made for: tiles, a power of two, both ways */
	uint32_t block;                         /* the page the firmware sees; offsets in the reserved range */
	uint32_t keeps;                         /* the core's own part */
	struct pvr_freelist own;
	struct pvr_pages memory;                /* the regions and the ends */
	struct pvr_buffer keeps_at, memory_at;
	uint32_t times[PVR_TILES_HALVES];       /* how many pictures each half had */
	uint32_t next;                          /* the half whose turn it is */
	uint32_t used;                          /* the last picture's job (hakios.pvr_draw.h); 0: none */
	struct pvr_let_go go;
};

/* what a picture has to know of its half */
struct pvr_tiles_turn {
	uint32_t target, counters;              /* offsets */
	struct pvr_fence free, sorted, coloured;
	uint64_t regions;
};

/* the regions of one half: whole pages */
static inline uint32_t
pvr_tiles_regions(uint32_t side, uint32_t samples_log2)
{
	return (((side * side) << samples_log2) * 8u + PVR_POOL_PAGE - 1) & ~(PVR_POOL_PAGE - 1);
}

/* 16 bytes for each tile; more samples are more of them, first down, then across */
static inline uint32_t
pvr_tiles_ends(uint32_t side, uint32_t samples_log2)
{
	return (((side * side) << samples_log2) * 16u + PVR_POOL_PAGE - 1) & ~(PVR_POOL_PAGE - 1);
}

/* how large it has to be for a picture. The core counts tiles by fours, and ends by powers of two */
static inline uint32_t
pvr_tiles_side(uint32_t width, uint32_t height)
{
	const uint32_t most = ((width > height ? width : height) + 31) / 32;
	uint32_t side = 4;

	while (side < most) {
		side *= 2;
	}
	return side;
}

static inline bool
pvr_tiles_fit(const struct pvr_tiles *t, uint32_t side, uint32_t samples_log2)
{
	return t->phase == PVR_TILES_OPEN && t->side >= side && t->samples_log2 >= samples_log2;
}

/* memory of the kernel's put behind an address */
static inline int
pvr_tiles_back(struct pvr_vm *vm, const struct pvr_buffer *b, const struct pvr_pages_io *io, const struct pvr_pages *p, uint32_t first,
    bool read_only)
{
	int why = PVR_MMU_OK;

	for (uint64_t off = 0; off < b->range.size && why == PVR_MMU_OK; off += 4u * PVR_POOL_PAGE) {
		why = pvr_vm_back(vm, b, off, io->address(io->ctx, p, first + (uint32_t)(off / PVR_POOL_PAGE)), 4u * PVR_POOL_PAGE, read_only);
	}
	return why;
}

static inline void
pvr_tiles_target(const struct pvr_tiles *t, uint32_t half, uint32_t everyone)
{
	const struct pvr_share_io *io = t->vm->mmu.pool->io;
	const uint32_t at = t->block + half * PVR71_SZ_TARGET, state = PVR_TILES_STATES + half * PVR71_TS_BYTES;

	pvr_share_w64(io, t->keeps + state + PVR71_TS_USED, t->keeps_at.range.va + half * PVR_TILES_USED_BYTES);
	pvr_share_w64(io, at + PVR71_TG_CORE_STATE, t->keeps_at.range.va + state);
	io->wr32(io->ctx, at + PVR71_TG_LISTS, PVR71_VA_UNCACHED | t->own.block);
	io->wr32(io->ctx, at + PVR71_TG_LISTS + 4, PVR71_VA_UNCACHED | everyone);
	io->wr32(io->ctx, at + PVR71_TG_FLAGS, PVR71_TG_UNUSED);
	io->wr32(io->ctx, at + PVR71_TG_LAYERS, 1);
	pvr_share_w64(io, at + PVR71_TG_TAILS, t->memory_at.range.va + 2u * pvr_tiles_regions(t->side, t->samples_log2));
}

/*
 * One made for pictures of `side` tiles. everyone: the block of the list that all share. It can be used once
 * pvr_vm_settled(). 0 or a PVR_MMU_ negative; whichever it was, it ends with pvr_tiles_leave() and _left()
 */
static inline int
pvr_tiles_open(struct pvr_tiles *t, struct pvr_vm *vm, const struct pvr_pages_io *io, struct pvr_lists *lists, uint32_t everyone,
    uint32_t side, uint32_t samples_log2)
{
	/* the stock driver's is a fifth smaller at first, and never grows either */
	static const struct pvr_freelist_size own = { .most = 96, .first = 96 };
	struct pvr_pool *const pool = vm->mmu.pool;
	const uint32_t bytes = 2u * pvr_tiles_regions(side, samples_log2) + pvr_tiles_ends(side, samples_log2);
	const uint32_t pages = ((bytes + 0x3fffu) & ~0x3fffu) / PVR_POOL_PAGE;
	int why;

	__builtin_memset(t, 0, sizeof(*t));
	t->vm = t->own.vm = vm;
	t->io = io;
	t->lists = lists;
	t->side = side;
	t->samples_log2 = samples_log2;
	t->phase = PVR_TILES_LEAVING;                   /* till all of it is there */
	if (side < 4 || side > PVR_TILES_SIDE_MOST || (side & (side - 1)) != 0 || samples_log2 > 3) {
		return PVR_MMU_BAD;
	}
	t->block = pvr_pool_take(pool, 1);
	t->keeps = pvr_pool_take_at(pool, PVR_TILES_KEEPS_PAGES, 4, vm->mmu.reserved_pa);
	if (t->block == 0 || t->keeps == 0 || !io->take(io->ctx, &t->memory, pages)) {
		return PVR_MMU_FULL;
	}
	if ((why = pvr_freelist_open(&t->own, vm, io, t->block + PVR_TILES_LIST, &own, pvr_lists_id(lists))) != PVR_MMU_OK ||
	    (why = pvr_vm_reserve(vm, &t->keeps_at, PVR_HEAP_KEEPS, PVR_TILES_KEEPS_PAGES * PVR_POOL_PAGE, 0)) != PVR_MMU_OK ||
	    (why = pvr_vm_back(vm, &t->keeps_at, 0, vm->mmu.reserved_pa + t->keeps, PVR_TILES_KEEPS_PAGES * PVR_POOL_PAGE, false)) != PVR_MMU_OK ||
	    (why = pvr_vm_reserve(vm, &t->memory_at, PVR_HEAP_GENERAL, pages * PVR_POOL_PAGE, 0)) != PVR_MMU_OK ||
	    (why = pvr_tiles_back(vm, &t->memory_at, io, &t->memory, 0, false)) != PVR_MMU_OK) {
		return why;
	}
	for (uint32_t i = 0; i < PVR_TILES_HALVES; i++) {
		pvr_tiles_target(t, i, everyone);
	}
	t->own.targets = t->block;
	pvr_lists_add(lists, &t->own);
	t->phase = PVR_TILES_OPEN;
	vm->mmu.flush(pool->io->ctx);
	return PVR_MMU_OK;
}

/* the next picture's half. It is not taken before pvr_tiles_taken() */
static inline struct pvr_tiles_turn
pvr_tiles_turn(const struct pvr_tiles *t)
{
	const uint32_t half = t->next, word = t->block + PVR_TILES_WORDS + half * 4u, n = 2u * t->times[half];
	const uint32_t target = t->block + half * PVR71_SZ_TARGET;

	return (struct pvr_tiles_turn){
		.target = target,
		.counters = target + PVR71_TG_COUNTERS,
		.free = { word, n },
		.sorted = { word, n + 1 },
		.coloured = { word, n + 2 },
		.regions = t->memory_at.range.va + half * pvr_tiles_regions(t->side, t->samples_log2),
	};
}

static inline void
pvr_tiles_taken(struct pvr_tiles *t, uint32_t job)
{
	t->times[t->next]++;
	t->next ^= 1;
	t->used = job;
}

/* the end of it: no picture for it is sent any more. known: the firmware that runs may know of it */
static inline void
pvr_tiles_leave(struct pvr_tiles *t, bool known)
{
	if (t->phase == PVR_TILES_OPEN) {
		t->phase = PVR_TILES_FIRST;
	}
	if ((t->phase == PVR_TILES_FIRST || t->phase == PVR_TILES_SECOND) && (!known || t->used == 0)) {
		t->phase = PVR_TILES_LEAVING;
	}
	if (t->phase == PVR_TILES_LEAVING) {
		pvr_lists_remove(t->lists, &t->own);
		pvr_freelist_leave(&t->own);
		pvr_vm_unmap(t->vm, &t->keeps_at);
		pvr_vm_unmap(t->vm, &t->memory_at);
	}
}

/* ... carried on with: a PVR_LET_GO_ number. The caller rings, and has page table changes forgotten (pvr_vm_settled()) */
static inline int
pvr_tiles_left(struct pvr_tiles *t, const struct pvr_share *s)
{
	struct pvr_pool *const pool = t->vm != NULL ? t->vm->mmu.pool : NULL;

	if (t->phase == PVR_TILES_NONE) {
		return PVR_LET_GO_DONE;
	}
	if (t->phase == PVR_TILES_FIRST || t->phase == PVR_TILES_SECOND) {
		const bool last = t->phase == PVR_TILES_SECOND;
		const int why = pvr_let_go(&t->go, pool->io, s, last ? PVR71_CLEAN_TARGET_LAST : PVR71_CLEAN_TARGET,
		    t->block + last * PVR71_SZ_TARGET, t->vm->mmu.flush);
		if (why != PVR_LET_GO_DONE) {
			return why;
		}
		t->phase++;
		if (last) {
			pvr_tiles_leave(t, false);
		}
		return PVR_LET_GO_LATER;
	}
	if (t->phase != PVR_TILES_LEAVING || !pvr_vm_gone(t->vm, &t->keeps_at) || !pvr_vm_gone(t->vm, &t->memory_at) ||
	    !pvr_freelist_left(&t->own)) {
		return PVR_LET_GO_LATER;
	}
	if (t->memory.pages != 0) {
		t->io->give(t->io->ctx, &t->memory);
	}
	if (t->keeps != 0) {
		(void)pvr_pool_give(pool, t->keeps, PVR_TILES_KEEPS_PAGES);
	}
	if (t->block != 0) {
		(void)pvr_pool_give(pool, t->block, 1);
	}
	__builtin_memset(t, 0, sizeof(*t));
	return PVR_LET_GO_DONE;
}

#endif /* _HAKIOS_PVR_TILES_H_ */
