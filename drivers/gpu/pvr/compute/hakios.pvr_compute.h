/* SPDX-License-Identifier: MIT-0 */
/*
 * Compute jobs of one address space on a PowerVR core: a context, its queue, and the memory a job names that no program
 * has a say in. Plain C with no kernel headers (tools/pvr_user_test.c). A picture's counterpart is hakios.pvr_draw.h.
 *
 * What a job wrote can still be in the GPU's cache when the job is done. The stock driver has the firmware write it back
 * then, once for all jobs that are done by that time, and so does this: pvr_compute_over() says which jobs' memory is as
 * they left it.
 *
 * As with pictures, a context that hung is ended and made again, and no memory of its jobs is free before that end.
 *
 * Sources: Google's dual MIT/GPL kernel module for this core (used under MIT, see NOTICE). Not run on a phone.
 */
#ifndef _HAKIOS_PVR_COMPUTE_H_
#define _HAKIOS_PVR_COMPUTE_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_fwif_71_compute.h"
#include "hakios.pvr_let_go.h"
#include "hakios.pvr_pages.h"
#include "hakios.pvr_queue.h"

/* in the first 16 KiB, which jobs write to; the second are zeros for what nobody uses, and read only */
#define PVR_COMPUTE_STATE       0x1000u
enum pvr_compute_piece { PVR_COMPUTE_STACK, PVR_COMPUTE_ZEROS, PVR_COMPUTE_PIECES };

enum pvr_compute_phase { PVR_COMPUTE_NONE, PVR_COMPUTE_OPEN, PVR_COMPUTE_CONTEXT_GOES, PVR_COMPUTE_LEAVING };

struct pvr_compute {
	enum pvr_compute_phase phase;
	struct pvr_vm *vm;
	const struct pvr_pages_io *io;
	struct pvr_queue queue;
	struct pvr_pages memory;
	struct pvr_buffer piece[PVR_COMPUTE_PIECES];
	struct pvr_let_go go;
	uint32_t over;                          /* jobs whose memory was written back */
	uint32_t writing;                       /* ... and that will be with the command that is out; 0: none is */
	uint32_t slot;                          /* that command's */
};

/* id: what the firmware will name it by. A job can be sent once pvr_vm_settled(). 0 or a PVR_MMU_ negative; whichever it
 * was, it ends with pvr_compute_leave() and _left() */
static inline int
pvr_compute_open(struct pvr_compute *c, struct pvr_vm *vm, const struct pvr_pages_io *io, uint32_t id)
{
	int why = PVR_MMU_OK;

	__builtin_memset(c, 0, sizeof(*c));
	c->vm = vm;
	c->io = io;
	c->phase = PVR_COMPUTE_LEAVING;                 /* till all of it is there */
	if (!io->take(io->ctx, &c->memory, PVR_COMPUTE_PIECES * PVR_PAGES_TOGETHER)) {
		return PVR_MMU_FULL;
	}
	for (uint32_t i = 0; i < PVR_COMPUTE_PIECES && why == PVR_MMU_OK; i++) {
		why = pvr_vm_reserve(vm, &c->piece[i], PVR_HEAP_GENERAL, PVR_PAGES_BYTES, 0);
		if (why == PVR_MMU_OK) {
			why = pvr_pages_map(vm, &c->piece[i], io, &c->memory, i * PVR_PAGES_TOGETHER, i == PVR_COMPUTE_ZEROS);
		}
	}
	if (why != PVR_MMU_OK) {
		return why;
	}
	if (pvr_queue_open(&c->queue, vm->mmu.pool, vm->memctx, PVR71_ENGINE_COMPUTE, id, "scion-compute", vm->mmu.flush) != 0) {
		return PVR_MMU_FULL;
	}
	c->phase = PVR_COMPUTE_OPEN;
	return PVR_MMU_OK;
}

/* list: the address of its blocks (hakios.pvr_cdm.h); flags: PVR71_CJ_GROUP_WAITS, PVR71_CJ_ATOMICS. 0 and the job's number, or a PVR_QUEUE_ negative with nothing sent.
 * The caller rings; the address space has to be settled */
static inline int
pvr_compute_send(struct pvr_compute *c, const struct pvr_share *s, uint64_t list, uint32_t scratch, uint32_t flags,
    const struct pvr_wait *waits, uint32_t n_waits, uint32_t *number)
{
	const uint64_t zeros = c->piece[PVR_COMPUTE_ZEROS].range.va, stack = c->piece[PVR_COMPUTE_STACK].range.va;
	const struct pvr_compute_job job = { .list = list, .stack = stack, .state = stack + PVR_COMPUTE_STATE, .borders = zeros, .yuv = zeros,
		.scratch = scratch, .flags = flags };
	uint32_t body[PVR71_CJ_WORDS];

	if (c->phase != PVR_COMPUTE_OPEN) {
		return PVR_QUEUE_DEAD;
	}
	if (pvr_compute_body(body, &job) != 0) {
		return PVR_QUEUE_BAD;
	}
	return pvr_queue_send(&c->queue, s, PVR71_JOB_COMPUTE, body, PVR71_CJ_WORDS, waits, n_waits, number, c->vm->mmu.flush);
}

/* the jobs that are done counted, and the cache written back for them. true: a command went out, the caller rings */
static inline bool
pvr_compute_look(struct pvr_compute *c, const struct pvr_share *s)
{
	const struct pvr_share_io *io = c->queue.io;
	const uint32_t cmd[2] = { PVR71_VA_UNCACHED | c->queue.context, PVR71_WRITE_BACK_CONTEXT };
	int slot;

	(void)pvr_queue_look(&c->queue);
	if (c->phase != PVR_COMPUTE_OPEN || c->queue.dead) {
		return false;
	}
	if (c->writing != 0 && pvr_kccb_result(io, s, c->slot) != 0) {
		c->over = c->writing;           /* also when it says that it could not: there is nothing more to wait for */
		c->writing = 0;
	}
	if (c->writing != 0 || c->over == c->queue.done) {
		return false;
	}
	slot = pvr_kccb_post(io, s, PVR71_CMD_WRITE_BACK, cmd, 2, 1, c->vm->mmu.flush);
	if (slot < 0) {
		return false;                   /* no room: with the next look */
	}
	c->slot = (uint32_t)slot;
	c->writing = c->queue.done;
	return true;
}

/* the end of it, as pvr_draw_leave() */
static inline void
pvr_compute_leave(struct pvr_compute *c, bool known)
{
	if (c->phase == PVR_COMPUTE_OPEN) {
		c->phase = PVR_COMPUTE_CONTEXT_GOES;
	}
	if (c->phase == PVR_COMPUTE_CONTEXT_GOES && (!known || c->queue.sent == 0)) {
		c->phase = PVR_COMPUTE_LEAVING;
	}
	if (c->phase == PVR_COMPUTE_LEAVING) {
		for (uint32_t i = 0; i < PVR_COMPUTE_PIECES; i++) {
			pvr_vm_unmap(c->vm, &c->piece[i], true);
		}
	}
}

/* ... carried on with: a PVR_LET_GO_ number, as pvr_draw_left() */
static inline int
pvr_compute_left(struct pvr_compute *c, const struct pvr_share *s)
{
	bool gone;

	if (c->phase == PVR_COMPUTE_NONE) {
		return PVR_LET_GO_DONE;
	}
	(void)pvr_queue_look(&c->queue);
	if (c->phase != PVR_COMPUTE_LEAVING) {
		const int why = pvr_let_go(&c->go, c->queue.io, s, PVR71_CLEAN_CONTEXT, c->queue.context, c->vm->mmu.flush);
		if (why == PVR_LET_GO_DONE) {
			pvr_compute_leave(c, false);
		}
		return why == PVR_LET_GO_NEVER ? why : PVR_LET_GO_LATER;
	}
	gone = c->queue.pages == 0 || pvr_queue_close(&c->queue, c->vm->mmu.pool);
	for (uint32_t i = 0; i < PVR_COMPUTE_PIECES; i++) {
		gone = pvr_vm_gone(c->vm, &c->piece[i]) && gone;
	}
	if (!gone) {
		return PVR_LET_GO_LATER;
	}
	if (c->memory.pages != 0) {
		c->io->give(c->io->ctx, &c->memory);
	}
	__builtin_memset(c, 0, sizeof(*c));
	return PVR_LET_GO_DONE;
}

#endif /* _HAKIOS_PVR_COMPUTE_H_ */
