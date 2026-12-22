/* SPDX-License-Identifier: MIT-0 */
/*
 * One key as a polling thread sees it, whatever phone it is on: a look at the pin goes in, "it went down" or "it came
 * up" comes out. Plain C, run on a computer (tools/key-state-test.sh). The Galaxy S9's keys (hakios.exynos_keys.c) and
 * the Pixel 10's (hakios.lga_keys.c) both use it; which pin, which level and how often to look are each phone's own.
 *
 *   debounce     a change counts once two looks in a row agree, so contacts that bounce for less than a look are not seen
 *   held at start  a key that reads as held before it was ever seen released is not believed until it is: a pin that is
 *                not a key, or a finger on the power key while the phone starts, must not become a press
 *   repeat       none here: iOS repeats a held volume key itself, from the one "down" it is given
 *
 * Each key is on its own, so two held together (power and a volume key: a screenshot) are two downs and two ups.
 */
#ifndef _HAKIOS_KEY_STATE_H_
#define _HAKIOS_KEY_STATE_H_

#include <stdbool.h>
#include <stdint.h>

struct hakios_key {
	bool usable;                    /* the pin is what a key's pin should be */
	bool live;                      /* seen released: what it says is believed */
	bool held;                      /* as last reported */
	bool last;                      /* the previous look */
	uint32_t presses;
};

enum hakios_key_saw {
	HAKIOS_KEY_NOTHING,
	HAKIOS_KEY_RELEASED,            /* seen released for the first time: believed from here on */
	HAKIOS_KEY_DOWN,
	HAKIOS_KEY_UP
};

/* the first look, before any other */
static inline void
hakios_key_begin(struct hakios_key *k, bool usable, bool now)
{
	k->usable = usable;
	k->last = now;
	k->live = usable && !now;
	k->held = false;
	k->presses = 0;
}

/* every look after it; now: the pin reads as held */
static inline enum hakios_key_saw
hakios_key_look(struct hakios_key *k, bool now)
{
	if (!k->usable) {
		return HAKIOS_KEY_NOTHING;
	}
	if (now != k->last) {
		k->last = now;          /* one look: wait for a second that agrees */
		return HAKIOS_KEY_NOTHING;
	}
	if (!k->live) {
		k->live = !now;
		return now ? HAKIOS_KEY_NOTHING : HAKIOS_KEY_RELEASED;
	}
	if (now == k->held) {
		return HAKIOS_KEY_NOTHING;
	}
	k->held = now;
	if (now) {
		k->presses++;
	}
	return now ? HAKIOS_KEY_DOWN : HAKIOS_KEY_UP;
}

#endif /* _HAKIOS_KEY_STATE_H_ */
