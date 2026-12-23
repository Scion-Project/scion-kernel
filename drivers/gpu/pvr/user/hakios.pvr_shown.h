/* SPDX-License-Identifier: MIT-0 */
/*
 * Surfaces that a job is still drawing (PVR_USER_WRITTEN), so that the display, or a program that draws with somebody
 * else's surface, can wait until it is through. Plain C with no kernel headers (tools/pvr_user_test.c). The caller holds
 * a lock around everything here.
 */
#ifndef _HAKIOS_PVR_SHOWN_H_
#define _HAKIOS_PVR_SHOWN_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PVR_SHOWN_EACH          8u              /* of one program: a few pictures of it are on their way */
#define PVR_SHOWN_MOST          512u            /* enough that nobody finds the others' in his way */

struct pvr_shown {
	uint32_t n;
	struct pvr_shown_one {
		const void *who;                /* the connection */
		uint64_t job;
		uint32_t surface;
	} one[PVR_SHOWN_MOST];
};

/* false: no room until some of his are through */
static inline bool
pvr_shown_add(struct pvr_shown *s, const void *who, uint64_t job, uint32_t surface)
{
	uint32_t his = 0;

	for (uint32_t i = 0; i < s->n; i++) {
		his += s->one[i].who == who;
	}
	if (his >= PVR_SHOWN_EACH || s->n == PVR_SHOWN_MOST) {
		return false;
	}
	s->one[s->n++] = (struct pvr_shown_one){ who, job, surface };
	return true;
}

/* those whose job is over taken out; over: NULL, all of them. Did any go */
static inline bool
pvr_shown_look(struct pvr_shown *s, const void *who, bool (*over)(const void *who, uint64_t job))
{
	uint32_t kept = 0;
	bool went;

	for (uint32_t i = 0; i < s->n; i++) {
		if (s->one[i].who != who || !(over == NULL || over(who, s->one[i].job))) {
			s->one[kept++] = s->one[i];
		}
	}
	went = kept != s->n;
	s->n = kept;
	return went;
}

/*
 * How many surfaces others than `who` are drawing. A connection's own do not count, here and below: it says itself which of
 * its jobs go before which, and would only stop for what the GPU keeps in order anyway.
 */
static inline uint32_t
pvr_shown_others(const struct pvr_shown *s, const void *who)
{
	uint32_t n = 0;

	for (uint32_t i = 0; i < s->n; i++) {
		n += s->one[i].who != who;
	}
	return n;
}

/* is nobody but `who` (NULL: nobody at all) drawing it */
static inline bool
pvr_shown_drawn(const struct pvr_shown *s, const void *who, uint32_t surface)
{
	for (uint32_t i = 0; i < s->n; i++) {
		if (s->one[i].surface == surface && s->one[i].who != who) {
			return false;
		}
	}
	return true;
}

#endif /* _HAKIOS_PVR_SHOWN_H_ */
