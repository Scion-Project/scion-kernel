/* SPDX-License-Identifier: MIT-0 */
/*
 * An address space on a PowerVR core: page tables (hakios.pvr_mmu.h), the heaps buffers get their addresses from
 * (hakios.pvr_heap.h), the block the firmware knows it by, and the rule that makes taking memory away safe.
 * Plain C with no kernel headers (tools/pvr_mmu_test.c).
 *
 * The rule. The GPU remembers what it read from page tables. A change to them holds only once the firmware has been
 * told to forget, has done it, and has written the number it was given with that command. So here:
 *   work may be sent for an address space only when every change to it is known to hold   pvr_vm_settled()
 *   memory that was unmapped goes back to its owner, and its address to the heap, not before   pvr_vm_release()
 * A firmware that does not answer in time has not forgotten: the memory stays taken until it does or the core lost its power.
 *
 * The GPU's cache is behind the page tables and knows only where memory is: a line written there and not yet out would be
 * written over whatever the memory's next owner has there, and one read would be read again by a job of that owner's. So the
 * cache is written out and emptied too before memory goes back, when no job is left that could still use it   pvr_vm_drop()
 *
 * When that is so is the queue's business (hakios.pvr_queue.h), and the caller's.
 */
#ifndef _HAKIOS_PVR_VM_H_
#define _HAKIOS_PVR_VM_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_fwif_71_job.h"
#include "hakios.pvr_fwif_71_render.h"
#include "hakios.pvr_heap.h"
#include "hakios.pvr_kccb.h"
#include "hakios.pvr_mmu.h"

/* one for the core: the "forget" commands, counted, and the word the firmware writes each one's number to */
struct pvr_forget {
	const struct pvr_share_io *io;
	uint32_t word;                  /* an offset in the reserved range */
	uint32_t sent;
	bool drop;                      /* the next has the GPU's cache emptied before it */
};

enum pvr_heap_kind {
	PVR_HEAP_GENERAL, PVR_HEAP_PDS, PVR_HEAP_USC,           /* these three no job does without */
	PVR_HEAP_LISTS, PVR_HEAP_RECORDS, PVR_HEAP_STATES,
	PVR_HEAP_KEEPS, PVR_HEAP_PAGES,                         /* the sorting unit's: never a program's to ask for */
	PVR_HEAPS
};

struct pvr_vm {
	struct pvr_mmu mmu;
	struct pvr_heap heap[PVR_HEAPS];
	uint32_t shift[PVR_HEAPS];      /* the GPU's page size in each; 0: not one this builds tables for */
	uint32_t memctx;                /* the firmware's block, an offset in the reserved range */
	struct pvr_forget *forget;
	uint32_t holds_after;           /* the "forget" that makes the last change hold */
};

enum pvr_buffer_state { PVR_BUFFER_NONE, PVR_BUFFER_MAPPED, PVR_BUFFER_LEAVING };

struct pvr_buffer {
	struct pvr_range range;         /* its address, once pvr_vm_reserve() gave one */
	enum pvr_heap_kind kind;
	enum pvr_buffer_state state;
	uint32_t gone_after;            /* leaving: the "forget" after which nothing remembers it */
};

static inline int
pvr_forget_init(struct pvr_forget *f, struct pvr_pool *pool)
{
	*f = (struct pvr_forget){ .io = pool->io, .word = pvr_pool_take(pool, 1) };
	return f->word != 0 ? 0 : -1;
}

/* the command sent, behind one for the cache when that is to be emptied: the firmware takes them in order, so the number
 * answers for both. The slot it is in, or pvr_kccb_post()'s negative with nothing counted. The caller rings */
static inline int
pvr_forget_send(struct pvr_forget *f, const struct pvr_share *s, void (*flush)(void *ctx))
{
	const uint32_t cmd[3] = { PVR71_FORGET_ALL, PVR71_VA_UNCACHED | f->word, f->sent + 1 };
	const uint32_t all[6] = { 0, PVR71_WRITE_BACK_DROP };   /* of no context, and no address: everything */
	int slot;

	if (f->drop && (slot = pvr_kccb_post(f->io, s, PVR71_CMD_WRITE_BACK, all, 6, 0, flush)) < 0) {
		return slot;
	}
	slot = pvr_kccb_post(f->io, s, PVR71_CMD_FORGET, cmd, 3, 0, flush);
	if (slot >= 0) {
		f->sent++;
		f->drop = false;
	}
	return slot;
}

/* has the firmware done number `n`? 1, 0: not yet, -1: the word holds a number never sent */
static inline int
pvr_forget_done(const struct pvr_forget *f, uint32_t n)
{
	const uint32_t done = f->io->rd32(f->io->ctx, f->word);

	if ((int32_t)(f->sent - done) < 0) {
		return -1;
	}
	return (int32_t)(done - n) >= 0;
}

/* does anything wait for one more, in this address space or for the cache */
static inline bool
pvr_forget_wanted(const struct pvr_forget *f, uint32_t holds_after)
{
	return f->drop || (int32_t)(holds_after - f->sent) > 0;
}

/* the core was without power: it remembers nothing, and the commands not answered never will be */
static inline void
pvr_forget_power_lost(struct pvr_forget *f)
{
	f->sent++;                      /* also for what was changed since the last command */
	f->drop = false;
	f->io->wr32(f->io->ctx, f->word, f->sent);
}

/* ranges: the core's four page size registers as read. guarded: the firmware takes a second catalogue (PVR71_OD_FW_TWO).
 * PVR_MMU_BAD: a heap that is needed has a page size this does not build */
static inline int
pvr_vm_init(struct pvr_vm *vm, struct pvr_pool *pool, struct pvr_forget *forget, uint64_t reserved_pa,
    const uint64_t ranges[PVR_MMU_RANGES], bool guarded, void (*flush)(void *ctx))
{
	static const uint64_t base[PVR_HEAPS] = { PVR_HEAP_GENERAL_BASE, PVR_HEAP_PDS_BASE, PVR_HEAP_USC_BASE, PVR_HEAP_LISTS_BASE,
		PVR_HEAP_RECORDS_BASE, PVR_HEAP_STATES_BASE, PVR_MMU_KEEPS_BASE, PVR_MMU_PAGES_BASE };
	static const uint64_t size[PVR_HEAPS] = { PVR_HEAP_GENERAL_SIZE, PVR_HEAP_PDS_SIZE, PVR_HEAP_USC_SIZE, PVR_HEAP_LISTS_SIZE,
		PVR_HEAP_RECORDS_SIZE, PVR_HEAP_STATES_SIZE, PVR_MMU_PM_SIZE, PVR_MMU_PM_SIZE };
	int why;

	__builtin_memset(vm, 0, sizeof(*vm));
	vm->forget = forget;
	for (uint32_t i = 0; i < PVR_HEAPS; i++) {
		vm->shift[i] = pvr_mmu_shift(ranges, base[i], size[i]);
		if (vm->shift[i] != 12 && vm->shift[i] != 14) {
			vm->shift[i] = 0;
			if (i <= PVR_HEAP_USC) {
				return PVR_MMU_BAD;
			}
		}
		pvr_heap_init(&vm->heap[i], base[i], size[i], 1ull << 14);      /* addresses by the kernel's pages, whichever the GPU's */
	}
	if ((why = pvr_mmu_init(&vm->mmu, pool, reserved_pa, guarded, flush)) != PVR_MMU_OK) {
		return why;
	}
	vm->memctx = pvr_pool_take(pool, 1);
	if (vm->memctx == 0) {
		pvr_mmu_destroy(&vm->mmu);
		return PVR_MMU_FULL;
	}
	pvr_share_w64(pool->io, vm->memctx + PVR71_MC_ROOT_PA, reserved_pa + vm->mmu.root);
	if (guarded) {
		pvr_share_w64(pool->io, vm->memctx + PVR71_MC_ROOT_PAGES_PA, reserved_pa + vm->mmu.guarded);
	}
	pool->io->wr32(pool->io->ctx, vm->memctx + PVR71_MC_REGISTER_SET, PVR71_MC_NO_SET);
	flush(pool->io->ctx);
	vm->holds_after = forget->sent;
	return PVR_MMU_OK;
}

/* an address for `size` bytes, nothing behind it yet. b: zeroed, or released */
static inline int
pvr_vm_reserve(struct pvr_vm *vm, struct pvr_buffer *b, enum pvr_heap_kind kind, uint64_t size, uint64_t align)
{
	if (b->state != PVR_BUFFER_NONE || (uint32_t)kind >= PVR_HEAPS || vm->shift[kind] == 0) {
		return PVR_MMU_BAD;
	}
	if (pvr_heap_take(&vm->heap[kind], &b->range, size, align) != 0) {
		return PVR_MMU_FULL;
	}
	b->kind = kind;
	b->state = PVR_BUFFER_MAPPED;
	return PVR_MMU_OK;
}

/* a piece of the buffer's memory put behind its address. Holds once pvr_vm_settled() */
static inline int
pvr_vm_back(struct pvr_vm *vm, const struct pvr_buffer *b, uint64_t off, uint64_t pa, uint64_t len, bool read_only)
{
	if (b->state != PVR_BUFFER_MAPPED || off > b->range.size || len > b->range.size - off) {
		return PVR_MMU_BAD;
	}
	vm->holds_after = vm->forget->sent + 1;
	return pvr_mmu_map(&vm->mmu, b->range.va + off, pa, len, vm->shift[b->kind],
	    b->kind >= PVR_HEAP_KEEPS ? PVR_MMU_CORE : read_only ? PVR_MMU_READS : PVR_MMU_ANY);
}

/* no page of it mapped any more; its memory and address stay taken until pvr_vm_release(). idle: no job is left that could
 * use it. If not, pvr_vm_drop() once none is */
static inline void
pvr_vm_unmap(struct pvr_vm *vm, struct pvr_buffer *b, bool idle)
{
	if (b->state != PVR_BUFFER_MAPPED) {
		return;
	}
	(void)pvr_mmu_unmap(&vm->mmu, b->range.va, b->range.size, vm->shift[b->kind]);
	b->gone_after = vm->holds_after = vm->forget->sent + 1;
	b->state = PVR_BUFFER_LEAVING;
	vm->forget->drop |= idle;
}

/* the last job that could use what was unmapped is over, and the page tables are forgotten: nothing of it gets into the
 * cache any more. Now what is there goes. False: not yet forgotten */
static inline bool
pvr_vm_drop(struct pvr_vm *vm, struct pvr_buffer *b)
{
	if (b->state != PVR_BUFFER_LEAVING || pvr_forget_done(vm->forget, b->gone_after) != 1) {
		return false;
	}
	b->gone_after = vm->forget->sent + 1;           /* work may go on: no page table changed */
	vm->forget->drop = true;
	return true;
}

/* true: the GPU cannot reach it, the memory is the caller's again. false: not yet, or never unmapped */
static inline bool
pvr_vm_release(struct pvr_vm *vm, struct pvr_buffer *b)
{
	if (b->state != PVR_BUFFER_LEAVING || pvr_forget_done(vm->forget, b->gone_after) != 1) {
		return false;
	}
	(void)pvr_heap_give(&vm->heap[b->kind], &b->range);
	*b = (struct pvr_buffer){ .state = PVR_BUFFER_NONE };
	return true;
}

/* ... or it never had an address */
static inline bool
pvr_vm_gone(struct pvr_vm *vm, struct pvr_buffer *b)
{
	return b->state == PVR_BUFFER_NONE || pvr_vm_release(vm, b);
}

/* does every change so far hold: may work that uses this address space be sent */
static inline bool
pvr_vm_settled(const struct pvr_vm *vm)
{
	return pvr_forget_done(vm->forget, vm->holds_after) == 1;
}

/* true when it is gone. false: buffers are left in it, or a change does not hold yet. No context of it may be left */
static inline bool
pvr_vm_destroy(struct pvr_vm *vm)
{
	for (uint32_t i = 0; i < PVR_HEAPS; i++) {
		if (vm->heap[i].first != NULL) {
			return false;
		}
	}
	if (!pvr_vm_settled(vm)) {
		return false;
	}
	(void)pvr_pool_give(vm->mmu.pool, vm->memctx, 1);
	pvr_mmu_destroy(&vm->mmu);
	vm->memctx = 0;
	return true;
}

#endif /* _HAKIOS_PVR_VM_H_ */
