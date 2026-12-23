/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's GPU given memory and work, once its firmware runs (hakios.lga_gpu_boot.h): the pieces of
 * drivers/gpu/pvr put together, and what has to be seen of each before the next is tried. Plain C with no kernel
 * headers (tools/lga_gpu_work_test.c, tools/lga-gpu-work-test.sh).
 *
 *   lga_gpu_work_memory()    an address space made: a buffer mapped, found by the tables at the right memory, the
 *                            firmware told to forget and seen to have done it; unmapped again the same way
 *   lga_gpu_work_queues()    two queues, and jobs that wait for each other across them
 *   lga_gpu_work_restart()   the firmware stopped and started again, the address space kept, new queues, jobs again
 *   lga_gpu_work_listen()    the firmware's messages read and acted on. In every wait here, and before every send
 *   struct lga_gpu_guests    who else has contexts in the firmware (hakios.lga_gpu_clients.h), told of every reset
 *
 * The jobs are empty ones: the firmware reads them, waits at their fences and writes their numbers, and the GPU's
 * engines do nothing. They show that work is taken, ordered and said to be done. The first that makes the GPU itself
 * do something is hakios.lga_gpu_compute.h's.
 *
 * Sources: see the pieces. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_GPU_WORK_H_
#define _HAKIOS_LGA_GPU_WORK_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.lga_gpu_boot.h"
#include "hakios.pvr_lists.h"
#include "hakios.pvr_queue.h"
#include "hakios.pvr_recovery.h"
#include "hakios.pvr_vm.h"

#define LGA_GPU_FORGET_MS       1000u
#define LGA_GPU_JOB_MS          1000u
#define LGA_GPU_SETTLE_MS       200u            /* the firmware resets the hardware in this, and is left alone meanwhile */
#define LGA_GPU_TEST_PAGE       0x4000u
#define LGA_GPU_TEST_PAGES      4u
#define LGA_GPU_EMPTY_QUEUES    2u              /* the two for empty jobs */
#define LGA_GPU_COMPUTE         2u              /* and one for shaders (hakios.lga_gpu_compute.h) */
#define LGA_GPU_QUEUES          3u

struct lga_gpu_work_hw {
	const struct lga_gpu_boot_hw *boot;
	uint64_t (*reg64)(void *ctx, uint32_t off);             /* one of the core's registers read */
	uint64_t (*now_ms)(void *ctx);
	void (*nap)(void *ctx);                                 /* until the firmware may have news, a millisecond at most */
	void (*heard)(void *ctx, const struct pvr_fwmsg *m);    /* said in the log */
};

/* both under the lock that is around everything here, or NULL */
struct lga_gpu_guests {
	/* the context `id` was reset, or all were. culprit: the one whose job was the reason, or 0 */
	void (*reset)(void *ctx, bool everyone, uint32_t id, uint32_t culprit);
	/* behind a reset of everyone: the firmware is a new one that knows no context */
	void (*restarted)(void *ctx);
	void *ctx;
};

struct lga_gpu_work {
	const struct lga_gpu_work_hw *hw;
	struct lga_gpu_boot_state *boot;
	struct pvr_pool pool;
	struct pvr_forget forget;
	struct pvr_vm vm;
	struct pvr_queue queue[LGA_GPU_QUEUES];
	struct pvr_recovery recovery;
	struct pvr_lists lists;                 /* of free pages for triangles, everybody's */
	struct lga_gpu_guests guests;
	uint32_t culprit;                       /* the context whose job the reset under way is because of, or 0 */
	uint64_t ranges[PVR_MMU_RANGES];
	bool guarded;                           /* the firmware takes a second catalogue */
	uint32_t heard, failed;                 /* messages, and jobs given up on */
	uint32_t forget_ms, jobs_ms;            /* how long the last of each took */
	const char *why;                        /* the last restart that failed, in words */
};

/* by the clock, not by counting naps: an interrupt ends one early */
static inline uint32_t
lga_gpu_work_since(const struct lga_gpu_work *w, uint64_t start)
{
	return (uint32_t)(w->hw->now_ms(w->hw->boot->share.ctx) - start);
}

static inline void
lga_gpu_work_kill(struct lga_gpu_work *w, bool everyone, uint32_t id)
{
	for (uint32_t i = 0; i < LGA_GPU_QUEUES; i++) {
		if (w->queue[i].pages != 0 && (everyone || w->queue[i].id == id)) {
			w->failed += pvr_queue_kill(&w->queue[i]);
		}
	}
	if (w->guests.reset != NULL) {
		w->guests.reset(w->guests.ctx, everyone, id, w->culprit);
	}
	w->culprit = 0;
	w->hw->boot->flush(w->hw->boot->share.ctx);
}

/* the firmware stopped, the core off and on, started, asked how it is. The page tables stay: they are this side's */
static inline bool
lga_gpu_work_again(struct lga_gpu_work *w, bool answers)
{
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	const uint32_t end = w->boot->share.end;

	if ((w->why = lga_gpu_boot_stop(hw, w->boot, answers)) != NULL ||
	    (w->why = lga_gpu_boot_start(hw, w->boot)) != NULL ||
	    (w->why = lga_gpu_boot_health(hw, w->boot)) != NULL) {
		return false;
	}
	if (w->boot->share.end != end || w->boot->trouble != 0) {
		w->why = w->boot->trouble != 0 ? "the firmware had trouble again while it started" :
		    "the memory shared with the firmware came out differently";
		return false;
	}
	pvr_forget_power_lost(&w->forget);
	if (w->guests.restarted != NULL) {
		w->guests.restarted(w->guests.ctx);
	}
	hw->flush(hw->share.ctx);
	return true;
}

/* what hakios.pvr_recovery.h asks for, done, until it asks for nothing more */
static inline void
lga_gpu_work_act(struct lga_gpu_work *w, enum pvr_action action)
{
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	bool ok;

	while (action != PVR_DO_NOTHING) {
		switch (action) {
		case PVR_DO_MEND_ONE:
		case PVR_DO_MEND_ALL:
			lga_gpu_work_kill(w, action == PVR_DO_MEND_ALL, w->recovery.context);
			hw->wait_ms(hw->share.ctx, LGA_GPU_SETTLE_MS);
			ok = lga_gpu_boot_health(hw, w->boot) == NULL;
			action = pvr_recovery_mended(&w->recovery, ok, hw->share.rd32(hw->share.ctx, w->boot->share.sysdata + PVR71_SD_STATE));
			break;
		case PVR_DO_RESTART:
			lga_gpu_work_kill(w, true, 0);
			action = pvr_recovery_restarted(&w->recovery, lga_gpu_work_again(w, false));
			break;
		default:
			lga_gpu_work_kill(w, true, 0);
			return;
		}
	}
}

/* true: nothing happened that whoever waits would have to give up for */
static inline bool
lga_gpu_work_listen(struct lga_gpu_work *w)
{
	const struct pvr_share_io *io = &w->hw->boot->share;
	const uint32_t generation = w->recovery.generation, mends = w->recovery.mends;
	struct pvr_fwmsg m;
	int got;

	/* no more than the ring holds in one go: a firmware that never stops talking is not listened to for ever */
	for (uint32_t i = 0; i < 1u << PVR71_FWCCB_LOG2 && w->boot->running; i++) {
		got = pvr_fwmsg_take(io, &w->boot->share, &m, w->hw->boot->flush);
		if (got == 0) {
			break;
		}
		if (got < 0) {
			lga_gpu_work_act(w, pvr_recovery_restart(&w->recovery));
			break;
		}
		w->heard++;
		w->culprit = pvr_fwmsg_culprit(&m);
		switch (pvr_lists_message(&w->lists, io, &w->boot->share, &m, w->hw->boot->flush)) {
		case PVR_LISTS_ANSWERED:
			w->hw->boot->ring(io->ctx);
			continue;
		case PVR_LISTS_LOST:
			lga_gpu_work_act(w, pvr_recovery_restart(&w->recovery));
			continue;
		case PVR_LISTS_NOT_MINE:
			break;
		}
		w->hw->heard(io->ctx, &m);
		lga_gpu_work_act(w, pvr_recovery_message(&w->recovery, &m, w->hw->now_ms(io->ctx)));
	}
	return pvr_recovery_may_send(&w->recovery) && w->recovery.generation == generation && w->recovery.mends == mends;
}

/* the firmware told to forget what changed in page tables, and waited for. NULL when every change holds */
static inline const char *
lga_gpu_work_settle(struct lga_gpu_work *w)
{
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	const uint64_t start = w->hw->now_ms(hw->share.ctx);

	if (!lga_gpu_work_listen(w)) {
		return "the firmware had trouble before it could be told to forget";
	}
	if (pvr_forget_send(&w->forget, &w->boot->share, hw->flush) < 0) {
		return "no room for the command to forget";
	}
	hw->ring(hw->share.ctx);
	for (w->forget_ms = 0; !pvr_vm_settled(&w->vm); w->forget_ms = lga_gpu_work_since(w, start)) {
		if (!lga_gpu_work_listen(w)) {
			return "the firmware had trouble instead of forgetting";
		}
		if (w->forget_ms >= LGA_GPU_FORGET_MS) {
			return "the firmware did not say that it forgot: what was mapped stays taken";
		}
		w->hw->nap(hw->share.ctx);
	}
	return NULL;
}

/* only behind a lga_gpu_boot_health() that returned NULL */
static inline const char *
lga_gpu_work_memory(struct lga_gpu_work *w, const struct lga_gpu_work_hw *hw, struct lga_gpu_boot_state *boot)
{
	struct pvr_buffer b = { .state = PVR_BUFFER_NONE };
	const uint32_t pages = (LGA_GPU_TEST_PAGES + 1) * (LGA_GPU_TEST_PAGE / PVR_POOL_PAGE);
	const char *why = NULL;
	uint32_t memory, at;

	__builtin_memset(w, 0, sizeof(*w));     /* not by assignment: it is too large for a kernel's stack */
	w->hw = hw;
	w->boot = boot;
	pvr_recovery_up(&w->recovery);
	for (uint32_t i = 0; i < PVR_MMU_RANGES; i++) {
		w->ranges[i] = hw->reg64(hw->boot->share.ctx, PVR_CR_MMU_RANGE + 8 * i);
	}
	if (pvr_pool_init(&w->pool, &hw->boot->share, boot->share.end) != 0 || pvr_forget_init(&w->forget, &w->pool) != 0) {
		return "nothing left of the GPU's reserved memory for page tables";
	}
	w->guarded = (hw->boot->share.rd32(hw->boot->share.ctx, boot->share.osdata + PVR71_OD_FIRMWARE) & PVR71_OD_FW_TWO) != 0;
	switch (pvr_vm_init(&w->vm, &w->pool, &w->forget, LGA_GPU_FW_PA, w->ranges, w->guarded, hw->boot->flush)) {
	case PVR_MMU_OK:
		break;
	case PVR_MMU_BAD:
		return "the GPU's page size is not one this builds tables for, or not the same all over a heap";
	default:
		return "no room for an address space";
	}
	memory = pvr_pool_take(&w->pool, pages);
	if (memory == 0 || pvr_vm_reserve(&w->vm, &b, PVR_HEAP_GENERAL, LGA_GPU_TEST_PAGES * LGA_GPU_TEST_PAGE, 0) != PVR_MMU_OK) {
		return "no room for a buffer to try";
	}
	at = (uint32_t)(((LGA_GPU_FW_PA + memory + LGA_GPU_TEST_PAGE - 1) & ~(uint64_t)(LGA_GPU_TEST_PAGE - 1)) - LGA_GPU_FW_PA);
	/* its pages in the opposite order, so that a table that only looks right shows */
	for (uint32_t i = 0; i < LGA_GPU_TEST_PAGES; i++) {
		if (pvr_vm_back(&w->vm, &b, i * LGA_GPU_TEST_PAGE,
		    LGA_GPU_FW_PA + at + (LGA_GPU_TEST_PAGES - 1 - i) * LGA_GPU_TEST_PAGE, LGA_GPU_TEST_PAGE, 0) != PVR_MMU_OK) {
			return "a page could not be mapped";
		}
	}
	for (uint32_t i = 0; i < LGA_GPU_TEST_PAGES; i++) {
		if (pvr_mmu_walk(&w->vm.mmu, b.range.va + i * LGA_GPU_TEST_PAGE + 0x123, w->vm.shift[PVR_HEAP_GENERAL]) !=
		    LGA_GPU_FW_PA + at + (LGA_GPU_TEST_PAGES - 1 - i) * LGA_GPU_TEST_PAGE + 0x123) {
			return "the page tables do not lead where they were pointed";
		}
	}
	if ((why = lga_gpu_work_settle(w)) != NULL) {
		return why;
	}
	pvr_vm_unmap(&w->vm, &b, true);
	if (pvr_vm_release(&w->vm, &b)) {
		return "memory was given back before the GPU had forgotten it";
	}
	if ((why = lga_gpu_work_settle(w)) != NULL) {
		return why;
	}
	if (!pvr_vm_release(&w->vm, &b) || pvr_pool_give(&w->pool, memory, pages) != 0) {
		return "the buffer could not be given back";
	}
	return NULL;
}

/* one job in queue `q`, behind `wait`'s when that has a queue; sent and announced */
static inline bool
lga_gpu_work_send(struct lga_gpu_work *w, uint32_t q, struct pvr_wait wait, uint32_t *number)
{
	const struct lga_gpu_boot_hw *hw = w->hw->boot;

	if (!lga_gpu_work_listen(w) || !pvr_vm_settled(&w->vm) ||
	    pvr_queue_send(&w->queue[q], &w->boot->share, PVR71_JOB_NOTHING, NULL, 0, &wait, wait.queue != NULL, number, hw->flush) != 0) {
		return false;
	}
	hw->ring(hw->share.ctx);
	return true;
}

/* behind lga_gpu_work_memory(), or a restart */
static inline const char *
lga_gpu_work_queues(struct lga_gpu_work *w)
{
	static const char *const name[LGA_GPU_EMPTY_QUEUES] = { "scion-a", "scion-b" };
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	struct pvr_queue *a = &w->queue[0], *b = &w->queue[1];
	uint32_t a1, a2, a3, b1;
	uint64_t start;

	for (uint32_t i = 0; i < LGA_GPU_EMPTY_QUEUES; i++) {
		if (w->queue[i].pages != 0 && !pvr_queue_close(&w->queue[i], &w->pool)) {
			return "an old queue is still in use";
		}
		if (pvr_queue_open(&w->queue[i], &w->pool, w->vm.memctx, PVR71_ENGINE_NONE, i + 1, name[i], hw->flush) != 0) {
			return "no room for a queue";
		}
	}
	if (!lga_gpu_work_send(w, 0, (struct pvr_wait){ NULL, 0 }, &a1) ||
	    !lga_gpu_work_send(w, 0, (struct pvr_wait){ NULL, 0 }, &a2) ||
	    !lga_gpu_work_send(w, 1, (struct pvr_wait){ a, a2 }, &b1) ||
	    !lga_gpu_work_send(w, 0, (struct pvr_wait){ b, b1 }, &a3)) {
		return "a job could not be sent";
	}
	start = w->hw->now_ms(hw->share.ctx);
	for (w->jobs_ms = 0; ; w->jobs_ms = lga_gpu_work_since(w, start)) {
		const bool fine = lga_gpu_work_listen(w);
		(void)pvr_queue_look(a);
		(void)pvr_queue_look(b);
		if (!fine) {
			return "the firmware had trouble with the jobs";
		}
		if (pvr_queue_job(a, a3) == PVR_JOB_DONE && pvr_queue_job(b, b1) == PVR_JOB_DONE &&
		    pvr_ring_drained(&a->ring) && pvr_ring_drained(&b->ring)) {
			return NULL;
		}
		if (w->jobs_ms >= LGA_GPU_JOB_MS) {
			return "the jobs did not finish: left with the firmware";
		}
		w->hw->nap(hw->share.ctx);
	}
}

/* what recovery would do after the worst, on purpose and with a firmware that still answers */
static inline const char *
lga_gpu_work_restart(struct lga_gpu_work *w)
{
	if (pvr_recovery_restart(&w->recovery) != PVR_DO_RESTART) {
		return "the GPU is not in a state to be restarted from";
	}
	lga_gpu_work_kill(w, true, 0);
	lga_gpu_work_act(w, pvr_recovery_restarted(&w->recovery, lga_gpu_work_again(w, true)));
	if (!pvr_recovery_may_send(&w->recovery)) {
		return w->why != NULL ? w->why : "the firmware did not come back";
	}
	/* the one for shaders is opened by who needs it */
	if (w->queue[LGA_GPU_COMPUTE].pages != 0 && !pvr_queue_close(&w->queue[LGA_GPU_COMPUTE], &w->pool)) {
		return "the old queue for shaders is still in use";
	}
	return lga_gpu_work_queues(w);
}

#endif /* _HAKIOS_LGA_GPU_WORK_H_ */
