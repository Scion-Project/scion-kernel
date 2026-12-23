/* SPDX-License-Identifier: MIT-0 */
/*
 * Frames one after another from a stream of the Pixel 10's camera receiver into a few pieces of memory in turn. A frame's
 * place has to be known before the frame starts, so the next one is given at each start. lga_fe_ring_look() is called every
 * millisecond or so (a frame lasts 16 or more): it reads what is new, gives the next place, and says which frame is
 * finished. A frame counts only when the hardware wrote its own number into the record that goes with it; one that was
 * missed is counted in `lost`, and the pieces stay in step because the number says where the frame is.
 *
 * Plain C, tested as hakios.lga_fe.h says; sources as there. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_FE_RING_H_
#define _HAKIOS_LGA_FE_RING_H_

#include "hakios.lga_fe_stream.h"

#define LGA_FE_RING_MOST        4

struct lga_fe_ring {
	struct lga_fe *fe;
	unsigned stream, slots;                 /* slots: 2 to LGA_FE_RING_MOST */
	struct lga_fe_input in;
	struct lga_fe_output out;               /* the part stored and the stride; the rest from the two below */
	uint64_t address[LGA_FE_RING_MOST];
	uint64_t record[LGA_FE_RING_MOST];
	/* the record's number of a slot, or that number wiped out, as the hardware sees memory */
	uint64_t (*number)(void *ctx, unsigned slot);
	void (*wipe)(void *ctx, unsigned slot);
	void *ctx;
	uint64_t armed, finished;               /* the numbers of the next frame to be given a place, and to end */
	uint32_t errors, lost;                  /* errors: every bit seen */
};

#define LGA_FE_NO_NUMBER        (~0ULL)         /* a wiped record's */

static inline const char *
lga_fe_ring_arm(struct lga_fe_ring *r)
{
	const unsigned slot = (unsigned)(r->armed % r->slots);
	const char *why;
	r->out.address = r->address[slot];
	r->out.record = r->record[slot];
	r->out.number = r->armed;
	r->wipe(r->ctx, slot);
	why = lga_fe_stream_arm(r->fe, r->stream, &r->in, &r->out);
	if (why == NULL) {
		r->armed++;
	}
	return why;
}

/* the stream set and running, waiting for the first frame; the caller then lets the sensor go */
static inline const char *
lga_fe_ring_start(struct lga_fe_ring *r)
{
	const char *why = r->slots >= 2 && r->slots <= LGA_FE_RING_MOST ? NULL : "the frames need two to four places";
	r->armed = r->finished = 0;
	r->errors = r->lost = 0;
	for (unsigned slot = 0; why == NULL && slot < r->slots; slot++) {
		r->out.address = r->address[slot];
		r->out.record = r->record[slot];
		why = lga_fe_output_fits(&r->in, &r->out);
	}
	if (why == NULL) {
		why = lga_fe_stream_set(r->fe, r->stream, &r->in);
	}
	if (why == NULL) {
		why = lga_fe_ring_arm(r);
	}
	if (why == NULL) {
		lga_fe_stream_on(r->fe, r->stream);
	}
	return why;
}

/* true when a frame is finished: *slot is where it is and *number which it was, counted from 0 */
static inline bool
lga_fe_ring_look(struct lga_fe_ring *r, unsigned *slot, uint64_t *number)
{
	uint32_t errors;
	const uint32_t news = lga_fe_stream_news(r->fe, r->stream, &errors);
	bool done = false;
	r->errors |= errors;
	if ((news & LGA_FE_DONE) != 0) {
		/* the newest first: a look that came late finds two of them */
		for (uint64_t n = r->armed; !done && n > r->finished && r->armed - n < r->slots; n--) {
			const unsigned at = (unsigned)((n - 1) % r->slots);
			if (r->number(r->ctx, at) == n - 1) {
				r->lost += (uint32_t)(n - 1 - r->finished);
				r->finished = n;
				*slot = at;
				*number = n - 1;
				done = true;
			}
		}
	}
	if ((news & LGA_FE_START) != 0) {
		(void)lga_fe_ring_arm(r);       /* looked at in lga_fe_ring_start(): it fits */
	}
	return done;
}

static inline const char *
lga_fe_ring_stop(struct lga_fe_ring *r)
{
	return lga_fe_stream_off(r->fe, r->stream);
}

#endif /* _HAKIOS_LGA_FE_RING_H_ */
