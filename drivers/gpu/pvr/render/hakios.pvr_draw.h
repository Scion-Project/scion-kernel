/* SPDX-License-Identifier: MIT-0 */
/*
 * Pictures drawn by a PowerVR core for one address space: its two contexts, one for each half of a picture, the list of
 * free pages all its pictures share, and places for their triangles (hakios.pvr_tiles.h). Plain C with no kernel headers
 * (tools/pvr_render_test.c runs it against a model of the firmware's side).
 *
 * A picture is one job in each of two queues, with the same number in both, and one announcement for the two. It is done
 * when the second is. What its command says is taken apart by hakios.pvr_pass.h; here go in what only the kernel knows:
 * the places of its triangles, the words that order its halves, and pages of zeros for what nobody uses.
 *
 * A drawing context that hung is not mended: everything here is ended (pvr_draw_leave(), pvr_draw_left()) and made again.
 * Jobs behind the one that hung may still run meanwhile. So no memory a picture was given is free before that end.
 *
 * Interrupted jobs: the firmware is not told that a drawing context may be put aside for another one in the middle of a
 * job, as that takes shaders that save and restore registers. The room for it is there because the firmware asks for it.
 *
 * Sources: Google's dual MIT/GPL kernel module for this core (used under MIT, see NOTICE); the numbers measured on the
 * stock driver. Not run on a phone.
 */
#ifndef _HAKIOS_PVR_DRAW_H_
#define _HAKIOS_PVR_DRAW_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_pass.h"
#include "hakios.pvr_queue.h"
#include "hakios.pvr_tiles.h"

#define PVR_DRAW_TILES          6u              /* places for triangles, each for two pictures at once */
#define PVR_DRAW_RING_BYTES     0x8000u         /* for the second half: two commands of 600 bytes each time */
#define PVR_DRAW_PIXEL_WORDS    ((PVR_FRAGMENT_WORDS + 3u) & ~3u)       /* a ring is counted in sixteens */

/* in the page the firmware sees: the two contexts, then */
#define PVR_DRAW_LIST           0x800u

/* 16 KiB each of the kernel's memory, in this order: */
#define PVR_DRAW_PIECE_PAGES    4u
#define PVR_DRAW_PIXEL_STATE    0x2000u         /* in the second, behind the tiler's */
enum pvr_draw_piece { PVR_DRAW_LISTS_STATE, PVR_DRAW_STATE, PVR_DRAW_ZEROS, PVR_DRAW_PIECES };

enum pvr_draw_phase {
	PVR_DRAW_NONE,
	PVR_DRAW_OPEN,
	PVR_DRAW_TILES_GO,                      /* the end of it: the firmware lets go of one after the other */
	PVR_DRAW_LIST_GOES, PVR_DRAW_GEOMETRY_GOES, PVR_DRAW_FRAGMENT_GOES,
	PVR_DRAW_LEAVING,
};

enum {
	PVR_DRAW_BAD = -1,                      /* a picture that is refused */
	PVR_DRAW_LATER = -2,                    /* everything is in use; look at the jobs, and ask again */
	PVR_DRAW_DEAD = -3,                     /* a reset: this one has to be ended */
	PVR_DRAW_NO_ROOM = -4,                  /* no memory */
};

struct pvr_draw {
	enum pvr_draw_phase phase;
	struct pvr_vm *vm;
	struct pvr_lists *lists;
	const struct pvr_pages_io *io;
	uint32_t block;                         /* the page the firmware sees */
	struct pvr_queue geometry, fragment;
	struct pvr_freelist everyone;
	struct pvr_pages memory;
	struct pvr_buffer piece[PVR_DRAW_PIECES];
	struct pvr_tiles tiles[PVR_DRAW_TILES];
	struct pvr_let_go go;
	/* the commands being made: too large for a kernel's stack */
	uint32_t sorts[PVR_GEOMETRY_WORDS], colours[PVR_DRAW_PIXEL_WORDS], spills[PVR_DRAW_PIXEL_WORDS];
};

/* other queues' jobs a half has to wait for */
struct pvr_draw_waits {
	const struct pvr_wait *wait;
	uint32_t n;
};

static inline int
pvr_draw_context(struct pvr_draw *d, struct pvr_queue *q, uint32_t context, uint32_t bytes, uint32_t engine, uint32_t id,
    const char *name)
{
	const struct pvr_share_io *io = d->vm->mmu.pool->io;

	if (pvr_queue_open_at(q, d->vm->mmu.pool, d->block + context, bytes, d->vm->memctx, engine, id, name, d->vm->mmu.flush) != 0) {
		return PVR_MMU_FULL;
	}
	io->wr32(io->ctx, q->context + PVR71_CX_DEADLINE, PVR71_CX_NO_DEADLINE);
	return PVR_MMU_OK;
}

static inline int
pvr_draw_memory(struct pvr_draw *d)
{
	static const enum pvr_heap_kind heap[PVR_DRAW_PIECES] = { PVR_HEAP_LISTS, PVR_HEAP_GENERAL, PVR_HEAP_GENERAL };
	int why = PVR_MMU_OK;

	if (!d->io->take(d->io->ctx, &d->memory, PVR_DRAW_PIECES * PVR_DRAW_PIECE_PAGES)) {
		return PVR_MMU_FULL;
	}
	for (uint32_t i = 0; i < PVR_DRAW_PIECES && why == PVR_MMU_OK; i++) {
		why = pvr_vm_reserve(d->vm, &d->piece[i], heap[i], PVR_DRAW_PIECE_PAGES * PVR_POOL_PAGE, 0);
		if (why == PVR_MMU_OK) {
			why = pvr_tiles_back(d->vm, &d->piece[i], d->io, &d->memory, i * PVR_DRAW_PIECE_PAGES, i == PVR_DRAW_ZEROS);
		}
	}
	return why;
}

/*
 * Both contexts made. id: the first of two the firmware will name them by. A picture can be sent once pvr_vm_settled().
 * 0 or a PVR_MMU_ negative; whichever it was, it ends with pvr_draw_leave() and _left()
 */
static inline int
pvr_draw_open(struct pvr_draw *d, struct pvr_vm *vm, const struct pvr_pages_io *io, struct pvr_lists *lists, uint32_t id)
{
	/* 64 MiB of triangles at most, from 2 MiB on. The stock driver's grows up to four times that */
	static const struct pvr_freelist_size everyone = { .most = 16384, .first = 512, .grow = 256, .ready_percent = 13 };
	const struct pvr_share_io *share = vm->mmu.pool->io;
	int why;

	__builtin_memset(d, 0, sizeof(*d));
	d->vm = d->everyone.vm = vm;
	d->io = io;
	d->lists = lists;
	d->phase = PVR_DRAW_LEAVING;                    /* till all of it is there */
	d->block = pvr_pool_take(vm->mmu.pool, 1);
	if (d->block == 0) {
		return PVR_MMU_FULL;
	}
	if ((why = pvr_draw_context(d, &d->geometry, PVR71_RC_GEOMETRY, PVR71_RING_SIZE, PVR71_ENGINE_GEOMETRY, id, "scion-triangles")) != PVR_MMU_OK ||
	    (why = pvr_draw_context(d, &d->fragment, PVR71_RC_FRAGMENT, PVR_DRAW_RING_BYTES, PVR71_ENGINE_FRAGMENT, id + 1, "scion-pixels")) != PVR_MMU_OK ||
	    (why = pvr_freelist_open(&d->everyone, vm, io, d->block + PVR_DRAW_LIST, &everyone, pvr_lists_id(lists))) != PVR_MMU_OK ||
	    (why = pvr_draw_memory(d)) != PVR_MMU_OK) {
		return why;
	}
	pvr_share_w64(share, d->geometry.context + PVR71_CX_LISTS_STATE, d->piece[PVR_DRAW_LISTS_STATE].range.va);
	pvr_share_w64(share, d->geometry.context + PVR71_CX_TILER_STATE, d->piece[PVR_DRAW_STATE].range.va);
	pvr_share_w64(share, d->fragment.context + PVR71_CX_PIXEL_STATE, d->piece[PVR_DRAW_STATE].range.va + PVR_DRAW_PIXEL_STATE);
	pvr_lists_add(lists, &d->everyone);
	d->phase = PVR_DRAW_OPEN;
	vm->mmu.flush(share->ctx);
	return PVR_MMU_OK;
}

/* the jobs that are done counted; how many pictures are since the last time */
static inline uint32_t
pvr_draw_look(struct pvr_draw *d)
{
	(void)pvr_queue_look(&d->geometry);
	return pvr_queue_look(&d->fragment);
}

static inline bool
pvr_draw_idle(const struct pvr_draw *d, const struct pvr_tiles *t)
{
	return t->used == 0 || pvr_queue_job(&d->fragment, t->used) == PVR_JOB_DONE;
}

/*
 * A place for a picture's triangles: one that is idle and large enough, else a new one, else one that has a picture. The
 * smallest that will do, and of those with a picture the one that got its last picture first. 0, or a negative with
 * *place as it was. After a new one the address space is not settled.
 */
static inline int
pvr_draw_place(struct pvr_draw *d, const struct pvr_share *s, uint32_t width, uint32_t height, uint32_t samples_log2,
    struct pvr_tiles **place)
{
	const uint32_t side = pvr_tiles_side(width, height);
	struct pvr_tiles *idle = NULL, *busy = NULL, *none = NULL, *spare = NULL;
	int why;

	if (d->phase != PVR_DRAW_OPEN || d->geometry.dead || d->fragment.dead) {
		return PVR_DRAW_DEAD;
	}
	for (uint32_t i = 0; i < PVR_DRAW_TILES; i++) {
		struct pvr_tiles *t = &d->tiles[i];
		const bool rests = pvr_draw_idle(d, t);

		if (t->phase == PVR_TILES_NONE) {
			none = t;
		} else if (pvr_tiles_fit(t, side, samples_log2)) {
			if (rests && (idle == NULL || t->side < idle->side)) {
				idle = t;
			}
			if (!rests && (busy == NULL || (int32_t)(t->used - busy->used) < 0)) {
				busy = t;
			}
		} else if (t->phase == PVR_TILES_OPEN && rests) {
			spare = t;
		}
	}
	if (idle == NULL && none != NULL) {
		why = pvr_tiles_open(none, d->vm, d->io, d->lists, d->everyone.block, side, samples_log2);
		if (why == PVR_MMU_OK) {
			idle = none;
		} else {
			pvr_tiles_leave(none, false);
			if (busy == NULL) {
				return PVR_DRAW_NO_ROOM;
			}
		}
	}
	if (idle == NULL && busy == NULL) {
		if (spare != NULL) {
			pvr_tiles_leave(spare, true);           /* all of them are too small: one makes room for a larger one */
			(void)pvr_tiles_left(spare, s);
		}
		return PVR_DRAW_LATER;
	}
	*place = idle != NULL ? idle : busy;
	return 0;
}

/* places that are being given up carried on with, the caller rings. true: one is still on its way */
static inline bool
pvr_draw_tidy(struct pvr_draw *d, const struct pvr_share *s)
{
	bool on_its_way = false;

	for (uint32_t i = 0; i < PVR_DRAW_TILES; i++) {
		if (d->tiles[i].phase > PVR_TILES_OPEN) {
			on_its_way |= pvr_tiles_left(&d->tiles[i], s) != PVR_LET_GO_DONE;
		}
	}
	return on_its_way;
}

/* the commands, once the pass has everything */
static inline void
pvr_draw_commands(struct pvr_draw *d, const struct pvr_pass *p, const struct pvr_tiles_turn *turn, uint32_t number)
{
	uint32_t *const commands[3] = { d->sorts, d->colours, d->spills };

	__builtin_memset(d->colours, 0, sizeof(d->colours));
	__builtin_memset(d->spills, 0, sizeof(d->spills));
	pvr_pass_geometry(d->sorts, p);
	pvr_pass_fragment(d->colours, p);
	pvr_pass_fragment_spill(d->spills, p);
	for (uint32_t i = 0; i < 3; i++) {
		commands[i][PVR71_PJ_NUMBER] = number;
		commands[i][PVR71_PJ_TARGET] = PVR71_VA_UNCACHED | turn->target;
	}
	d->sorts[PVR71_PJ_LET_GO] = PVR71_VA_UNCACHED | turn->free.word;
	d->sorts[PVR71_PJ_LET_GO + 1] = turn->free.value;
}

/*
 * A picture sent, its triangles in `place` (pvr_draw_place()). p: whole but for what is the kernel's, which is put in
 * here. sorts, colours: what each half waits for. Its number in *number, that of a job of d->fragment. 0, or a negative
 * with nothing sent. The caller rings; the address space has to be settled.
 */
static inline int
pvr_draw_send(struct pvr_draw *d, const struct pvr_share *s, struct pvr_tiles *place, struct pvr_pass *p, struct pvr_draw_waits sorts,
    struct pvr_draw_waits colours, uint32_t *number)
{
	const struct pvr_share_io *io = d->vm->mmu.pool->io;
	const struct pvr_tiles_turn turn = pvr_tiles_turn(place);
	const struct pvr_task first = { .type = PVR71_JOB_GEOMETRY, .body = d->sorts, .body_words = PVR_GEOMETRY_WORDS,
		.waits = sorts.wait, .n_waits = sorts.n, .before = turn.free, .also = turn.sorted, .counters = turn.counters };
	const struct pvr_task second = { .type = PVR71_JOB_FRAGMENT, .body = d->colours, .body_words = PVR_DRAW_PIXEL_WORDS,
		.spill = p->spill.images > p->end.images ? d->spills : NULL,
		.waits = colours.wait, .n_waits = colours.n, .partial = turn.sorted, .also = turn.coloured, .counters = turn.counters };
	uint32_t kick[14];
	int first_end, second_end, why;

	if (d->phase != PVR_DRAW_OPEN || d->geometry.dead || d->fragment.dead) {
		return PVR_DRAW_DEAD;
	}
	if (!pvr_pass_valid(p) || !pvr_tiles_fit(place, pvr_tiles_side(p->width, p->height), p->samples_log2)) {
		return PVR_DRAW_BAD;
	}
	p->regions = turn.regions;
	p->borders = p->zeros = d->piece[PVR_DRAW_ZEROS].range.va;
	pvr_draw_commands(d, p, &turn, d->fragment.sent + 1);
	if ((first_end = pvr_queue_stage(&d->geometry, &first, &kick[0])) < 0 ||
	    (second_end = pvr_queue_stage(&d->fragment, &second, &kick[7])) < 0) {
		why = first_end < 0 ? first_end : second_end;
		return why == PVR_QUEUE_FULL ? PVR_DRAW_LATER : why == PVR_QUEUE_DEAD ? PVR_DRAW_DEAD : PVR_DRAW_BAD;
	}
	why = pvr_kccb_post(io, s, PVR71_CMD_KICK_PICTURE, kick, 14, 0, d->vm->mmu.flush);
	if (why < 0) {
		return why == PVR_KCCB_FULL ? PVR_DRAW_LATER : PVR_DRAW_DEAD;
	}
	(void)pvr_queue_keep(&d->geometry, &first, first_end);
	*number = pvr_queue_keep(&d->fragment, &second, second_end);
	pvr_tiles_taken(place, *number);
	return 0;
}

/* a reset broke one of the two: no picture that was not done will be. How many */
static inline uint32_t
pvr_draw_kill(struct pvr_draw *d)
{
	(void)pvr_queue_kill(&d->geometry);
	return pvr_queue_kill(&d->fragment);
}

/* the end of it: no picture is sent any more. known: the firmware that runs may know of it. Also behind pvr_draw_leave()
 * itself, when the firmware was restarted meanwhile */
static inline void
pvr_draw_leave(struct pvr_draw *d, bool known)
{
	if (d->phase == PVR_DRAW_NONE) {
		return;
	}
	if (d->phase == PVR_DRAW_OPEN) {
		d->phase = PVR_DRAW_TILES_GO;
	}
	for (uint32_t i = 0; i < PVR_DRAW_TILES; i++) {
		if (d->tiles[i].phase != PVR_TILES_NONE) {
			pvr_tiles_leave(&d->tiles[i], known);
		}
	}
	if (!known || d->fragment.sent == 0) {
		d->phase = PVR_DRAW_LEAVING;
	}
	if (d->phase == PVR_DRAW_LEAVING) {
		pvr_lists_remove(d->lists, &d->everyone);
		pvr_freelist_leave(&d->everyone);
		for (uint32_t i = 0; i < PVR_DRAW_PIECES; i++) {
			pvr_vm_unmap(d->vm, &d->piece[i]);
		}
	}
}

static inline int
pvr_draw_asks(struct pvr_draw *d, const struct pvr_share *s)
{
	const struct pvr_share_io *io = d->vm->mmu.pool->io;

	switch (d->phase) {
	case PVR_DRAW_TILES_GO:
		return pvr_draw_tidy(d, s) ? PVR_LET_GO_LATER : PVR_LET_GO_DONE;
	case PVR_DRAW_LIST_GOES:
		return pvr_let_go(&d->go, io, s, PVR71_CLEAN_LIST, d->everyone.block, d->vm->mmu.flush);
	case PVR_DRAW_GEOMETRY_GOES:
		return pvr_let_go(&d->go, io, s, PVR71_CLEAN_CONTEXT, d->geometry.context, d->vm->mmu.flush);
	default:
		return pvr_let_go(&d->go, io, s, PVR71_CLEAN_CONTEXT, d->fragment.context, d->vm->mmu.flush);
	}
}

/* ... carried on with: a PVR_LET_GO_ number. The caller rings, and has page table changes forgotten (pvr_vm_settled()).
 * LATER for as long as a job of it runs, or another queue waits for one */
static inline int
pvr_draw_left(struct pvr_draw *d, const struct pvr_share *s)
{
	struct pvr_pool *const pool = d->vm != NULL ? d->vm->mmu.pool : NULL;
	bool gone;

	if (d->phase == PVR_DRAW_NONE) {
		return PVR_LET_GO_DONE;
	}
	if (d->phase != PVR_DRAW_LEAVING) {
		const int why = pvr_draw_asks(d, s);
		if (why == PVR_LET_GO_DONE) {
			d->phase++;
			pvr_draw_leave(d, true);
		}
		return why == PVR_LET_GO_NEVER ? why : PVR_LET_GO_LATER;
	}
	gone = !pvr_draw_tidy(d, s) && pvr_freelist_left(&d->everyone);
	for (uint32_t i = 0; i < PVR_DRAW_PIECES; i++) {
		gone = pvr_vm_gone(d->vm, &d->piece[i]) && gone;
	}
	(void)pvr_draw_look(d);
	gone = (d->geometry.pages == 0 || pvr_queue_close(&d->geometry, pool)) && gone;
	gone = (d->fragment.pages == 0 || pvr_queue_close(&d->fragment, pool)) && gone;
	if (!gone) {
		return PVR_LET_GO_LATER;
	}
	if (d->memory.pages != 0) {
		d->io->give(d->io->ctx, &d->memory);
	}
	if (d->block != 0) {
		(void)pvr_pool_give(pool, d->block, 1);
	}
	__builtin_memset(d, 0, sizeof(*d));
	return PVR_LET_GO_DONE;
}

#endif /* _HAKIOS_PVR_DRAW_H_ */
