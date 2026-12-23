/* SPDX-License-Identifier: MIT-0 */
/*
 * Everybody who has work on the Pixel 10's GPU (struct pvr_client: a program's connection, or the kernel itself with a
 * picture of its own), over one firmware (hakios.lga_gpu_work.h). Plain C with no kernel headers
 * (tools/lga_gpu_clients_test.c, tools/lga-gpu-clients-test.sh).
 *
 *   lga_gpu_clients_open()    one more
 *   lga_gpu_clients_submit()  its job sent
 *   lga_gpu_clients_look()    the firmware's messages, then one step of everybody's. Says whether to look again soon
 *   lga_gpu_clients_end()     it wants no more. Looks bring that to its end, and ->gone() says when its memory is free
 *
 * What is done here and nowhere below: a reset reaches everybody it was for; and a core that goes nowhere is restarted.
 * The firmware itself ends a job that takes too long (PVR_QUEUE_DEADLINE_MS), so when something is on its way and yet
 * nothing at all changes for longer than that, the firmware is what stands still.
 *
 * When the GPU is lost (hakios.pvr_recovery.h) every job has failed, nothing more is sent, and memory it had is never
 * given back: nobody can say any more what the core still writes to.
 *
 * The caller holds one lock around everything here and in hakios.lga_gpu_work.h.
 */
#ifndef _HAKIOS_LGA_GPU_CLIENTS_H_
#define _HAKIOS_LGA_GPU_CLIENTS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.lga_gpu_work.h"
#include "hakios.pvr_client.h"

#define LGA_GPU_STILL_MS        10000u          /* more than a job's deadline, and the reset behind it */
#define LGA_GPU_REST_MS         1000u           /* nobody looked for this long: there was nothing to do until just now */

struct lga_gpu_clients_io {
	struct pvr_pages_io pages;
	struct pvr_client_io memory;
	void (*gone)(void *ctx, struct pvr_client *c);          /* the caller's again, and what it gave with it */
	void *ctx;
};

struct lga_gpu_clients {
	struct lga_gpu_work *work;
	const struct lga_gpu_clients_io *io;
	struct pvr_client *first;
	uint32_t ids;                           /* the last number a context got */
	uint64_t moved;                         /* a sum of all that can change, */
	uint64_t moved_ms;                      /* ... and when it last did */
	uint64_t looked_ms;
	uint32_t stills;                        /* restarts because it did not */
};

/* -- told by hakios.lga_gpu_work.h -- */

static inline void
lga_gpu_clients_reset(void *ctx, bool everyone, uint32_t id, uint32_t culprit)
{
	struct lga_gpu_clients *g = ctx;

	for (struct pvr_client *c = g->first; c != NULL; c = c->next) {
		(void)pvr_client_kill(c, everyone, id, culprit);
	}
}

static inline void
lga_gpu_clients_restarted(void *ctx)
{
	struct lga_gpu_clients *g = ctx;

	for (struct pvr_client *c = g->first; c != NULL; c = c->next) {
		pvr_client_restarted(c);
	}
}

/* behind lga_gpu_work_queues(), once */
static inline void
lga_gpu_clients_init(struct lga_gpu_clients *g, struct lga_gpu_work *w, const struct lga_gpu_clients_io *io)
{
	*g = (struct lga_gpu_clients){ .work = w, .io = io, .ids = LGA_GPU_QUEUES };
	w->guests = (struct lga_gpu_guests){ lga_gpu_clients_reset, lga_gpu_clients_restarted, g };
}

/* -- */

/* memory: PVR_CLIENT_MEMORIES zeros, both the caller's until ->gone(). 0, or a negative and nothing taken */
static inline int
lga_gpu_clients_open(struct lga_gpu_clients *g, struct pvr_client *c, struct pvr_client_memory *memory, bool trusted)
{
	struct lga_gpu_work *w = g->work;
	int why;

	if (!pvr_recovery_may_send(&w->recovery)) {
		return PVR_CLIENT_ENDED;
	}
	why = pvr_client_open(c, &w->pool, &w->forget, LGA_GPU_FW_PA, w->ranges, w->guarded, &w->lists, &g->ids, &g->io->pages,
	    &g->io->memory, memory, trusted, w->hw->boot->flush);
	if (why == 0) {
		c->next = g->first;
		g->first = c;
	}
	return why;
}

static inline void
lga_gpu_clients_end(struct lga_gpu_clients *g, struct pvr_client *c)
{
	(void)g;
	pvr_client_end(c);
}

/* the firmware told to forget, as long as somebody waits for that. One command does for all that changed before it */
static inline bool
lga_gpu_clients_forget(struct lga_gpu_clients *g)
{
	struct lga_gpu_work *w = g->work;
	bool sent = false;

	for (struct pvr_client *c = g->first; c != NULL; c = c->next) {
		while ((int32_t)(c->vm.holds_after - w->forget.sent) > 0) {
			if (pvr_forget_send(&w->forget, &w->boot->share, w->hw->boot->flush) < 0) {
				return sent;            /* no room in the ring: the next look */
			}
			sent = true;
		}
	}
	return sent;
}

/* PVR_CLIENT_LATER: again behind a look. job: the kernel's own copy */
static inline int
lga_gpu_clients_submit(struct lga_gpu_clients *g, struct pvr_client *c, struct pvr_user_job *job)
{
	struct lga_gpu_work *w = g->work;
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	int why;

	(void)lga_gpu_work_listen(w);
	if (!pvr_recovery_may_send(&w->recovery)) {
		return PVR_CLIENT_ENDED;
	}
	why = pvr_client_submit(c, &w->boot->share, job);
	hw->flush(hw->share.ctx);
	/* the first job of its kind, or the first of its size, has made memory: the sooner that holds the better */
	if (lga_gpu_clients_forget(g) || why == 0) {
		hw->ring(hw->share.ctx);
	}
	return why;
}

/* what any progress would change. Not how many commands the firmware took: it can say "not yet" to one for ever */
static inline uint64_t
lga_gpu_clients_sum(const struct lga_gpu_clients *g)
{
	const struct lga_gpu_work *w = g->work;
	uint64_t sum = (uint64_t)w->heard + w->recovery.generation + w->recovery.mends;

	for (const struct pvr_client *c = g->first; c != NULL; c = c->next) {
		for (uint32_t i = 0; i < PVR_USER_QUEUES; i++) {
			sum = sum * 31 + c->line[i].gone + c->line[i].over;
		}
		sum = sum * 31 + c->bytes + c->draw.geometry.done + c->draw.phase + c->compute.queue.done + c->compute.phase;
	}
	return sum;
}

/* does anybody wait for the core */
static inline bool
lga_gpu_clients_busy(const struct lga_gpu_clients *g)
{
	for (const struct pvr_client *c = g->first; c != NULL; c = c->next) {
		if (pvr_client_busy(c)) {
			return true;
		}
	}
	return false;
}

/* one step of everything. True: look again when the firmware says something, and within a millisecond or two if it does not */
static inline bool
lga_gpu_clients_look(struct lga_gpu_clients *g)
{
	struct lga_gpu_work *w = g->work;
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	const struct pvr_share *s = &w->boot->share;
	const uint32_t before = hw->share.rd32(hw->share.ctx, s->kccb_ctl + PVR71_CCB_WRITE);
	const uint64_t now = w->hw->now_ms(hw->share.ctx);
	bool stuck = false;
	uint64_t sum;

	(void)lga_gpu_work_listen(w);
	if (!pvr_recovery_may_send(&w->recovery)) {
		return false;
	}
	for (struct pvr_client **at = &g->first; *at != NULL;) {
		struct pvr_client *c = *at;
		pvr_client_look(c, s);
		stuck |= c->stuck;
		if (pvr_client_gone(c)) {
			*at = c->next;
			g->io->gone(g->io->ctx, c);
			continue;
		}
		at = &c->next;
	}
	(void)lga_gpu_clients_forget(g);
	hw->flush(hw->share.ctx);
	if (hw->share.rd32(hw->share.ctx, s->kccb_ctl + PVR71_CCB_WRITE) != before) {
		hw->ring(hw->share.ctx);
	}
	sum = lga_gpu_clients_sum(g);
	if (sum != g->moved || !lga_gpu_clients_busy(g) || now - g->looked_ms > LGA_GPU_REST_MS) {
		g->moved = sum;
		g->moved_ms = now;
	} else if (now - g->moved_ms >= LGA_GPU_STILL_MS) {
		stuck = true;
		g->stills++;
	}
	g->looked_ms = now;
	if (stuck) {
		g->moved_ms = now;
		lga_gpu_work_act(w, pvr_recovery_restart(&w->recovery));
	}
	return lga_gpu_clients_busy(g) && pvr_recovery_may_send(&w->recovery);
}

#endif /* _HAKIOS_LGA_GPU_CLIENTS_H_ */
