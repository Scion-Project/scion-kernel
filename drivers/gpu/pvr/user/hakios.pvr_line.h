/* SPDX-License-Identifier: MIT-0 */
/*
 * The jobs a program sent to one of its queues, counted for as long as the program is there. Plain C with no kernel
 * headers (tools/pvr_user_test.c).
 *
 * The queues below count jobs with 32 bits, and are thrown away when one hangs. The program has numbers that do neither:
 * a place, 1 and up. Three things can be asked of one:
 *   is it over       done, or given up. Nobody needs to wait for it any more
 *   did it fail      then what it was to write is not whole
 *   is it gone       nothing on the GPU can still use its memory. After a hang that is later than "over"
 */
#ifndef _HAKIOS_PVR_LINE_H_
#define _HAKIOS_PVR_LINE_H_

#include <stdbool.h>
#include <stdint.h>

#define PVR_LINE_FAILS          16u             /* times that jobs failed that are remembered: what is older is said to be done */

struct pvr_line {
	uint64_t base;                          /* places of queues that are gone; the queue's own numbers count from here */
	uint64_t sent, over, gone;              /* the last place of each */
	uint64_t failed;                        /* how many jobs */
	struct { uint64_t first, last; } fail[PVR_LINE_FAILS];
	uint32_t fails;
};

/* the queue's last job sent has this number */
static inline uint64_t
pvr_line_sent(struct pvr_line *l, uint32_t number)
{
	return l->sent = l->base + number;
}

/* the queue's jobs up to this number are done, and what they wrote is in memory */
static inline void
pvr_line_done(struct pvr_line *l, uint32_t number)
{
	const uint64_t place = l->base + number;

	if (place > l->over && place <= l->sent) {
		l->over = l->gone = place;
	}
}

/* all that is not over will not be done */
static inline void
pvr_line_fail(struct pvr_line *l)
{
	if (l->over == l->sent) {
		return;
	}
	l->fail[l->fails % PVR_LINE_FAILS].first = l->over + 1;
	l->fail[l->fails % PVR_LINE_FAILS].last = l->sent;
	l->fails++;
	l->failed += l->sent - l->over;
	l->over = l->sent;
}

/* the queue is gone from the GPU: the next one's numbers start from 1 again */
static inline void
pvr_line_new(struct pvr_line *l)
{
	pvr_line_fail(l);
	l->base = l->gone = l->sent;
}

/* a place's number in the queue there is now; only for one that is not over */
static inline uint32_t
pvr_line_number(const struct pvr_line *l, uint64_t place)
{
	return (uint32_t)(place - l->base);
}

/* only for a place that is over */
static inline bool
pvr_line_failed(const struct pvr_line *l, uint64_t place)
{
	for (uint32_t i = 0; i < PVR_LINE_FAILS && i < l->fails; i++) {
		if (place >= l->fail[i].first && place <= l->fail[i].last) {
			return true;
		}
	}
	return false;
}

#endif /* _HAKIOS_PVR_LINE_H_ */
