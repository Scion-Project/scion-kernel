/* SPDX-License-Identifier: MIT-0 */
/*
 * The AoC started and stopped: the messages of "com.android.trusty.gsa.hwmgr.aoc", the trusted service that owns its reset
 * once the security processor has checked its firmware. Plain C with no kernel headers (tools/lga-aoc-test.sh).
 *
 * Only four things are ever asked: its state, start, shut down, and that its checked image is let go. The service has more
 * (two kinds of reset, the image's settings); aoc_hwmgr_ask() makes none of them.
 *
 *   a request   its number, and for the first kind what is wanted; 32-bit words
 *   an answer   the number with bit 31 set, an error, and for the first kind the state after it. An error may come alone
 *
 * Sources, read for the facts, no code taken: gsa_tz.c, hwmgr-ipc.h and gsa_core.c (GPL-2.0; private/google-modules/soc/gs
 * of the source hakios.aoc_image.h names).
 */
#ifndef _HAKIOS_AOC_HWMGR_H_
#define _HAKIOS_AOC_HWMGR_H_

#include <stddef.h>
#include <stdint.h>

#define AOC_HWMGR_PORT          "com.android.trusty.gsa.hwmgr.aoc"

enum aoc_ask { AOC_ASK_STATE, AOC_ASK_START, AOC_ASK_SHUTDOWN, AOC_ASK_UNLOAD };
/* its state: nothing in it; an image in it that was found good; running */
enum { AOC_EMPTY = 0, AOC_LOADED = 1, AOC_RUNNING = 2 };

/* the request into m, its length in bytes back; 0: nothing this kernel asks */
static inline uint32_t
aoc_hwmgr_ask(enum aoc_ask what, uint32_t m[2])
{
	m[0] = what == AOC_ASK_UNLOAD ? 2 : 1;
	m[1] = 0;
	switch (what) {
	case AOC_ASK_STATE:     m[1] = 0; return 8;
	case AOC_ASK_START:     m[1] = 1; return 8;
	case AOC_ASK_SHUTDOWN:  m[1] = 4; return 8;
	case AOC_ASK_UNLOAD:    return 4;
	}
	return 0;
}

/* NULL and the state after it (for an image let go: AOC_EMPTY), else what was wrong */
static inline const char *
aoc_hwmgr_answer(enum aoc_ask what, const uint32_t *a, uint32_t bytes, uint32_t *state)
{
	uint32_t whole = what == AOC_ASK_UNLOAD ? 8 : 12;

	*state = AOC_EMPTY;
	if (bytes < 8 || a[0] != ((what == AOC_ASK_UNLOAD ? 2u : 1u) | 0x80000000u)) {
		return "an answer to something else";
	}
	if (a[1] != 0) {
		return "the trusted service refuses";
	}
	if (bytes != whole) {
		return "an answer of the wrong length";
	}
	if (what != AOC_ASK_UNLOAD) {
		if (a[2] > AOC_RUNNING) {
			return "a state without a name";
		}
		*state = a[2];
	}
	return NULL;
}

#endif /* _HAKIOS_AOC_HWMGR_H_ */
