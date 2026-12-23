/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_wake.h: when the link to the modem is up. The modem has a line it holds high while it wants it; the AP has one to
 * ask with. The link goes when the line has been low for a while and nothing waits for the modem; it comes back when the line
 * rises, whether by itself or because it was asked. Decisions only: plain C, no kernel, the caller has the lines and the clock.
 * Host test: tools/modem/s5400-codec-test.sh. The order is Google's published kernel module's (GPL, read as facts).
 */
#ifndef HAKIOS_S5400_WAKE_H
#define HAKIOS_S5400_WAKE_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.s5400_plan.h"

#define S5400_ASK_MS            5000            /* a modem that does not answer the line for this long is gone */

enum s5400_wake_do {
	S5400_STAY,
	S5400_ASK,                              /* the AP's line high */
	S5400_LINK_UP,                          /* the AP's line high, the link, what was kept back said */
	S5400_LINK_DOWN,                        /* mastering off, the AP's line low, the link off */
	S5400_DEAF,                             /* asked, and nothing: a crash */
};

struct s5400_wake {
	bool up;                                /* the link is */
	bool asked, low;
	uint64_t since;                         /* asked, or low, since then */
};

/* line: the modem's; wants: something waits for it (not yet said, or said and not yet read) */
static inline enum s5400_wake_do
s5400_wake_next(struct s5400_wake *w, uint64_t now, bool line, bool wants)
{
	if (w->up) {
		if (line || wants) {
			w->low = false;
			return S5400_STAY;
		}
		if (!w->low) {
			w->low = true;
			w->since = now;
		}
		if (now - w->since < S5400_IDLE_MS) {
			return S5400_STAY;
		}
		*w = (struct s5400_wake){ .up = false };
		return S5400_LINK_DOWN;
	}
	if (line) {
		*w = (struct s5400_wake){ .up = true };
		return S5400_LINK_UP;
	}
	if (!w->asked) {
		if (wants) {
			w->asked = true;
			w->since = now;
		}
		return wants ? S5400_ASK : S5400_STAY;
	}
	return now - w->since < S5400_ASK_MS ? S5400_STAY : S5400_DEAF;
}

#endif /* HAKIOS_S5400_WAKE_H */
