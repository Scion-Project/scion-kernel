/* SPDX-License-Identifier: MIT-0 */
/*
 * Finished surfaces shown as they are, one after another, with nothing copied ("direct scan-out"): who holds which
 * surface, apart from the kernel so that a host test can hold it (tools/disp_flip_test.c, tools/disp-flip-test.sh). It
 * touches no hardware: the display core (hakios.disp_core.c) tells it what the controller reported and which frames were
 * started, and it says which surface may be shown and which one nobody reads any more. Plain C, no kernel header (a
 * codec: tools/arch-layers.conf).
 *
 * A surface is in one of three places, in this order:
 *   next     handed in, not shown yet: it waits for the refresh, and for whoever still draws it (a GPU);
 *   shown    the controller reads it, or would if a frame were sent again (a panel waking up is sent the last one);
 *   held     another took its place, but nothing has proved yet that the controller has moved on to that one.
 * Then it is given back. The proof is the controller's report that the frame with the new address began (one output, one
 * frame at a time: the one before is over by then), or that a frame ended half a refresh or later after the new one was
 * started (a report sooner than that could be the frame before's). Without either nothing more is shown this way after
 * DISP_FLIP_STALL refreshes: the display service copies again, and what is held is given back DISP_FLIP_LET_GO refreshes on.
 *
 * What the caller has to do is reported in order (disp_flip_take): SHOWN, GONE (nobody reads it), REFUSED (as GONE, but it
 * was never shown, and will not be: show that frame another way). Every surface handed in is reported exactly once as GONE
 * or REFUSED. The same surface may be handed in again while it is shown: each time counts by itself.
 */
#ifndef HAKIOS_DISP_FLIP_H
#define HAKIOS_DISP_FLIP_H

#include <stdbool.h>
#include <stdint.h>

#define DISP_FLIP_STALL         4u              /* refreshes without proof that a new frame began: this way is given up */
#define DISP_FLIP_LET_GO        64u             /* and what is held is given back after so many, proof or not */
#define DISP_FLIP_UNDRAWN       120u            /* refreshes a surface may stay unfinished before it is shown as it is */

#define DISP_FLIP_SHOWN         1u
#define DISP_FLIP_GONE          2u
#define DISP_FLIP_REFUSED       3u

#define DISP_FLIP_OK            0
#define DISP_FLIP_FULL          1               /* one is waiting already, or the caller is behind with what it is told */
#define DISP_FLIP_OFF           2               /* given up */
#define DISP_FLIP_BAD           3               /* no surface */

#define DISP_FLIP_HELD          2u
#define DISP_FLIP_SAYS          16u
#define DISP_FLIP_SAYS_EACH     6u              /* no more than this is said between two surfaces handed in */

struct disp_flip_frame {
	uint64_t phys;                  /* where the picture starts; never 0 */
	uint64_t cookie;                /* the caller's name for the surface; never 0 */
	uint32_t rowbytes;
};

struct disp_flip_say {
	uint64_t cookie;
	uint32_t what;                  /* DISP_FLIP_SHOWN, _GONE, _REFUSED */
};

struct disp_flip {
	struct disp_flip_frame next;    /* cookie 0: none */
	uint64_t shown;                 /* 0: the display service's own buffer */
	uint64_t held[DISP_FLIP_HELD];
	uint32_t held_n;
	bool leaving;                   /* the display service's own buffer takes over at the next frame */
	bool off;                       /* given up */
	uint32_t undrawn;               /* refreshes `next` has waited for whoever draws it */
	bool fresh;                     /* the frame that `held` waits for was started at this refresh */
	uint32_t unproven;              /* refreshes since the start that `held` waits for a proof of */
	uint64_t started_ns;
	struct disp_flip_say says[DISP_FLIP_SAYS];
	uint32_t says_n;
	uint64_t shows, waits, unfinished;
};

static inline void
disp_flip_tell(struct disp_flip *f, uint64_t cookie, uint32_t what)
{
	if (cookie != 0 && f->says_n < DISP_FLIP_SAYS) {
		f->says[f->says_n++] = (struct disp_flip_say){ cookie, what };
	}
}

/* what the caller has to do, oldest first; false: nothing (more) */
static inline bool
disp_flip_take(struct disp_flip *f, struct disp_flip_say *out)
{
	if (f->says_n == 0) {
		return false;
	}
	*out = f->says[0];
	f->says_n--;
	for (uint32_t i = 0; i < f->says_n; i++) {
		f->says[i] = f->says[i + 1];
	}
	return true;
}

/* a surface to show at the next refresh at which it is drawn */
static inline int
disp_flip_queue(struct disp_flip *f, const struct disp_flip_frame *frame)
{
	if (frame->phys == 0 || frame->cookie == 0) {
		return DISP_FLIP_BAD;
	}
	if (f->off) {
		return DISP_FLIP_OFF;
	}
	if (f->next.cookie != 0 || f->says_n + DISP_FLIP_SAYS_EACH > DISP_FLIP_SAYS) {
		return DISP_FLIP_FULL;
	}
	f->next = *frame;
	f->undrawn = 0;
	return DISP_FLIP_OK;
}

/* may the next one be shown at this look's refresh? `drawn`: whoever drew it is through. Not while one is held: there
 * would be two frames nothing is known about */
static inline bool
disp_flip_ready(const struct disp_flip *f, bool drawn)
{
	return !f->off && f->next.cookie != 0 && f->held_n == 0 && (drawn || f->undrawn >= DISP_FLIP_UNDRAWN);
}

static inline void
disp_flip_let_go(struct disp_flip *f)
{
	for (uint32_t i = 0; i < f->held_n; i++) {
		disp_flip_tell(f, f->held[i], DISP_FLIP_GONE);
	}
	f->held_n = 0;
}

static inline void
disp_flip_hold(struct disp_flip *f)
{
	if (f->shown != 0 && f->held_n < DISP_FLIP_HELD) {
		f->held[f->held_n++] = f->shown;
	}
	f->shown = 0;
	f->fresh = true;
	f->unproven = 0;
}

/* a frame was started. `next`: with the next surface's address (disp_flip_ready said so, and the controller took it) */
static inline void
disp_flip_started(struct disp_flip *f, bool next, bool drawn, uint64_t now_ns)
{
	if (next && f->next.cookie != 0) {
		disp_flip_hold(f);
		f->shown = f->next.cookie;
		f->next = (struct disp_flip_frame){ 0 };
		f->leaving = false;
		f->shows++;
		f->unfinished += drawn ? 0 : 1;
		f->started_ns = now_ns;
		disp_flip_tell(f, f->shown, DISP_FLIP_SHOWN);
	} else if (f->leaving) {
		disp_flip_hold(f);
		f->leaving = false;
		f->started_ns = now_ns;
	}
}

/* not this way any more: the one that waits is refused */
static inline void
disp_flip_give_up(struct disp_flip *f)
{
	f->off = true;
	disp_flip_tell(f, f->next.cookie, DISP_FLIP_REFUSED);
	f->next = (struct disp_flip_frame){ 0 };
}

/* the display service shows a buffer of its own, newer than what waits here: from the next frame on, that one is read */
static inline void
disp_flip_leave(struct disp_flip *f)
{
	disp_flip_tell(f, f->next.cookie, DISP_FLIP_GONE);
	f->next = (struct disp_flip_frame){ 0 };
	f->leaving = f->shown != 0;
}

/* a look, before a frame is started at it: `began` a frame's start was reported since the last, `ended` none is being
 * sent. `period_ns` the refresh's length */
static inline void
disp_flip_look(struct disp_flip *f, bool began, bool ended, uint64_t now_ns, uint32_t period_ns)
{
	if (f->held_n != 0 && (began || (ended && now_ns - f->started_ns >= period_ns / 2u))) {
		disp_flip_let_go(f);
	}
}

/* a refresh went by, the frame due at it, if any, started. True: this way was given up just now */
static inline bool
disp_flip_refresh(struct disp_flip *f)
{
	bool was_off = f->off;

	if (f->next.cookie != 0) {
		f->waits++;
		f->undrawn++;
	}
	if (f->held_n != 0 && !f->fresh && ++f->unproven >= DISP_FLIP_STALL) {
		if (!f->off) {
			disp_flip_give_up(f);
		}
		if (f->unproven >= DISP_FLIP_LET_GO) {
			disp_flip_let_go(f);
		}
	}
	f->fresh = false;
	return f->off && !was_off;
}

/* is the only surface anybody holds the one shown? What the drawer waits for before it draws into another */
static inline bool
disp_flip_settled(const struct disp_flip *f)
{
	return f->next.cookie == 0 && f->held_n == 0;
}

/* is a look worth its while before the next refresh is due: to give a surface back early in the refresh */
static inline bool
disp_flip_proving(const struct disp_flip *f)
{
	return f->held_n != 0 && f->unproven == 0 && !f->off;
}

#endif /* HAKIOS_DISP_FLIP_H */
