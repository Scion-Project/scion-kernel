/* SPDX-License-Identifier: MIT-0 */
/*
 * The first program the Pixel 10's GPU runs for this kernel: a shader that stores one value in memory
 * (hakios.pvr_store_job.h), sent through a queue of its own, and the memory looked at afterwards. Behind
 * hakios.lga_gpu_work.h's queues. Plain C with no kernel headers (tools/lga_gpu_work_test.c).
 *
 * The value is wrong before, right after, and nothing beside it changes: only then did the shader run, with the
 * address and the value it was given, through the page tables made here. "The firmware says it is done" is not enough.
 *
 * Sources: see the pieces. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_GPU_COMPUTE_H_
#define _HAKIOS_LGA_GPU_COMPUTE_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.lga_gpu_work.h"
#include "hakios.pvr_store_job.h"

#define LGA_GPU_COMPUTE_VALUE   0x1a7e57ed5c102ab1ull
#define LGA_GPU_COMPUTE_BEFORE  0xa5a5a5a5u
#define LGA_GPU_COMPUTE_TARGET  0x1238u         /* in its page */
#define LGA_GPU_COMPUTE_AROUND  0x100u          /* bytes before and behind it that are looked at */

/* the memory of the job, each piece a page in its heap */
enum lga_gpu_piece { LGA_GPU_SHADERS, LGA_GPU_PROGRAMS, LGA_GPU_LIST, LGA_GPU_RESULT, LGA_GPU_PIECES };

struct lga_gpu_compute {
	struct pvr_buffer buffer[LGA_GPU_PIECES];
	struct pvr_store_seen seen[LGA_GPU_PIECES];
	uint32_t memory, pages;
	bool busy;                              /* the GPU may still write to it, or has it in its cache */
	uint32_t found[2];                      /* what was at the target at the end */
	uint32_t ms;
};

static inline const char *
lga_gpu_compute_map(struct lga_gpu_work *w, struct lga_gpu_compute *c)
{
	static const enum pvr_heap_kind kind[LGA_GPU_PIECES] = { PVR_HEAP_USC, PVR_HEAP_PDS, PVR_HEAP_GENERAL, PVR_HEAP_GENERAL };
	uint64_t at;

	c->pages = (LGA_GPU_PIECES + 1) * (LGA_GPU_TEST_PAGE / PVR_POOL_PAGE);
	c->memory = pvr_pool_take(&w->pool, c->pages);
	if (c->memory == 0) {
		return "no room for a shader's memory";
	}
	at = (LGA_GPU_FW_PA + c->memory + LGA_GPU_TEST_PAGE - 1) & ~(uint64_t)(LGA_GPU_TEST_PAGE - 1);
	for (uint32_t i = 0; i < LGA_GPU_PIECES; i++, at += LGA_GPU_TEST_PAGE) {
		if (pvr_vm_reserve(&w->vm, &c->buffer[i], kind[i], LGA_GPU_TEST_PAGE, 0) != PVR_MMU_OK ||
		    pvr_vm_back(&w->vm, &c->buffer[i], 0, at, LGA_GPU_TEST_PAGE, 0) != PVR_MMU_OK) {
			return "a shader's memory could not be mapped";
		}
		c->seen[i] = (struct pvr_store_seen){ (uint32_t)(at - LGA_GPU_FW_PA), c->buffer[i].range.va };
	}
	return lga_gpu_work_settle(w);
}

/* only when no job uses it any more */
static inline const char *
lga_gpu_compute_unmap(struct lga_gpu_work *w, struct lga_gpu_compute *c)
{
	const char *why;

	for (uint32_t i = 0; i < LGA_GPU_PIECES; i++) {
		pvr_vm_unmap(&w->vm, &c->buffer[i], true);
	}
	if ((why = lga_gpu_work_settle(w)) != NULL) {
		return why;
	}
	for (uint32_t i = 0; i < LGA_GPU_PIECES; i++) {
		if (!pvr_vm_release(&w->vm, &c->buffer[i])) {
			return "a shader's memory could not be given back";
		}
	}
	if (pvr_pool_give(&w->pool, c->memory, c->pages) != 0) {
		return "a shader's memory was not the pool's";
	}
	c->memory = 0;
	return NULL;
}

/* the queue there is, or a new one, and what an earlier run that went wrong left behind given back */
static inline const char *
lga_gpu_compute_ready(struct lga_gpu_work *w, struct lga_gpu_compute *c)
{
	struct pvr_queue *q = &w->queue[LGA_GPU_COMPUTE];

	if (q->pages != 0 && q->dead) {
		return "the queue for shaders is dead until the GPU is restarted";
	}
	if (q->pages == 0) {
		c->busy = false;        /* new, or behind a restart: nothing of before runs any more */
		if (pvr_queue_open(q, &w->pool, w->vm.memctx, PVR71_ENGINE_COMPUTE, LGA_GPU_COMPUTE + 1, "scion-compute", w->hw->boot->flush) != 0) {
			return "no room for a queue for shaders";
		}
	}
	if (c->busy) {
		return "an earlier shader's memory is still in use";
	}
	return c->memory == 0 ? NULL : lga_gpu_compute_unmap(w, c);
}

/* job `number` waited for, then what it wrote brought from the GPU's cache to memory */
static inline const char *
lga_gpu_compute_finish(struct lga_gpu_work *w, struct lga_gpu_compute *c, uint32_t number)
{
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	struct pvr_queue *q = &w->queue[LGA_GPU_COMPUTE];
	const uint32_t written[2] = { PVR71_VA_UNCACHED | q->context, PVR71_WRITE_BACK_CONTEXT };
	const uint64_t start = w->hw->now_ms(hw->share.ctx);
	int slot = -1, answer;

	for (c->ms = 0; ; c->ms = lga_gpu_work_since(w, start)) {
		if (!lga_gpu_work_listen(w)) {
			return "the firmware had trouble with the shader";
		}
		(void)pvr_queue_look(q);
		if (slot < 0 && pvr_queue_job(q, number) == PVR_JOB_DONE && pvr_ring_drained(&q->ring)) {
			slot = pvr_kccb_post(&hw->share, &w->boot->share, PVR71_CMD_WRITE_BACK, written, 2, 1, hw->flush);
			if (slot < 0) {
				return "no room for the command to write the cache back";
			}
			hw->ring(hw->share.ctx);
		}
		answer = slot < 0 ? 0 : pvr_kccb_result(&hw->share, &w->boot->share, (uint32_t)slot);
		if (answer > 0) {
			c->busy = false;
			return NULL;
		}
		if (answer < 0) {
			return "the GPU's cache was not written back";
		}
		if (c->ms >= LGA_GPU_JOB_MS) {
			return slot < 0 ? "the shader did not finish: left with the firmware" : "the GPU's cache was not written back in time";
		}
		w->hw->nap(hw->share.ctx);
	}
}

/* the target holds the value, and nothing around it anything new */
static inline const char *
lga_gpu_compute_check(const struct lga_gpu_work *w, struct lga_gpu_compute *c)
{
	const struct pvr_share_io *io = &w->hw->boot->share;
	const uint32_t target = c->seen[LGA_GPU_RESULT].off + LGA_GPU_COMPUTE_TARGET;

	c->found[0] = io->rd32(io->ctx, target);
	c->found[1] = io->rd32(io->ctx, target + 4);
	if (c->found[0] == LGA_GPU_COMPUTE_BEFORE && c->found[1] == LGA_GPU_COMPUTE_BEFORE) {
		return "the shader is said to be done, and wrote nothing";
	}
	if (c->found[0] != (uint32_t)LGA_GPU_COMPUTE_VALUE || c->found[1] != (uint32_t)(LGA_GPU_COMPUTE_VALUE >> 32)) {
		return "the shader wrote something else than it was given";
	}
	for (uint32_t i = 4; i <= LGA_GPU_COMPUTE_AROUND; i += 4) {
		if (io->rd32(io->ctx, target - i) != LGA_GPU_COMPUTE_BEFORE || io->rd32(io->ctx, target + 4 + i) != LGA_GPU_COMPUTE_BEFORE) {
			return "the shader wrote beside its target";
		}
	}
	return NULL;
}

/* behind lga_gpu_work_queues(), with the same `c` every time, zeros at first. What was mapped stays after a failure, a
 * job may still use it: the next run gives it back when it can */
static inline const char *
lga_gpu_compute_run(struct lga_gpu_work *w, struct lga_gpu_compute *c)
{
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	const struct pvr_share_io *io = &hw->share;
	struct pvr_queue *q = &w->queue[LGA_GPU_COMPUTE];
	uint32_t body[PVR71_CJ_WORDS], number;
	const char *why;

	if ((why = lga_gpu_compute_ready(w, c)) != NULL) {
		return why;
	}
	__builtin_memset(c, 0, sizeof(*c));
	if ((why = lga_gpu_compute_map(w, c)) != NULL) {
		return why;
	}
	for (uint32_t i = 0; i < LGA_GPU_TEST_PAGE; i += 4) {
		io->wr32(io->ctx, c->seen[LGA_GPU_RESULT].off + i, LGA_GPU_COMPUTE_BEFORE);
	}
	if (pvr_store_job(io, &c->seen[LGA_GPU_SHADERS], &c->seen[LGA_GPU_PROGRAMS], &c->seen[LGA_GPU_LIST],
	    c->seen[LGA_GPU_RESULT].va + LGA_GPU_COMPUTE_TARGET, LGA_GPU_COMPUTE_VALUE, 8, body) != 0) {
		return "the shader's job could not be made";
	}
	hw->flush(io->ctx);
	if (!lga_gpu_work_listen(w) || !pvr_vm_settled(&w->vm) ||
	    pvr_queue_send(q, &w->boot->share, PVR71_JOB_COMPUTE, body, PVR71_CJ_WORDS, NULL, 0, &number, hw->flush) != 0) {
		return "the shader's job could not be sent";
	}
	c->busy = true;
	hw->ring(io->ctx);
	if ((why = lga_gpu_compute_finish(w, c, number)) != NULL || (why = lga_gpu_compute_check(w, c)) != NULL) {
		return why;
	}
	return lga_gpu_compute_unmap(w, c);
}

#endif /* _HAKIOS_LGA_GPU_COMPUTE_H_ */
