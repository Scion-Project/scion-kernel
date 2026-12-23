/* SPDX-License-Identifier: MIT-0 */
/*
 * Work for a PowerVR core: a context the firmware knows, its ring (hakios.pvr_ring.h), and which jobs are done.
 * Plain C with no kernel headers (tools/pvr_queue_test.c runs it against a model of the firmware's side).
 *
 * A job is done when the firmware has written the job's own number into the job's own word, and by nothing else: not
 * when the firmware took the announcement, not on an interrupt (which only says "look"), not after a time. Each of
 * the last 64 jobs has a word; a new job whose word may still be looked at, by this side or by another queue's fence,
 * is refused until it is not. Jobs of one queue run in the order they came. A job may wait for a job of another queue:
 * the firmware compares for "equal", which is why the word may not be used again under a fence.
 *
 * A job that never finishes does not free anything by being old. pvr_queue_kill() gives up on all that is not
 * done, says so to whoever asks, and the queue takes no more work: only for a context that is no longer the
 * firmware's, after it was reset or the core lost its power (hakios.pvr_recovery.h).
 *
 * The caller holds one lock around everything here and the kernel's ring, and rings the firmware after a send.
 */
#ifndef _HAKIOS_PVR_QUEUE_H_
#define _HAKIOS_PVR_QUEUE_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_kccb.h"
#include "hakios.pvr_pool.h"
#include "hakios.pvr_ring.h"

#define PVR_QUEUE_JOBS          64u             /* on their way at once, in one queue */
#define PVR_QUEUE_WAITS         4u              /* other queues' jobs one job can wait for */
#define PVR_QUEUE_OPEN          0xc0de0000u     /* in the word after the jobs': a fence that is always open */
#define PVR_QUEUE_PAGES         4u              /* pvr_queue_open()'s: context; ring control and the jobs' words; ring (2) */
#define PVR_QUEUE_WORDS         0x800u          /* in the ring control's page */
#define PVR_QUEUE_STATE         0x100u          /* ... and what the firmware keeps of an engine's interrupted job */
#define PVR_QUEUE_DEADLINE_MS   5000u           /* for a shader that never ends. The vendor's programs ask for no limit, the
                                                 * open driver for 30 s; what a phone shows is long over in this */

enum {
	PVR_QUEUE_BAD = -1,     /* a job that is not whole, or waits for one that was never sent */
	PVR_QUEUE_FULL = -2,    /* later */
	PVR_QUEUE_DEAD = -3,    /* killed: open another */
};

enum pvr_job_state { PVR_JOB_UNKNOWN, PVR_JOB_WAITING, PVR_JOB_DONE, PVR_JOB_FAILED };

/* what goes into a queue, and what it is not to start before */
struct pvr_task {
	uint32_t type;                          /* struct pvr_job has these four */
	const uint32_t *body, *spill;
	uint32_t body_words;
	const struct pvr_wait *waits;           /* other queues' jobs; those already done cost nothing, a failed one fails this */
	uint32_t n_waits;
	struct pvr_fence before, partial, also; /* words of the caller's own; .word 0: none */
	uint32_t counters;                      /* the firmware's count of jobs with something the job uses, or 0 */
};

struct pvr_queue;

struct pvr_wait {
	struct pvr_queue *queue;
	uint32_t number;
};

struct pvr_queue {
	const struct pvr_share_io *io;
	struct pvr_ring ring;
	uint32_t pages, n_pages;                /* its memory */
	uint32_t context;                       /* the firmware's block, there or beside another queue's */
	uint32_t id;                            /* what the firmware calls it in a message */
	uint32_t sent, done;                    /* the last job's number of each; 0: none yet */
	uint32_t failed_from;                   /* killed: the first job that was not done */
	bool dead;
	bool own_context;                       /* a page that goes with the queue */
	uint16_t watched[PVR_QUEUE_JOBS];       /* fences of other queues' jobs on this word */
	struct pvr_wait waits[PVR_QUEUE_JOBS][PVR_QUEUE_WAITS];
};

static inline uint32_t
pvr_queue_word(const struct pvr_queue *q, uint32_t number)
{
	return q->ring.ctl + PVR_QUEUE_WORDS + (number % PVR_QUEUE_JOBS) * 4u;
}

/*
 * A queue whose context block is at `context`, PVR71_SZ_CONTEXT zeros the caller has, with a ring of `bytes`: a page and
 * more, a power of two. memctx: the address space's block (struct pvr_vm). name: for the firmware's own notes
 */
static inline int
pvr_queue_open_at(struct pvr_queue *q, struct pvr_pool *pool, uint32_t context, uint32_t bytes, uint32_t memctx, uint32_t engine,
    uint32_t id, const char *name, void (*flush)(void *ctx))
{
	const struct pvr_share_io *io = pool->io;
	const uint32_t cx = context;
	uint32_t ctl, ring;

	__builtin_memset(q, 0, sizeof(*q));     /* not by assignment: it is too large for a kernel's stack */
	q->io = io;
	q->id = id;
	q->context = cx;
	q->n_pages = 1 + bytes / PVR_POOL_PAGE;
	ctl = q->pages = pvr_pool_take(pool, q->n_pages);
	if (ctl == 0) {
		return PVR_QUEUE_FULL;
	}
	ring = ctl + PVR_POOL_PAGE;
	q->ring = (struct pvr_ring){ .io = io, .ctl = ctl, .bytes = ring, .size = bytes };
	io->wr32(io->ctx, ctl + PVR71_RG_MASK, bytes - 1);
	io->wr32(io->ctx, ctl + PVR_QUEUE_WORDS + PVR_QUEUE_JOBS * 4u, PVR_QUEUE_OPEN);
	io->wr32(io->ctx, cx + PVR71_CX_RING_CTL, PVR71_VA_UNCACHED | ctl);
	io->wr32(io->ctx, cx + PVR71_CX_RING, PVR71_VA_UNCACHED | ring);
	pvr_share_w64(io, cx + PVR71_CX_RING_VA, PVR71_RAW_HEAP_VA + ring);
	if (engine != PVR71_ENGINE_NONE) {
		io->wr32(io->ctx, cx + PVR71_CX_STATE, PVR71_VA_UNCACHED | (ctl + PVR_QUEUE_STATE));
		io->wr32(io->ctx, cx + PVR71_CX_DEADLINE, PVR_QUEUE_DEADLINE_MS);
	}
	io->wr32(io->ctx, cx + PVR71_CX_FLAGS, PVR71_CX_FLAGS_STOCK);
	io->wr32(io->ctx, cx + PVR71_CX_MEMCTX, PVR71_VA_UNCACHED | memctx);
	io->wr32(io->ctx, cx + PVR71_CX_ID, id);
	io->wr32(io->ctx, cx + PVR71_CX_ENGINE, engine);
	for (uint32_t i = 0, end = 0; i < PVR71_CX_NAME_LEN && !end; i += 4) {
		uint32_t word = 0;
		for (uint32_t k = 0; k < 4 && !end; k++) {
			end = name[i + k] == 0 || i + k == PVR71_CX_NAME_LEN - 1;       /* the last one stays 0 */
			word |= end ? 0 : (uint32_t)(unsigned char)name[i + k] << (8 * k);
		}
		io->wr32(io->ctx, cx + PVR71_CX_NAME + i, word);
	}
	flush(io->ctx);
	return 0;
}

/* ... with a page of its own for the context */
static inline int
pvr_queue_open(struct pvr_queue *q, struct pvr_pool *pool, uint32_t memctx, uint32_t engine, uint32_t id, const char *name,
    void (*flush)(void *ctx))
{
	const uint32_t page = pvr_pool_take(pool, 1);

	if (page == 0 || pvr_queue_open_at(q, pool, page, PVR71_RING_SIZE, memctx, engine, id, name, flush) != 0) {
		if (page != 0) {
			(void)pvr_pool_give(pool, page, 1);
		}
		__builtin_memset(q, 0, sizeof(*q));
		return PVR_QUEUE_FULL;
	}
	q->own_context = true;
	return 0;
}

static inline enum pvr_job_state
pvr_queue_job(const struct pvr_queue *q, uint32_t number)
{
	if (number == 0 || (int32_t)(q->sent - number) < 0) {
		return PVR_JOB_UNKNOWN;
	}
	if (q->dead && (int32_t)(number - q->failed_from) >= 0) {
		return PVR_JOB_FAILED;
	}
	return (int32_t)(q->done - number) >= 0 ? PVR_JOB_DONE : PVR_JOB_WAITING;
}

static inline void
pvr_queue_unwatch(struct pvr_queue *q, uint32_t number)
{
	for (uint32_t i = 0; i < PVR_QUEUE_WAITS; i++) {
		struct pvr_wait *w = &q->waits[number % PVR_QUEUE_JOBS][i];
		if (w->queue != NULL) {
			w->queue->watched[w->number % PVR_QUEUE_JOBS]--;
			w->queue = NULL;
		}
	}
}

/* what the firmware wrote taken in, oldest first; how many jobs that finished */
static inline uint32_t
pvr_queue_look(struct pvr_queue *q)
{
	uint32_t n = 0;

	while (!q->dead && q->done != q->sent) {
		const uint32_t next = q->done + 1;
		if (q->io->rd32(q->io->ctx, pvr_queue_word(q, next)) != next) {
			break;
		}
		q->done = next;
		pvr_queue_unwatch(q, next);
		n++;
	}
	return n;
}

/*
 * A job written into the ring, and what announces it: PVR71_CMD_KICK's words. The offset the ring is filled to then, or a
 * negative. Nothing is the queue's until pvr_queue_keep(), which has to come right after the announcement went out
 */
static inline int
pvr_queue_stage(const struct pvr_queue *q, const struct pvr_task *t, uint32_t kick[7])
{
	const struct pvr_fence open = { pvr_queue_word(q, 0) + PVR_QUEUE_JOBS * 4u, PVR_QUEUE_OPEN };
	const uint32_t next = q->sent + 1;
	struct pvr_fence fences[PVR_QUEUE_WAITS + 3];
	struct pvr_job job = { .type = t->type, .body = t->body, .spill = t->spill, .body_words = t->body_words, .fences = fences,
		.partial = t->partial, .also = t->also, .done = { pvr_queue_word(q, next), next }, .number = next };
	int end;

	if (q->dead || next == 0) {
		return PVR_QUEUE_DEAD;                  /* 0: four thousand million jobs, open another */
	}
	if (t->n_waits > PVR_QUEUE_WAITS) {
		return PVR_QUEUE_BAD;
	}
	if (q->sent - q->done >= PVR_QUEUE_JOBS || q->watched[next % PVR_QUEUE_JOBS] != 0) {
		return PVR_QUEUE_FULL;
	}
	for (uint32_t i = 0; i < t->n_waits; i++) {
		const struct pvr_wait *w = &t->waits[i];
		switch (pvr_queue_job(w->queue, w->number)) {
		case PVR_JOB_DONE:
			break;
		case PVR_JOB_WAITING:
			if (w->queue != q) {            /* its own queue's jobs come first anyway */
				fences[job.n_fences++] = (struct pvr_fence){ pvr_queue_word(w->queue, w->number), w->number };
			}
			break;
		default:
			return PVR_QUEUE_BAD;
		}
	}
	if (t->before.word != 0) {
		fences[job.n_fences++] = t->before;
	}
	while (job.n_fences == 0 || ((job.n_fences + (job.partial.word != 0) + 1 + (job.also.word != 0)) & 1) != 0) {
		fences[job.n_fences++] = open;
	}
	end = pvr_ring_write(&q->ring, &job);
	if (end < 0) {
		return end == PVR_RING_FULL ? PVR_QUEUE_FULL : PVR_QUEUE_BAD;
	}
	for (uint32_t i = 0; i < 7; i++) {
		kick[i] = 0;
	}
	kick[0] = PVR71_VA_UNCACHED | q->context;
	kick[1] = (uint32_t)end;
	kick[2] = q->ring.size - 1;
	if (t->counters != 0) {
		kick[3] = 1;
		kick[4] = PVR71_VA_UNCACHED | t->counters;
	}
	return end;
}

/* the announcement of a staged job went out; its number, 1 and up */
static inline uint32_t
pvr_queue_keep(struct pvr_queue *q, const struct pvr_task *t, int end)
{
	const uint32_t next = q->sent + 1;

	pvr_ring_commit(&q->ring, (uint32_t)end);
	for (uint32_t i = 0, k = 0; i < t->n_waits; i++) {
		const struct pvr_wait *w = &t->waits[i];
		if (w->queue != q && pvr_queue_job(w->queue, w->number) == PVR_JOB_WAITING) {
			w->queue->watched[w->number % PVR_QUEUE_JOBS]++;
			q->waits[next % PVR_QUEUE_JOBS][k++] = *w;
		}
	}
	q->sent = next;
	return next;
}

static inline int
pvr_queue_posted(int slot)
{
	return slot >= 0 ? 0 : slot == PVR_KCCB_FULL ? PVR_QUEUE_FULL : PVR_QUEUE_BAD;
}

/* one job sent, its number in *number. 0 or a negative; after anything but 0 nothing was sent */
static inline int
pvr_queue_submit(struct pvr_queue *q, const struct pvr_share *s, const struct pvr_task *t, uint32_t *number, void (*flush)(void *ctx))
{
	uint32_t kick[7];
	const int end = pvr_queue_stage(q, t, kick);
	int why;

	if (end < 0) {
		return end;
	}
	why = pvr_queue_posted(pvr_kccb_post(q->io, s, PVR71_CMD_KICK, kick, 7, 0, flush));
	if (why == 0) {
		*number = pvr_queue_keep(q, t, end);
	}
	return why;
}

static inline int
pvr_queue_send(struct pvr_queue *q, const struct pvr_share *s, uint32_t type, const uint32_t *body, uint32_t body_words,
    const struct pvr_wait *waits, uint32_t n_waits, uint32_t *number, void (*flush)(void *ctx))
{
	const struct pvr_task t = { .type = type, .body = body, .body_words = body_words, .waits = waits, .n_waits = n_waits };

	return pvr_queue_submit(q, s, &t, number, flush);
}

/*
 * No more from this one: what is done stays done (looked at once more), the rest failed. How many failed. The words of
 * the failed are written here, the only time this side does: another queue's job that waits for one would wait for
 * ever. It runs with what is there, as under the stock driver, and pvr_queue_job() says what became of the one before.
 */
static inline uint32_t
pvr_queue_kill(struct pvr_queue *q)
{
	uint32_t failed;

	if (q->dead) {
		return 0;
	}
	(void)pvr_queue_look(q);
	failed = q->sent - q->done;
	for (uint32_t n = q->done + 1; n != q->sent + 1; n++) {
		pvr_queue_unwatch(q, n);
		q->io->wr32(q->io->ctx, pvr_queue_word(q, n), n);
	}
	q->failed_from = q->done + 1;
	q->dead = true;
	return failed;
}

/* its memory given back: when nothing of it is on its way and no other queue waits for it. The context has to have
 * left the firmware as well: a clean-up, a reset or a power cut, which the caller knows */
static inline bool
pvr_queue_close(struct pvr_queue *q, struct pvr_pool *pool)
{
	if (q->pages == 0 || (!q->dead && q->done != q->sent)) {
		return false;
	}
	for (uint32_t i = 0; i < PVR_QUEUE_JOBS; i++) {
		if (q->watched[i] != 0) {
			return false;
		}
	}
	(void)pvr_pool_give(pool, q->pages, q->n_pages);
	if (q->own_context) {
		(void)pvr_pool_give(pool, q->context, 1);
	}
	__builtin_memset(q, 0, sizeof(*q));
	q->dead = true;
	return true;
}

#endif /* _HAKIOS_PVR_QUEUE_H_ */
