/* SPDX-License-Identifier: MIT-0 */
/*
 * All lists of free pages of a PowerVR core, by the number the firmware knows each one by, and its two messages about
 * them answered (hakios.pvr_freelist.h). Plain C with no kernel headers (tools/pvr_render_test.c).
 *
 * Both answers can mean new memory or a table written again, so they are given by whoever reads the firmware's messages
 * (hakios.pvr_fwmsg.h) outside an interrupt, under the lock of the kernel's ring. While the firmware waits for one, no
 * picture that needs the list goes on: a message that cannot be answered ends in a restart (hakios.pvr_recovery.h).
 *
 * Source: Google's dual MIT/GPL kernel module for this core (used under MIT, see NOTICE). Not run on a phone.
 */
#ifndef _HAKIOS_PVR_LISTS_H_
#define _HAKIOS_PVR_LISTS_H_

#include <stddef.h>
#include <stdint.h>
#include "hakios.pvr_freelist.h"
#include "hakios.pvr_fwmsg.h"

struct pvr_lists {
	struct pvr_freelist *first;
	uint64_t last_id;
};

enum pvr_lists_answer {
	PVR_LISTS_NOT_MINE,             /* a message about something else */
	PVR_LISTS_ANSWERED,             /* the caller rings */
	PVR_LISTS_LOST,                 /* no answer possible */
};

/* a number for a new list: never one that was used, a late message must not find another list */
static inline uint64_t
pvr_lists_id(struct pvr_lists *a)
{
	return ++a->last_id;
}

static inline void
pvr_lists_add(struct pvr_lists *a, struct pvr_freelist *l)
{
	l->next = a->first;
	a->first = l;
}

static inline void
pvr_lists_remove(struct pvr_lists *a, const struct pvr_freelist *l)
{
	for (struct pvr_freelist **at = &a->first; *at != NULL; at = &(*at)->next) {
		if (*at == l) {
			*at = l->next;
			return;
		}
	}
}

static inline struct pvr_freelist *
pvr_lists_find(const struct pvr_lists *a, uint32_t low, uint32_t high)
{
	struct pvr_freelist *l = a->first;

	while (l != NULL && l->id != ((uint64_t)high << 32 | low)) {
		l = l->next;
	}
	return l;
}

static inline enum pvr_lists_answer
pvr_lists_message(struct pvr_lists *a, const struct pvr_share_io *io, const struct pvr_share *s, const struct pvr_fwmsg *m,
    void (*flush)(void *ctx))
{
	const uint32_t *said = &m->word[PVR71_CMD_DATA / 4];
	uint32_t answer[2 + 2 * PVR71_LISTS_AT_ONCE] = { 0 }, words, type;

	switch (pvr_fwmsg_field(m, PVR71_CMD_TYPE)) {
	case PVR71_MSG_LIST_GROW: {
		struct pvr_freelist *l = pvr_lists_find(a, said[0], said[1]);
		if (l == NULL) {
			return PVR_LISTS_LOST;
		}
		pvr_freelist_grow(l, answer);
		type = PVR71_CMD_LIST_GROWN;
		words = 4;
		break;
	}
	case PVR71_MSG_LIST_REBUILD: {
		const uint32_t n = said[0], *id = &said[2];     /* said[1]: how many resets there were */
		if (n > PVR71_LISTS_AT_ONCE) {
			return PVR_LISTS_LOST;
		}
		answer[0] = n;
		for (uint32_t i = 0; i < n; i++) {
			struct pvr_freelist *l = pvr_lists_find(a, id[2 * i], id[2 * i + 1]);
			if (l != NULL) {
				pvr_freelist_rebuild(l);
			}
			answer[2 + 2 * i] = id[2 * i];
			answer[3 + 2 * i] = id[2 * i + 1] | (l == NULL ? PVR71_LIST_FAILED : 0);
		}
		type = PVR71_CMD_LISTS_REBUILT;
		words = 2 + 2 * PVR71_LISTS_AT_ONCE;
		break;
	}
	default:
		return PVR_LISTS_NOT_MINE;
	}
	return pvr_kccb_post(io, s, type, answer, words, 0, flush) >= 0 ? PVR_LISTS_ANSWERED : PVR_LISTS_LOST;
}

#endif /* _HAKIOS_PVR_LISTS_H_ */
