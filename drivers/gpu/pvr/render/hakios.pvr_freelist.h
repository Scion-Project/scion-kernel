/* SPDX-License-Identifier: MIT-0 */
/*
 * A list of free memory pages for a PowerVR core. While it sorts triangles into tiles the core needs room nobody can
 * know the size of beforehand, and takes it from such a list by itself, page by page; what a picture took comes back
 * when its pixels are done. Plain C with no kernel headers (tools/pvr_render_test.c).
 *
 *   the table     an entry of 32 bits for each page there could ever be: the page's address in memory >> 12
 *   the state     32 bytes of the core's own: where the entries in use start, and the last of them
 *   the block     what the firmware is told and keeps
 *
 * The table is filled from its end towards its start, so that a list grows by moving its start. A few pages are kept
 * back (`ready`): when the rest is used up the firmware goes on with those at once, and asks for more (the message
 * PVR71_MSG_LIST_GROW). When a picture was ended by a reset nobody knows which pages it had: then the firmware wants the
 * whole list written again (PVR71_MSG_LIST_REBUILD). Neither may be left without an answer: the firmware waits.
 *
 * An entry is an address in memory, and the core writes there without asking a page table. So the table and the state are
 * where only the core's sorting unit finds them or writes to them (hakios.pvr_mmu.h), and a page belongs to the list until
 * the firmware has let go of the list (hakios.pvr_let_go.h).
 *
 * Sources: Google's dual MIT/GPL kernel module for this core (used under MIT, see NOTICE) for the table's order, the
 * state and the two answers; the sizes measured on the stock driver. Written anew here. Not run on a phone.
 */
#ifndef _HAKIOS_PVR_FREELIST_H_
#define _HAKIOS_PVR_FREELIST_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_fwif_71_render.h"
#include "hakios.pvr_vm.h"

#define PVR_FREELIST_BLOCKS     64u             /* times a list can get memory */

/* memory of the kernel's, in 4 KiB pages, the first and every fourth after it at a multiple of 16 KiB with the next three
 * behind it. It comes with nothing of it left in the CPU's caches */
struct pvr_pages {
	void *owner;
	uint32_t pages;
};

struct pvr_pages_io {
	bool (*take)(void *ctx, struct pvr_pages *p, uint32_t pages);   /* false: p->pages is 0. Zeros if true */
	uint64_t (*address)(void *ctx, const struct pvr_pages *p, uint32_t page);       /* in memory, as the GPU reaches it */
	void (*give)(void *ctx, struct pvr_pages *p);
	void *ctx;
};

/* how large a list is. All in pages, and multiples of 32: then what is used starts on a line of the GPU's cache */
struct pvr_freelist_size {
	uint32_t most, first, grow;
	uint32_t ready_percent;                 /* of what there is, but no more than `grow` */
};

struct pvr_freelist {
	struct pvr_freelist *next;              /* the others of the core */
	uint64_t id;
	const struct pvr_pages_io *io;
	struct pvr_vm *vm;
	struct pvr_freelist_size size;
	uint32_t block;                         /* the firmware's, an offset in the reserved range */
	uint32_t targets;                       /* two blocks of PVR71_SZ_TARGET whose own list this is, or 0 */
	uint32_t table, table_pages;            /* the state's line, then the table; offset and size in the same range */
	struct pvr_buffer buffer;
	uint32_t given, ready;                  /* pages in the table, and those of them kept back */
	struct pvr_pages back[PVR_FREELIST_BLOCKS];
	uint32_t n_back;
};

/* a spare line lies between the state and the table */
#define PVR_FREELIST_TABLE      (2u * PVR71_FS_LINE)

static inline uint32_t
pvr_freelist_ready(const struct pvr_freelist *l)
{
	const uint32_t part = l->given / 100u * l->size.ready_percent + l->given % 100u * l->size.ready_percent / 100u;

	return (part < l->size.grow ? part : l->size.grow) & ~7u;       /* eight entries are the 32 bytes the start is counted in */
}

static inline bool
pvr_freelist_size_valid(const struct pvr_freelist_size *s)
{
	return s->first != 0 && s->first <= s->most && ((s->most | s->first | s->grow) & 31u) == 0 && s->most <= 1u << 20 &&
	    s->ready_percent <= 50 && (s->grow == 0 || (s->most - s->first) / s->grow < PVR_FREELIST_BLOCKS);
}

/* one block of pages into the entries that end `behind` entries before the table's end */
static inline void
pvr_freelist_enter(const struct pvr_freelist *l, const struct pvr_pages *p, uint32_t behind)
{
	const struct pvr_share_io *io = l->vm->mmu.pool->io;
	const uint32_t at = l->table + PVR_FREELIST_TABLE + (l->size.most - behind - p->pages) * 4u;

	for (uint32_t i = 0; i < p->pages; i++) {
		io->wr32(io->ctx, at + i * 4u, (uint32_t)(l->io->address(l->io->ctx, p, i) >> 12));
	}
}

/* `pages` more; false: there is no memory, and nothing changed */
static inline bool
pvr_freelist_more(struct pvr_freelist *l, uint32_t pages)
{
	struct pvr_pages *p = &l->back[l->n_back];

	if (l->n_back == PVR_FREELIST_BLOCKS || pages > l->size.most - l->given || !l->io->take(l->io->ctx, p, pages)) {
		return false;
	}
	pvr_freelist_enter(l, p, l->given);
	l->given += pages;
	l->n_back++;
	return true;
}

/* the core's and the firmware's own words, as for a list nobody has used */
static inline void
pvr_freelist_start(struct pvr_freelist *l)
{
	const struct pvr_share_io *io = l->vm->mmu.pool->io;
	const uint64_t table = l->buffer.range.va + PVR_FREELIST_TABLE;

	pvr_share_zero(io, l->table, PVR71_FS_BYTES);
	pvr_share_w64(io, l->table + PVR71_FS_BASE, table + (l->size.most - l->given + l->ready) * 4u);
	io->wr32(io->ctx, l->table + PVR71_FS_TOP, l->given - l->ready - 1);
	pvr_share_zero(io, l->block, PVR71_SZ_FREELIST);
	pvr_share_w64(io, l->block + PVR71_FL_TABLE, table);
	pvr_share_w64(io, l->block + PVR71_FL_STATE, l->buffer.range.va);
	io->wr32(io->ctx, l->block + PVR71_FL_MOST, l->size.most);
	io->wr32(io->ctx, l->block + PVR71_FL_GROW, l->size.grow);
	io->wr32(io->ctx, l->block + PVR71_FL_CURRENT, l->given - l->ready);
	pvr_share_w64(io, l->block + PVR71_FL_ID, l->id);
	io->wr32(io->ctx, l->block + PVR71_FL_READY, l->ready);
}

/*
 * A list made: `block` is where the firmware's part goes, PVR71_SZ_FREELIST bytes the caller has. It can be used once
 * pvr_vm_settled(). 0 or a PVR_MMU_ negative; whichever it was, it ends with pvr_freelist_leave() and _left()
 */
static inline int
pvr_freelist_open(struct pvr_freelist *l, struct pvr_vm *vm, const struct pvr_pages_io *io, uint32_t block,
    const struct pvr_freelist_size *size, uint64_t id)
{
	struct pvr_pool *const pool = vm->mmu.pool;
	int why;

	__builtin_memset(l, 0, sizeof(*l));
	l->io = io;
	l->vm = vm;
	if (!pvr_freelist_size_valid(size) || id == 0 || (id >> 63) != 0) {
		return PVR_MMU_BAD;
	}
	l->size = *size;
	l->block = block;
	l->id = id;
	/* whole pages of the GPU's, which are four of these if they are 16 KiB */
	l->table_pages = ((PVR_FREELIST_TABLE + size->most * 4u + 0x3fffu) & ~0x3fffu) / PVR_POOL_PAGE;
	l->table = pvr_pool_take_at(pool, l->table_pages, 4, vm->mmu.reserved_pa);
	if (l->table == 0 || !pvr_freelist_more(l, size->first)) {
		return PVR_MMU_FULL;
	}
	if ((why = pvr_vm_reserve(vm, &l->buffer, PVR_HEAP_PAGES, l->table_pages * PVR_POOL_PAGE, 0)) != PVR_MMU_OK ||
	    (why = pvr_vm_back(vm, &l->buffer, 0, vm->mmu.reserved_pa + l->table, l->table_pages * PVR_POOL_PAGE, false)) != PVR_MMU_OK) {
		return why;
	}
	l->ready = pvr_freelist_ready(l);
	pvr_freelist_start(l);
	vm->mmu.flush(pool->io->ctx);
	return PVR_MMU_OK;
}

/* the end of it, once the firmware let go of it or never knew it */
static inline void
pvr_freelist_leave(struct pvr_freelist *l)
{
	pvr_vm_unmap(l->vm, &l->buffer);
}

/* true: its memory is given back. false: the core may still find the table */
static inline bool
pvr_freelist_left(struct pvr_freelist *l)
{
	if (!pvr_vm_gone(l->vm, &l->buffer)) {
		return false;
	}
	for (uint32_t i = 0; i < l->n_back; i++) {
		l->io->give(l->io->ctx, &l->back[i]);
	}
	l->n_back = 0;
	if (l->table != 0) {
		(void)pvr_pool_give(l->vm->mmu.pool, l->table, l->table_pages);
		l->table = 0;
	}
	return true;
}

/* the firmware uses the pages kept back and wants more: what it is to be told, PVR71_CMD_LIST_GROWN's four words */
static inline void
pvr_freelist_grow(struct pvr_freelist *l, uint32_t answer[4])
{
	const uint32_t came = l->size.grow != 0 && pvr_freelist_more(l, l->size.grow) ? l->size.grow : 0;

	/* those kept back are in use now, also when there are no others: then the next full list ends in a partial picture */
	l->ready = came != 0 ? pvr_freelist_ready(l) : 0;
	answer[0] = PVR71_VA_UNCACHED | l->block;
	answer[1] = came;
	answer[2] = l->given;
	answer[3] = l->ready;
	l->vm->mmu.flush(l->vm->mmu.pool->io->ctx);
}

/* every entry again, and both states as at the start. The triangles that were in its pages are lost */
static inline void
pvr_freelist_rebuild(struct pvr_freelist *l)
{
	const struct pvr_share_io *io = l->vm->mmu.pool->io;
	uint32_t behind = 0;

	for (uint32_t i = 0; i < l->n_back; i++) {
		pvr_freelist_enter(l, &l->back[i], behind);
		behind += l->back[i].pages;
	}
	l->ready = pvr_freelist_ready(l);
	pvr_freelist_start(l);
	for (uint32_t i = 0; i < 2 && l->targets != 0; i++) {
		const uint32_t flags = l->targets + i * PVR71_SZ_TARGET + PVR71_TG_FLAGS;
		io->wr32(io->ctx, flags, (io->rd32(io->ctx, flags) & ~PVR71_TG_HAS_TRIANGLES) | PVR71_TG_DISCARD);
	}
	l->vm->mmu.flush(io->ctx);
}

#endif /* _HAKIOS_PVR_FREELIST_H_ */
