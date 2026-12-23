/* SPDX-License-Identifier: MIT-0 */
/*
 * One context's ring of work on a PowerVR core (the "client CCB"): the kernel fills it and the firmware empties it.
 * Plain C with no kernel headers (tools/pvr_queue_test.c).
 *
 * What goes in is one job at a time, in one piece: fences to wait for, the work, the word to write when it is done,
 * each with a 16-byte head that carries the job's number. The pixels of a picture have two things more between the first
 * and the second: a fence, and other work behind which that fence is not waited for (PVR71_JOB_SPILL). A piece never crosses the ring's end: one that would is
 * put at the start, behind a "padding" command over the rest. 16 bytes stay free behind every piece so that there is
 * always room for that command's head.
 *
 * How far the ring is filled is this side's own count. It is told to the firmware in the command that announces the
 * job (hakios.pvr_queue.h), never written to the ring's control block, which is the firmware's.
 */
#ifndef _HAKIOS_PVR_RING_H_
#define _HAKIOS_PVR_RING_H_

#include <stddef.h>
#include <stdint.h>
#include "hakios.pvr_fwif_71_job.h"
#include "hakios.pvr_fwif_71_render.h"
#include "hakios.pvr_fwshare.h"

#define PVR_RING_BODY_MAX       768u    /* words: with every fence a job still fits an empty ring wherever that starts */

enum {
	PVR_RING_BAD = -1,      /* a job that can never fit or is not whole, or a read offset outside the ring */
	PVR_RING_FULL = -2,     /* later */
};

struct pvr_ring {
	const struct pvr_share_io *io;
	uint32_t ctl, bytes;    /* offsets in the reserved range */
	uint32_t size;          /* a power of two */
	uint32_t written;       /* this side's count, 0..size - 16 */
};

struct pvr_fence {
	uint32_t word;          /* an offset in the reserved range */
	uint32_t value;
};

struct pvr_job {
	uint32_t type;                          /* PVR71_JOB_NOTHING or an engine's command */
	const uint32_t *body;                   /* its payload: a multiple of 16 bytes, or none */
	uint32_t body_words;
	const uint32_t *spill;                  /* as long as the body; NULL: there is none */
	const struct pvr_fence *fences;         /* at least one; with the three below an even number, for a piece in sixteens */
	uint32_t n_fences;
	struct pvr_fence partial;               /* the fence that `spill` does not wait at; word 0: there is none */
	struct pvr_fence done, also;            /* written by the firmware when the work is done. also: word 0: only one */
	uint32_t number;
};

static inline uint32_t
pvr_ring_head(const struct pvr_ring *r, uint32_t at, uint32_t type, uint32_t payload, uint32_t number)
{
	r->io->wr32(r->io->ctx, r->bytes + at, type);
	r->io->wr32(r->io->ctx, r->bytes + at + 4, payload);
	r->io->wr32(r->io->ctx, r->bytes + at + 8, number);
	r->io->wr32(r->io->ctx, r->bytes + at + 12, number);
	return at + PVR71_SZ_HEAD;
}

static inline uint32_t
pvr_ring_fence(const struct pvr_ring *r, uint32_t at, struct pvr_fence f)
{
	r->io->wr32(r->io->ctx, r->bytes + at, PVR71_VA_UNCACHED | f.word);
	r->io->wr32(r->io->ctx, r->bytes + at + 4, f.value);
	return at + 8;
}

static inline uint32_t
pvr_ring_body(const struct pvr_ring *r, uint32_t at, uint32_t type, const uint32_t *body, const struct pvr_job *job)
{
	at = pvr_ring_head(r, at, type, job->body_words * 4, job->number);
	for (uint32_t i = 0; i < job->body_words; i++, at += 4) {
		r->io->wr32(r->io->ctx, r->bytes + at, body[i]);
	}
	return at;
}

/*
 * The job written. The offset the ring is then filled to, or a negative with nothing changed that the firmware looks
 * at. It is not the ring's until pvr_ring_commit(): an announcement that did not go out leaves the ring as it was.
 */
static inline int
pvr_ring_write(const struct pvr_ring *r, const struct pvr_job *job)
{
	const uint32_t size = r->size, mask = size - 1, w = r->written;
	const uint32_t read = r->io->rd32(r->io->ctx, r->ctl + PVR71_RG_READ);
	const uint32_t pairs = job->n_fences + (job->partial.word != 0) + 1 + (job->also.word != 0);
	uint32_t bytes, room, at = w;

	if (read > mask || (read & 7) != 0 || (pairs & 1) != 0 || job->n_fences == 0 || job->n_fences > PVR71_FENCES_MAX ||
	    (job->body_words & 3) != 0 || job->body_words > PVR_RING_BODY_MAX || (job->type == PVR71_JOB_NOTHING && job->body_words != 0)) {
		return PVR_RING_BAD;
	}
	bytes = (3 + (job->partial.word != 0)) * PVR71_SZ_HEAD + pairs * 8 + job->body_words * 4 +
	    (job->spill != NULL ? PVR71_SZ_HEAD + job->body_words * 4 : 0);
	if (2 * bytes + PVR71_SZ_HEAD >= size) {
		return PVR_RING_BAD;            /* it would not fit even an empty ring that starts in the wrong place */
	}
	room = (read - w + size - 1) & mask;
	if (w + bytes + PVR71_SZ_HEAD > size) {
		if (room <= size - w + bytes) {
			return PVR_RING_FULL;
		}
		(void)pvr_ring_head(r, w, PVR71_JOB_PADDING, size - w - PVR71_SZ_HEAD, 0);
		at = 0;
	} else if (room <= bytes) {
		return PVR_RING_FULL;
	}
	at = pvr_ring_head(r, at, PVR71_JOB_FENCE, job->n_fences * 8, job->number);
	for (uint32_t i = 0; i < job->n_fences; i++) {
		at = pvr_ring_fence(r, at, job->fences[i]);
	}
	if (job->partial.word != 0) {
		at = pvr_ring_fence(r, pvr_ring_head(r, at, PVR71_JOB_FENCE_SPILL, 8, job->number), job->partial);
	}
	if (job->spill != NULL) {
		at = pvr_ring_body(r, at, PVR71_JOB_SPILL, job->spill, job);
	}
	at = pvr_ring_body(r, at, job->type, job->body, job);
	at = pvr_ring_head(r, at, PVR71_JOB_UPDATE, job->also.word != 0 ? 16 : 8, job->number);
	at = pvr_ring_fence(r, at, job->done);
	return (int)(job->also.word != 0 ? pvr_ring_fence(r, at, job->also) : at);
}

static inline void
pvr_ring_commit(struct pvr_ring *r, uint32_t end)
{
	r->written = end;
}

/* has the firmware gone through all of it: read and fenced both where this side stopped */
static inline int
pvr_ring_drained(const struct pvr_ring *r)
{
	return r->io->rd32(r->io->ctx, r->ctl + PVR71_RG_READ) == r->written &&
	       r->io->rd32(r->io->ctx, r->ctl + PVR71_RG_FENCED) == r->written;
}

#endif /* _HAKIOS_PVR_RING_H_ */
