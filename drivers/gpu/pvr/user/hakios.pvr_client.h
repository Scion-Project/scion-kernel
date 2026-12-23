/* SPDX-License-Identifier: MIT-0 */
/*
 * One program's connection to a PowerVR core (hakios.pvr_user.h): an address space, the memory in it by handle, its two
 * queues, and what became of its jobs. Plain C with no kernel headers (tools/pvr_user_test.c); the kernel's own first
 * pictures go the same way (drivers/soc/lga/gpu/hakios.lga_gpu_draw.h).
 *
 * Nothing here waits. pvr_client_look() takes one step of everything that takes time, whenever the firmware may have news:
 *   jobs           counted when done; a queue in which one hung is ended, and a new one made for the next job
 *   memory         given up by the program: its last jobs, then the page tables, then the GPU's memory of those and the
 *                  jobs sent meanwhile, which could still name it, then the GPU's cache; only then its owner has it back
 *   the end        the same for everything, until pvr_client_gone()
 * What cannot be done now says PVR_CLIENT_LATER, and is asked again after a look.
 *
 * What a program cannot do: name memory of another connection (other page tables), get at the core's own lists (not in
 * its page tables where the firmware takes a second catalogue, and pictures of programs are refused where it does not),
 * have memory go to somebody else while the GPU can still write to it, or go on for ever after its jobs hung.
 *
 * The caller holds one lock around everything here, and rings the firmware after a send or a look that says so.
 */
#ifndef _HAKIOS_PVR_CLIENT_H_
#define _HAKIOS_PVR_CLIENT_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_compute.h"
#include "hakios.pvr_draw.h"
#include "hakios.pvr_line.h"
#include "hakios.pvr_take.h"

#define PVR_CLIENT_MEMORIES     4096u           /* handles */
#define PVR_CLIENT_BYTES_MOST   0x100000000ull  /* 4 GiB of a connection's own */
#define PVR_CLIENT_HANGS        16u             /* times it can hang the core; then it gets no more work */

enum {
	PVR_CLIENT_BAD = -1,                    /* refused, and would be again */
	PVR_CLIENT_LATER = -2,                  /* ask again after a look */
	PVR_CLIENT_NO_ROOM = -3,
	PVR_CLIENT_ENDED = -4,                  /* no more work from this one */
};

/* pieces of memory and to whom they go back */
struct pvr_client_io {
	/* where the memory at `off` is, and in *len how far it goes on from there: whole 16 KiB, also at the end */
	uint64_t (*where)(void *ctx, void *owner, uint64_t off, uint64_t *len);
	void (*back)(void *ctx, void *owner);           /* nothing on the GPU can reach it any more */
	void *ctx;
};

enum pvr_memory_state {
	PVR_MEMORY_NONE, PVR_MEMORY_HELD,
	PVR_MEMORY_GOES,                        /* mapped until its last jobs are gone */
	PVR_MEMORY_LEFT,                        /* unmapped; those sent till then may still use it */
	PVR_MEMORY_DROPPED,                     /* nothing uses it: the cache is being emptied */
};

struct pvr_client_memory {
	struct pvr_buffer at;
	void *owner;
	uint64_t last[PVR_USER_QUEUES];         /* going: the places that have to be gone first */
	uint32_t next;                          /* going: the next that is */
	enum pvr_memory_state state;
};

struct pvr_client {
	struct pvr_client *next;                /* the caller's list */
	struct pvr_vm vm;
	const struct pvr_pages_io *pages;
	const struct pvr_client_io *io;
	struct pvr_lists *lists;
	uint32_t *ids;                          /* the last number given to a context, for the whole core */
	struct pvr_client_memory *memory;       /* PVR_CLIENT_MEMORIES; a handle is a place in it, and 1 */
	uint32_t goes;                          /* the first handle that is going; 0: none */
	uint32_t held, search;                  /* how many are, and where a free one may be */
	uint64_t bytes;
	struct pvr_draw draw;
	struct pvr_compute compute;
	struct pvr_line line[PVR_USER_QUEUES];
	bool trusted;                           /* the kernel's own: pictures without the second catalogue */
	bool ending;
	uint32_t hangs;                         /* resets that were its own jobs' doing */
	bool stuck;                             /* the firmware does not let go: only a restart helps */
	struct pvr_pass pass;                   /* the job being taken: too large for a kernel's stack */
};

/* memory: PVR_CLIENT_MEMORIES zeros of the caller's, until pvr_client_gone(). 0 or a negative with nothing taken */
static inline int
pvr_client_open(struct pvr_client *c, struct pvr_pool *pool, struct pvr_forget *forget, uint64_t reserved_pa,
    const uint64_t ranges[PVR_MMU_RANGES], bool guarded, struct pvr_lists *lists, uint32_t *ids, const struct pvr_pages_io *pages,
    const struct pvr_client_io *io, struct pvr_client_memory *memory, bool trusted, void (*flush)(void *ctx))
{
	__builtin_memset(c, 0, sizeof(*c));
	if (pvr_vm_init(&c->vm, pool, forget, reserved_pa, ranges, guarded, flush) != PVR_MMU_OK) {
		return PVR_CLIENT_NO_ROOM;
	}
	c->lists = lists;
	c->ids = ids;
	c->pages = pages;
	c->io = io;
	c->memory = memory;
	c->trusted = trusted;
	return 0;
}

/* -- memory -- */

static inline struct pvr_client_memory *
pvr_client_held(struct pvr_client *c, uint32_t handle)
{
	return handle != 0 && handle <= PVR_CLIENT_MEMORIES && c->memory[handle - 1].state == PVR_MEMORY_HELD ? &c->memory[handle - 1] : NULL;
}

/* on with it once every job sent so far is gone */
static inline void
pvr_client_after_all(const struct pvr_client *c, struct pvr_client_memory *m, enum pvr_memory_state state)
{
	m->state = state;
	for (uint32_t i = 0; i < PVR_USER_QUEUES; i++) {
		m->last[i] = c->line[i].sent;
	}
}

static inline void
pvr_client_goes(struct pvr_client *c, uint32_t handle)
{
	struct pvr_client_memory *m = &c->memory[handle - 1];

	pvr_client_after_all(c, m, PVR_MEMORY_GOES);
	m->next = c->goes;
	c->goes = handle;
	c->held--;
}

static inline int
pvr_client_map(struct pvr_client *c, const struct pvr_client_memory *m, uint64_t size, bool read_only)
{
	for (uint64_t off = 0, len = 0; off < size; off += len) {
		const uint64_t pa = c->io->where(c->io->ctx, m->owner, off, &len);
		int why;
		if (pa == 0 || len == 0 || ((pa | len) & (PVR_PAGES_BYTES - 1)) != 0) {
			return PVR_CLIENT_BAD;
		}
		len = len < size - off ? len : size - off;
		if ((why = pvr_vm_back(&c->vm, &m->at, off, pa, len, read_only)) != PVR_MMU_OK) {
			return why == PVR_MMU_FULL ? PVR_CLIENT_NO_ROOM : PVR_CLIENT_BAD;
		}
	}
	return 0;
}

/*
 * Memory put into the address space. size: whole 16 KiB. The owner's memory is this side's from here until ->back() says
 * otherwise, unless the answer is negative and *handle 0: then nothing of it was ever mapped, and it is the caller's still
 */
static inline int
pvr_client_add(struct pvr_client *c, uint32_t heap, uint64_t size, bool read_only, void *owner, uint32_t *handle)
{
	static const enum pvr_heap_kind kind[PVR_USER_HEAPS] = { PVR_HEAP_GENERAL, PVR_HEAP_PDS, PVR_HEAP_USC, PVR_HEAP_LISTS, PVR_HEAP_RECORDS,
		PVR_HEAP_STATES };
	struct pvr_client_memory *m;
	uint32_t at = c->search;
	int why;

	*handle = 0;
	if (c->ending) {
		return PVR_CLIENT_ENDED;
	}
	if (heap >= PVR_USER_HEAPS || size == 0 || (size & (PVR_PAGES_BYTES - 1)) != 0 || size > PVR_CLIENT_BYTES_MOST) {
		return PVR_CLIENT_BAD;
	}
	if (size > PVR_CLIENT_BYTES_MOST - c->bytes) {
		return PVR_CLIENT_NO_ROOM;
	}
	for (uint32_t i = 0; i < PVR_CLIENT_MEMORIES && c->memory[at].state != PVR_MEMORY_NONE; i++) {
		at = (at + 1) % PVR_CLIENT_MEMORIES;
	}
	m = &c->memory[at];
	if (m->state != PVR_MEMORY_NONE) {
		return PVR_CLIENT_NO_ROOM;
	}
	*m = (struct pvr_client_memory){ .owner = owner };
	if ((why = pvr_vm_reserve(&c->vm, &m->at, kind[heap], size, 0)) != PVR_MMU_OK) {
		return why == PVR_MMU_FULL ? PVR_CLIENT_NO_ROOM : PVR_CLIENT_BAD;
	}
	*handle = at + 1;
	m->state = PVR_MEMORY_HELD;
	c->search = (at + 1) % PVR_CLIENT_MEMORIES;
	c->bytes += size;
	c->held++;
	if ((why = pvr_client_map(c, m, size, read_only)) != 0) {
		pvr_client_goes(c, *handle);
	}
	return why;
}

/* the program needs it no more; the handle is nobody's from now on */
static inline int
pvr_client_free(struct pvr_client *c, uint32_t handle)
{
	if (pvr_client_held(c, handle) == NULL) {
		return PVR_CLIENT_BAD;
	}
	pvr_client_goes(c, handle);
	return 0;
}

/* one step for memory on its way out. True: it is out */
static inline bool
pvr_client_memory_step(struct pvr_client *c, struct pvr_client_memory *m)
{
	const bool idle = m->last[PVR_USER_PICTURES] <= c->line[PVR_USER_PICTURES].gone &&
	    m->last[PVR_USER_COMPUTE] <= c->line[PVR_USER_COMPUTE].gone;

	if (m->state == PVR_MEMORY_GOES && idle) {
		pvr_vm_unmap(&c->vm, &m->at, false);
		pvr_client_after_all(c, m, PVR_MEMORY_LEFT);    /* also those sent since the program gave it up */
	} else if (m->state == PVR_MEMORY_LEFT && idle && pvr_vm_drop(&c->vm, &m->at)) {
		m->state = PVR_MEMORY_DROPPED;
	}
	return m->state == PVR_MEMORY_DROPPED && pvr_vm_release(&c->vm, &m->at);
}

/* those on their way out brought on */
static inline void
pvr_client_memory_look(struct pvr_client *c)
{
	for (uint32_t *at = &c->goes; *at != 0;) {
		struct pvr_client_memory *m = &c->memory[*at - 1];
		const uint64_t size = m->at.range.size;

		if (!pvr_client_memory_step(c, m)) {
			at = &m->next;
			continue;
		}
		*at = m->next;
		c->bytes -= size;
		c->io->back(c->io->ctx, m->owner);
		*m = (struct pvr_client_memory){ 0 };
	}
}

/* -- jobs -- */

/* what one half waits for, as the queues know it. False: a job that was never sent */
static inline bool
pvr_client_waits(struct pvr_client *c, const struct pvr_user_waits *from, struct pvr_wait to[PVR_QUEUE_WAITS], uint32_t *n)
{
	struct pvr_queue *const queue[PVR_USER_QUEUES] = { &c->draw.fragment, &c->compute.queue };

	_Static_assert(PVR_USER_WAITS <= PVR_QUEUE_WAITS, "a job's waits fit into a queue's");
	*n = 0;
	for (uint32_t i = 0; i < PVR_USER_WAITS; i++) {
		const uint32_t q = PVR_USER_JOB_QUEUE(from->job[i]);
		const uint64_t place = PVR_USER_JOB_PLACE(from->job[i]);

		if (from->job[i] == 0) {
			continue;
		}
		if (q >= PVR_USER_QUEUES || place == 0 || place > c->line[q].sent) {
			return false;
		}
		if (place > c->line[q].over) {
			to[(*n)++] = (struct pvr_wait){ queue[q], pvr_line_number(&c->line[q], place) };
		}
	}
	return true;
}

static inline uint32_t
pvr_client_ids(struct pvr_client *c, uint32_t n)
{
	const uint32_t first = *c->ids + 1;

	*c->ids += n;
	return first;
}

/* a queue's answer as this side's */
static inline int
pvr_client_answer(int why)
{
	switch (why) {
	case 0: return 0;
	case PVR_QUEUE_BAD: return PVR_CLIENT_BAD;
	case PVR_DRAW_NO_ROOM: return PVR_CLIENT_NO_ROOM;
	default: return PVR_CLIENT_LATER;               /* full, or dead: a look makes room, or a new queue */
	}
}

static inline int
pvr_client_picture(struct pvr_client *c, const struct pvr_share *s, const struct pvr_user_job *job, uint32_t *number)
{
	struct pvr_wait vertices[PVR_QUEUE_WAITS], pixels[PVR_QUEUE_WAITS];
	struct pvr_draw_waits sorts = { vertices, 0 }, colours = { pixels, 0 };
	struct pvr_tiles *place;
	int why;

	_Static_assert((int)PVR_DRAW_BAD == (int)PVR_QUEUE_BAD && (int)PVR_DRAW_NO_ROOM < (int)PVR_QUEUE_DEAD, "one switch for both");
	if (!(c->vm.mmu.guarded != 0 || c->trusted) || !pvr_user_pass_take(&c->pass, &job->pass) ||
	    !pvr_client_waits(c, &job->vertices, vertices, &sorts.n) || !pvr_client_waits(c, &job->pixels, pixels, &colours.n)) {
		return PVR_CLIENT_BAD;
	}
	if (c->draw.phase == PVR_DRAW_NONE && pvr_draw_open(&c->draw, &c->vm, c->pages, c->lists, pvr_client_ids(c, 2)) != PVR_MMU_OK) {
		pvr_draw_leave(&c->draw, false);        /* looks bring it to its end */
		return PVR_CLIENT_NO_ROOM;
	}
	why = pvr_draw_place(&c->draw, s, c->pass.width, c->pass.height, c->pass.samples_log2, &place);
	if (why != 0) {
		return pvr_client_answer(why);
	}
	if (!pvr_vm_settled(&c->vm)) {
		return PVR_CLIENT_LATER;
	}
	return pvr_client_answer(pvr_draw_send(&c->draw, s, place, &c->pass, sorts, colours, number));
}

static inline int
pvr_client_grid(struct pvr_client *c, const struct pvr_share *s, const struct pvr_user_job *job, uint32_t *number)
{
	struct pvr_wait waits[PVR_QUEUE_WAITS];
	uint32_t n, flags;

	if (!pvr_take_in(job->grid.list, PVR_HEAP_GENERAL_BASE, PVR_HEAP_GENERAL_SIZE, 32) || !pvr_scratch_valid(job->grid.scratch) ||
	    (job->grid.flags & ~PVR_USER_GRID_FLAGS) != 0 || !pvr_client_waits(c, &job->vertices, waits, &n)) {
		return PVR_CLIENT_BAD;
	}
	if (c->compute.phase == PVR_COMPUTE_NONE && pvr_compute_open(&c->compute, &c->vm, c->pages, pvr_client_ids(c, 1)) != PVR_MMU_OK) {
		pvr_compute_leave(&c->compute, false);
		return PVR_CLIENT_NO_ROOM;
	}
	if (!pvr_vm_settled(&c->vm)) {
		return PVR_CLIENT_LATER;
	}
	flags = ((job->grid.flags & PVR_USER_GRID_ATOMICS) != 0 ? PVR71_CJ_ATOMICS : 0) |
	    ((job->grid.flags & PVR_USER_GRID_WAITS) != 0 ? PVR71_CJ_GROUP_WAITS : 0);
	return pvr_client_answer(pvr_compute_send(&c->compute, s, job->grid.list, job->grid.scratch, flags, waits, n, number));
}

/* a job sent, its name in job->number. job: the kernel's own copy, all of it looked at here. 0 or a negative with nothing sent */
static inline int
pvr_client_submit(struct pvr_client *c, const struct pvr_share *s, struct pvr_user_job *job)
{
	uint32_t number = 0;
	int why;

	if (c->ending || c->hangs >= PVR_CLIENT_HANGS) {
		return PVR_CLIENT_ENDED;
	}
	if (job->size != sizeof(*job) || job->queue >= PVR_USER_QUEUES) {
		return PVR_CLIENT_BAD;
	}
	why = job->queue == PVR_USER_PICTURES ? pvr_client_picture(c, s, job, &number) : pvr_client_grid(c, s, job, &number);
	if (why == 0) {
		job->number = PVR_USER_JOB(job->queue, pvr_line_sent(&c->line[job->queue], number));
	}
	return why;
}

/* enum pvr_user_state, or PVR_CLIENT_BAD for a job that was never sent */
static inline int
pvr_client_job(const struct pvr_client *c, uint64_t job)
{
	const uint32_t q = PVR_USER_JOB_QUEUE(job);
	const uint64_t place = PVR_USER_JOB_PLACE(job);

	if (q >= PVR_USER_QUEUES || place == 0 || place > c->line[q].sent) {
		return PVR_CLIENT_BAD;
	}
	return place > c->line[q].over ? PVR_USER_NOT_YET : pvr_line_failed(&c->line[q], place) ? PVR_USER_FAILED : PVR_USER_DONE;
}

/* is anything on its way that a look would bring on */
static inline bool
pvr_client_busy(const struct pvr_client *c)
{
	return c->ending || c->goes != 0 || c->line[0].gone != c->line[0].sent || c->line[1].gone != c->line[1].sent ||
	    c->draw.phase > PVR_DRAW_OPEN || c->compute.phase > PVR_COMPUTE_OPEN || !pvr_vm_settled(&c->vm);
}

/* one step of everything. The caller rings, and sends a "forget" if the address space is not settled then */
static inline void
pvr_client_look(struct pvr_client *c, const struct pvr_share *s)
{
	int draw = PVR_LET_GO_DONE, compute = PVR_LET_GO_DONE;

	if (c->draw.phase == PVR_DRAW_OPEN) {
		(void)pvr_draw_look(&c->draw);
		pvr_line_done(&c->line[PVR_USER_PICTURES], c->draw.fragment.done);
		draw = pvr_draw_tidy(&c->draw, s);
		if (c->draw.geometry.dead || c->draw.fragment.dead || c->ending) {
			pvr_draw_leave(&c->draw, true);
		}
	}
	if (c->draw.phase > PVR_DRAW_OPEN && (draw = pvr_draw_left(&c->draw, s)) == PVR_LET_GO_DONE) {
		pvr_line_new(&c->line[PVR_USER_PICTURES]);
	}
	if (c->compute.phase == PVR_COMPUTE_OPEN) {
		(void)pvr_compute_look(&c->compute, s);
		pvr_line_done(&c->line[PVR_USER_COMPUTE], c->compute.over);
		if (c->compute.queue.dead || c->ending) {
			pvr_compute_leave(&c->compute, true);
		}
	}
	if (c->compute.phase > PVR_COMPUTE_OPEN && (compute = pvr_compute_left(&c->compute, s)) == PVR_LET_GO_DONE) {
		pvr_line_new(&c->line[PVR_USER_COMPUTE]);
	}
	c->stuck = c->stuck || draw == PVR_LET_GO_NEVER || compute == PVR_LET_GO_NEVER;
	pvr_client_memory_look(c);
}

/* a context's number is one of its queues' */
static inline bool
pvr_client_draws(const struct pvr_client *c, uint32_t id)
{
	return c->draw.phase != PVR_DRAW_NONE && (id == c->draw.geometry.id || id == c->draw.fragment.id);
}

static inline bool
pvr_client_computes(const struct pvr_client *c, uint32_t id)
{
	return c->compute.phase != PVR_COMPUTE_NONE && id == c->compute.queue.id;
}

/*
 * The firmware reset a context: `id`, or everyone's. culprit: whose job was the reason, or 0. Was it one of this
 * connection's
 */
static inline bool
pvr_client_kill(struct pvr_client *c, bool everyone, uint32_t id, uint32_t culprit)
{
	const bool draw = c->draw.phase != PVR_DRAW_NONE && (everyone || pvr_client_draws(c, id));
	const bool compute = c->compute.phase != PVR_COMPUTE_NONE && (everyone || pvr_client_computes(c, id));

	c->hangs += pvr_client_draws(c, culprit) || pvr_client_computes(c, culprit);
	if (draw) {
		(void)pvr_draw_kill(&c->draw);
		pvr_line_done(&c->line[PVR_USER_PICTURES], c->draw.fragment.done);
		pvr_line_fail(&c->line[PVR_USER_PICTURES]);
	}
	if (compute) {
		(void)pvr_queue_kill(&c->compute.queue);
		pvr_line_done(&c->line[PVR_USER_COMPUTE], c->compute.over);
		pvr_line_fail(&c->line[PVR_USER_COMPUTE]);
	}
	return draw || compute;
}

/* the firmware is another one and knows nothing. Behind pvr_client_kill() of everyone */
static inline void
pvr_client_restarted(struct pvr_client *c)
{
	pvr_draw_leave(&c->draw, false);
	if (c->compute.phase != PVR_COMPUTE_NONE) {
		pvr_compute_leave(&c->compute, false);
	}
	c->stuck = false;
}

/* the program went, or wants to: looks from now on until it is gone */
static inline void
pvr_client_end(struct pvr_client *c)
{
	c->ending = true;
	for (uint32_t i = 1; i <= PVR_CLIENT_MEMORIES && c->held != 0; i++) {
		if (c->memory[i - 1].state == PVR_MEMORY_HELD) {
			pvr_client_goes(c, i);
		}
	}
}

/* true, once: nothing is left, and all memory went back */
static inline bool
pvr_client_gone(struct pvr_client *c)
{
	return c->ending && c->goes == 0 && c->draw.phase == PVR_DRAW_NONE && c->compute.phase == PVR_COMPUTE_NONE && pvr_vm_destroy(&c->vm);
}

#endif /* _HAKIOS_PVR_CLIENT_H_ */
