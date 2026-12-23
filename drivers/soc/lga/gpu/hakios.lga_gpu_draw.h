/* SPDX-License-Identifier: MIT-0 */
/*
 * The first pictures the Pixel 10's GPU draws for this kernel: an orange triangle on blue
 * (hakios.pvr_triangle_job.h), into memory of this side's or into the frame the display shows, and a look at every pixel
 * afterwards. Plain C with no kernel headers (tools/lga_gpu_draw_test.c).
 *
 * It goes the way a program's pictures go (struct pvr_client), with nobody else there: an address space of its own, its
 * memory by handle, jobs sent and waited for, and at the end everything given back. So a picture that is right says that
 * way works, and not only that the core can draw.
 *
 * "The firmware says it is done" is not enough: the memory holds another colour before, and has to hold the picture
 * after. A picture that is not there may still be in the GPU's cache. Then that is written back and looked at again, and
 * `late` says so: pictures are sent on here believing that the core writes them through to memory, which only a phone
 * can confirm.
 *
 * Sources: see the pieces. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_GPU_DRAW_H_
#define _HAKIOS_LGA_GPU_DRAW_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.lga_gpu_clients.h"
#include "hakios.pvr_triangle_job.h"

#define LGA_GPU_DRAW_SIDE       256u            /* pixels, of a picture into memory of this side's */
#define LGA_GPU_DRAW_BEFORE     0x5a5a5a5au     /* its pixels before; no byte is one of the picture's */
#define LGA_GPU_DRAW_MS         30000u          /* more than a job that hangs, the reset behind it and a restart take */
#define LGA_GPU_DRAW_PIECES     (PVR_TRIANGLE_PIECES + 1u)      /* the job's, and the picture */

/* where the picture goes. pa 0: into memory of this side's, LGA_GPU_DRAW_SIDE by the same */
struct lga_gpu_draw_to {
	uint64_t pa;                            /* of its first pixel, a multiple of 256 */
	uint32_t width, height, stride;         /* pixels */
	uint32_t (*read)(void *ctx, uint32_t at);       /* the pixel `at` pixels on from there */
	void *ctx;
	uint32_t pictures;                      /* how many times, one behind the other. 0: once */
};

/* whole 16 KiB */
struct lga_gpu_draw_piece {
	uint64_t pa, size;
	bool out;                               /* the GPU may reach it */
};

struct lga_gpu_draw {
	struct lga_gpu_clients all;
	struct lga_gpu_clients_io io;
	struct pvr_client client;
	struct lga_gpu_draw_piece piece[LGA_GPU_DRAW_PIECES];
	struct pvr_user_job job;
	uint32_t memory, pages;                 /* of the pool */
	bool gone;                              /* the client is, and with it all it had */
	bool late;                              /* the picture was in the GPU's cache until that was written back */
	uint32_t ms;                            /* from the first picture sent to the last one done */
	struct pvr_triangle_seen seen;
};

/* -- what hakios.lga_gpu_clients.h asks for -- */

static inline uint64_t
lga_gpu_draw_where(void *ctx, void *owner, uint64_t off, uint64_t *len)
{
	const struct lga_gpu_draw_piece *p = owner;

	(void)ctx;
	*len = p->size - off;
	return p->pa + off;
}

static inline void
lga_gpu_draw_back(void *ctx, void *owner)
{
	(void)ctx;
	((struct lga_gpu_draw_piece *)owner)->out = false;
}

static inline void
lga_gpu_draw_gone(void *ctx, struct pvr_client *c)
{
	(void)c;
	((struct lga_gpu_draw *)ctx)->gone = true;
}

/* -- */

static inline uint32_t
lga_gpu_draw_off(const struct lga_gpu_draw *d, uint32_t piece)
{
	return (uint32_t)(d->piece[piece].pa - LGA_GPU_FW_PA);
}

static inline void
lga_gpu_draw_put(void *ctx, uint32_t piece, uint32_t off, uint32_t word)
{
	const struct lga_gpu_draw *d = ctx;
	const struct pvr_share_io *io = &d->all.work->hw->boot->share;

	io->wr32(io->ctx, lga_gpu_draw_off(d, piece) + off, word);
}

static inline uint32_t
lga_gpu_draw_read(void *ctx, uint32_t at)
{
	const struct lga_gpu_draw *d = ctx;
	const struct pvr_share_io *io = &d->all.work->hw->boot->share;

	return io->rd32(io->ctx, lga_gpu_draw_off(d, PVR_TRIANGLE_PIECES) + 4 * at);
}

/* the memory of the job, and the picture's when that is this side's too: `to` filled in then */
static inline bool
lga_gpu_draw_memory(struct lga_gpu_draw *d, struct lga_gpu_draw_to *to)
{
	struct lga_gpu_work *w = d->all.work;
	const struct pvr_share_io *io = &w->hw->boot->share;
	const uint32_t own = to->pa == 0 ? LGA_GPU_DRAW_SIDE * LGA_GPU_DRAW_SIDE * 4 : 0;
	uint64_t at;

	d->pages = (PVR_TRIANGLE_PIECES * PVR_TRIANGLE_PIECE + own + PVR_PAGES_BYTES) / PVR_POOL_PAGE;
	d->memory = pvr_pool_take(&w->pool, d->pages);
	if (d->memory == 0) {
		return false;
	}
	at = (LGA_GPU_FW_PA + d->memory + PVR_PAGES_BYTES - 1) & ~(uint64_t)(PVR_PAGES_BYTES - 1);
	for (uint32_t i = 0; i < PVR_TRIANGLE_PIECES; i++, at += PVR_TRIANGLE_PIECE) {
		d->piece[i] = (struct lga_gpu_draw_piece){ at, PVR_TRIANGLE_PIECE, false };
	}
	if (own != 0) {
		for (uint32_t i = 0; i < own; i += 4) {
			io->wr32(io->ctx, (uint32_t)(at - LGA_GPU_FW_PA) + i, LGA_GPU_DRAW_BEFORE);
		}
		*to = (struct lga_gpu_draw_to){ at, LGA_GPU_DRAW_SIDE, LGA_GPU_DRAW_SIDE, LGA_GPU_DRAW_SIDE, lga_gpu_draw_read, d, to->pictures };
	}
	w->hw->boot->flush(io->ctx);
	d->piece[PVR_TRIANGLE_PIECES].pa = to->pa & ~(uint64_t)(PVR_PAGES_BYTES - 1);
	d->piece[PVR_TRIANGLE_PIECES].size = ((to->pa + 4ull * to->stride * to->height + PVR_PAGES_BYTES - 1) &
	    ~(uint64_t)(PVR_PAGES_BYTES - 1)) - d->piece[PVR_TRIANGLE_PIECES].pa;
	return true;
}

/* all of it put where the GPU sees it, and the job written there */
static inline const char *
lga_gpu_draw_job(struct lga_gpu_draw *d, const struct lga_gpu_draw_to *to, struct pvr_triangle_target *t)
{
	struct pvr_triangle_memory m = { .put = lga_gpu_draw_put, .ctx = d };
	uint64_t va[LGA_GPU_DRAW_PIECES];

	_Static_assert(PVR_USER_GENERAL == 0 && PVR_USER_RECORDS == PVR_TRIANGLE_PIECES - 1, "the job's pieces are the heaps' in order");
	for (uint32_t i = 0; i < LGA_GPU_DRAW_PIECES; i++) {
		const bool picture = i == PVR_TRIANGLE_PIECES;
		uint32_t handle;
		if (pvr_client_add(&d->client, picture ? PVR_USER_GENERAL : i, d->piece[i].size, !picture, &d->piece[i], &handle) != 0) {
			d->piece[i].out = handle != 0;
			return "a picture's memory could not be mapped";
		}
		d->piece[i].out = true;
		va[i] = d->client.memory[handle - 1].at.range.va;
	}
	__builtin_memcpy(m.va, va, sizeof(m.va));
	*t = (struct pvr_triangle_target){ va[PVR_TRIANGLE_PIECES] + (to->pa & (PVR_PAGES_BYTES - 1)), to->width, to->height, to->stride };
	return pvr_triangle_job(&m, t, &d->job) ? NULL : "the place for the picture is not one the core can draw to";
}

/* one step, and a pause */
static inline void
lga_gpu_draw_look(struct lga_gpu_draw *d)
{
	const struct lga_gpu_work_hw *hw = d->all.work->hw;

	(void)lga_gpu_clients_look(&d->all);
	hw->nap(hw->boot->share.ctx);
}

/* the job sent `pictures` times, and the last one waited for */
static inline const char *
lga_gpu_draw_send(struct lga_gpu_draw *d, uint32_t pictures)
{
	struct lga_gpu_work *w = d->all.work;
	const uint64_t start = w->hw->now_ms(w->hw->boot->share.ctx);
	int state;

	w->hw->boot->flush(w->hw->boot->share.ctx);
	for (uint32_t sent = 0; sent < pictures; d->ms = lga_gpu_work_since(w, start)) {
		const int why = lga_gpu_clients_submit(&d->all, &d->client, &d->job);
		if (why == 0) {
			sent++;
		} else if (why != PVR_CLIENT_LATER) {
			return why == PVR_CLIENT_ENDED ? "the GPU is lost" : why == PVR_CLIENT_NO_ROOM ? "no room for what a picture needs" :
			    "the kernel's own check refused the picture";
		} else if (d->ms >= LGA_GPU_DRAW_MS) {
			return "the picture could not be sent";
		} else {
			lga_gpu_draw_look(d);
		}
	}
	while ((state = pvr_client_job(&d->client, d->job.number)) == PVR_USER_NOT_YET) {
		if (lga_gpu_work_since(w, start) >= LGA_GPU_DRAW_MS) {
			return "the picture did not finish: left with the firmware";
		}
		lga_gpu_draw_look(d);
	}
	d->ms = lga_gpu_work_since(w, start);
	return state != PVR_USER_DONE || d->client.line[PVR_USER_PICTURES].failed != 0 ? "a picture was given up" : NULL;
}

/* what the picture's shaders wrote brought from the GPU's cache to memory. false: it was not, in time */
static inline bool
lga_gpu_draw_write_back(struct lga_gpu_draw *d)
{
	struct lga_gpu_work *w = d->all.work;
	const struct lga_gpu_boot_hw *hw = w->hw->boot;
	const uint32_t written[2] = { PVR71_VA_UNCACHED | d->client.draw.fragment.context, PVR71_WRITE_BACK_CONTEXT };
	const uint64_t start = w->hw->now_ms(hw->share.ctx);
	const int slot = pvr_kccb_post(&hw->share, &w->boot->share, PVR71_CMD_WRITE_BACK, written, 2, 1, hw->flush);

	if (slot < 0) {
		return false;
	}
	hw->ring(hw->share.ctx);
	while (pvr_kccb_result(&hw->share, &w->boot->share, (uint32_t)slot) == 0) {
		if (lga_gpu_work_since(w, start) >= LGA_GPU_JOB_MS) {
			return false;
		}
		w->hw->nap(hw->share.ctx);
	}
	return pvr_kccb_result(&hw->share, &w->boot->share, (uint32_t)slot) > 0;
}

/* every pixel, and once more behind the cache */
static inline const char *
lga_gpu_draw_check(struct lga_gpu_draw *d, const struct lga_gpu_draw_to *to, const struct pvr_triangle_target *t)
{
	const char *why = pvr_triangle_look(t, to->read, to->ctx, &d->seen);
	struct pvr_triangle_seen again;

	if (why == NULL || !lga_gpu_draw_write_back(d) || pvr_triangle_look(t, to->read, to->ctx, &again) != NULL) {
		return why;
	}
	d->seen = again;
	d->late = true;
	return NULL;
}

/* everything taken back from the GPU. false: it was not, and stays taken */
static inline bool
lga_gpu_draw_end(struct lga_gpu_draw *d)
{
	struct lga_gpu_work *w = d->all.work;
	const uint64_t start = w->hw->now_ms(w->hw->boot->share.ctx);

	lga_gpu_clients_end(&d->all, &d->client);
	while (!d->gone && pvr_recovery_may_send(&w->recovery) && lga_gpu_work_since(w, start) < LGA_GPU_DRAW_MS) {
		lga_gpu_draw_look(d);
	}
	for (uint32_t i = 0; i < LGA_GPU_DRAW_PIECES; i++) {
		if (!d->gone || d->piece[i].out) {
			return false;
		}
	}
	return pvr_pool_give(&w->pool, d->memory, d->pages) == 0;
}

/*
 * Behind lga_gpu_work_queues(), with no other struct lga_gpu_clients there. memory: PVR_CLIENT_MEMORIES zeros. NULL: the
 * picture is what it has to be, and all it needed was given back. Else d and memory are not to be used again: the GPU may
 * still have them
 */
static inline const char *
lga_gpu_draw_run(struct lga_gpu_work *w, struct lga_gpu_draw *d, const struct pvr_pages_io *pages, struct pvr_client_memory *memory,
    struct lga_gpu_draw_to to)
{
	struct pvr_triangle_target t;
	const char *why;

	__builtin_memset(d, 0, sizeof(*d));
	d->io = (struct lga_gpu_clients_io){ *pages, { lga_gpu_draw_where, lga_gpu_draw_back, d }, lga_gpu_draw_gone, d };
	lga_gpu_clients_init(&d->all, w, &d->io);
	if (!lga_gpu_draw_memory(d, &to)) {
		return "no room for a picture's memory";
	}
	if (lga_gpu_clients_open(&d->all, &d->client, memory, true) != 0) {
		(void)pvr_pool_give(&w->pool, d->memory, d->pages);
		return "no room for an address space for pictures";
	}
	if ((why = lga_gpu_draw_job(d, &to, &t)) == NULL && (why = lga_gpu_draw_send(d, to.pictures == 0 ? 1 : to.pictures)) == NULL) {
		why = lga_gpu_draw_check(d, &to, &t);
	}
	return lga_gpu_draw_end(d) || why != NULL ? why : "the picture is right, and its memory was not given back";
}

#endif /* _HAKIOS_LGA_GPU_DRAW_H_ */
