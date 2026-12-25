/* SPDX-License-Identifier: MIT-0 */
/*
 * Double tap to wake: which fingers on a dark screen are two taps, as plain C tested on the host
 * (tools/double-tap-test.sh). Copied into the fork as bsd/dev/hakios.double_tap.h (profiles/ios-27.copy); the Galaxy
 * S9's touch thread (bsd/dev/starlte_touch.c) hands it every finger event and presses Home when it says DTAP_WAKE.
 *
 * After danstronics' double tap to wake for the Galaxy S9+ (https://github.com/danstronics/ios27-s9plus-exynos,
 * kernel/patches, bsd/dev/starlte_touch.c, 25 December 2026): the rules and the four limits are theirs, the state in one
 * structure and the clock handed in are ours.
 *
 *   A finger that comes down while the screen is off is a dark one until it is lifted: iOS never hears of it, not even
 *   when the screen comes on under it (the finger that woke the phone must not press what appears beneath).
 *   A tap is one dark finger alone on the glass, down for at most DTAP_TAP_MS and never DTAP_MOVE_PX away from where
 *   it came down. Two taps wake when the second comes down within DTAP_PAUSE_MS of the first one's end and within
 *   DTAP_APART_PX of it.
 *   A finger that was down before the screen went off stays iOS's: its lift must arrive.
 *
 * Nothing here talks to hardware, takes a lock, allocates or reads a clock; the one thread that polls the chip owns it.
 */
#ifndef HAKIOS_DOUBLE_TAP_H
#define HAKIOS_DOUBLE_TAP_H

#include <stdbool.h>
#include <stdint.h>

#define DTAP_FINGERS    10u             /* the chip's; a number past it is passed on untouched */
#define DTAP_TAP_MS     300u
#define DTAP_PAUSE_MS   450u
#define DTAP_MOVE_PX    60              /* panel pixels (1440 x 2960), along either axis */
#define DTAP_APART_PX   250

enum dtap_verdict {
	DTAP_PASS,      /* iOS's event */
	DTAP_TAKEN,     /* a dark finger's: nobody else's business */
	DTAP_WAKE,      /* a dark finger's, and the second tap has just ended: turn the screen on */
};

struct dtap {
	uint16_t down;          /* every finger on the glass */
	uint16_t dark;          /* those of them that came down with the screen off */
	bool     bad;           /* what is on the glass is no tap (a second finger, or it moved) */
	bool     one;           /* a first tap has ended, at end_ms, end_x, end_y */
	uint64_t down_ms, end_ms;
	int      down_x, down_y, end_x, end_y;
};

static inline bool
dtap_near(int ax, int ay, int bx, int by, int within)
{
	int dx = ax - bx, dy = ay - by;

	return dx < within && -dx < within && dy < within && -dy < within;
}

/* one finger event: finger `id` is on the glass (`down`) or has left it, at x, y; `wanted` is dt2w= */
static inline enum dtap_verdict
dtap_event(struct dtap *t, unsigned id, bool down, int x, int y, uint64_t now_ms, bool screen_off, bool wanted)
{
	uint16_t bit;

	if (id >= DTAP_FINGERS) {
		return DTAP_PASS;
	}
	bit = (uint16_t)(1u << id);
	if (down && !(t->down & bit) && screen_off && wanted) {
		t->dark |= bit;
		t->bad = t->down != 0;
		t->one = t->one && now_ms - t->end_ms <= DTAP_PAUSE_MS && dtap_near(x, y, t->end_x, t->end_y, DTAP_APART_PX);
		t->down_ms = now_ms;
		t->down_x = x;
		t->down_y = y;
	}
	t->down = (uint16_t)(down ? t->down | bit : t->down & ~bit);
	if (!(t->dark & bit)) {
		t->one = false;                         /* (a touch of iOS's between two taps: they are no pair) */
		return DTAP_PASS;
	}
	t->bad = t->bad || !dtap_near(x, y, t->down_x, t->down_y, DTAP_MOVE_PX);
	if (down) {
		return DTAP_TAKEN;
	}
	t->dark = (uint16_t)(t->dark & ~bit);
	if (t->bad || now_ms - t->down_ms > DTAP_TAP_MS) {
		t->one = false;
		return DTAP_TAKEN;
	}
	if (!t->one) {
		t->one = true;
		t->end_ms = now_ms;
		t->end_x = x;
		t->end_y = y;
		return DTAP_TAKEN;
	}
	t->one = false;
	return screen_off ? DTAP_WAKE : DTAP_TAKEN;     /* (something else turned it on meanwhile: Home would close an app) */
}

/* the chip lost count: every finger is taken for lifted. True: iOS knows finger `id` and must be told */
static inline bool
dtap_lost(struct dtap *t, unsigned id)
{
	uint16_t bit;
	bool dark;

	if (id >= DTAP_FINGERS) {
		return true;
	}
	bit = (uint16_t)(1u << id);
	dark = (t->dark & bit) != 0;
	t->down = (uint16_t)(t->down & ~bit);
	t->dark = (uint16_t)(t->dark & ~bit);
	t->one = false;
	t->bad = true;
	return !dark;
}

#endif /* HAKIOS_DOUBLE_TAP_H */
