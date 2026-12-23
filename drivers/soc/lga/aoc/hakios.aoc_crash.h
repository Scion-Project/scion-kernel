/* SPDX-License-Identifier: MIT-0 */
/*
 * What the AoC's firmware leaves in its memory when it crashes: a header at a fixed place that lists the parts of its dump,
 * one of them its own sentence about what happened. That sentence, and nothing else of the dump, goes into this kernel's
 * log. Plain C with no kernel headers (tools/lga-aoc-test.sh).
 *
 * Source, read for the facts, no code taken: aoc_ramdump_regions.h (GPL-2.0 OR Apache-2.0; private/google-modules/aoc).
 */
#ifndef _HAKIOS_AOC_CRASH_H_
#define _HAKIOS_AOC_CRASH_H_

#include "hakios.aoc_ipc.h"

#define AOC_CRASH_AT            0x02000000u     /* from the start of the AoC's memory */
#define AOC_CRASH_PARTS         17u
#define AOC_CRASH_PART          44u             /* bytes that say of one part: name 16, kind, core, flags, place, size, ... */
#define AOC_CRASH_SENTENCE      16u             /* the part with the sentence, and its kind */
#define AOC_CRASH_KIND          8u
#define AOC_CRASH_TEXT          256u
#define AOC_CRASH_PARTS_OLD     36u             /* where the list is, before version 5 and since */
#define AOC_CRASH_PARTS_NEW     112u
#define AOC_CRASH_VERSION       (AOC_CRASH_PARTS_OLD + AOC_CRASH_PARTS * AOC_CRASH_PART + 4u)

/* it has written a dump, whole */
static inline bool
aoc_crash_written(const struct aoc_ipc *m, uint32_t at)
{
	uint8_t magic[8];

	if (!aoc_ipc_has(m, at, AOC_CRASH_VERSION + 4)) {
		return false;
	}
	aoc_ipc_in(m, at, magic, sizeof(magic));
	return memcmp(magic, "AOCDUMP", 8) == 0 && aoc_ipc_get(m, at + 8) == 1;
}

/* its own sentence, cut to what can be printed; an empty one if it left none */
static inline void
aoc_crash_text(const struct aoc_ipc *m, uint32_t at, char text[AOC_CRASH_TEXT])
{
	const uint32_t lists[2] = { AOC_CRASH_PARTS_NEW, AOC_CRASH_PARTS_OLD };
	uint32_t part, place, size, n;

	text[0] = 0;
	if (!aoc_crash_written(m, at)) {
		return;
	}
	/*
	 * Which list it is, the header says by a version that is itself in two places. The part looked for has a kind of its
	 * own, so it is looked for in both.
	 */
	for (uint32_t i = 0; i < 2 && text[0] == 0; i++) {
		part = at + lists[i] + AOC_CRASH_SENTENCE * AOC_CRASH_PART;
		if (!aoc_ipc_has(m, part, AOC_CRASH_PART) || aoc_ipc_get(m, part + 16) != AOC_CRASH_KIND ||
		    (aoc_ipc_get(m, part + 24) & 1) == 0) {
			continue;
		}
		place = aoc_ipc_get(m, part + 28);
		size = aoc_ipc_get(m, part + 32);
		if (place > m->size - at || !aoc_ipc_has(m, at + place, size)) {
			continue;
		}
		size = size < AOC_CRASH_TEXT - 1 ? size : AOC_CRASH_TEXT - 1;
		aoc_ipc_in(m, at + place, (uint8_t *)text, size);
		text[size] = 0;
		for (n = 0; text[n] != 0; n++) {
			text[n] = text[n] >= 0x20 && text[n] <= 0x7e ? text[n] : ' ';
		}
	}
}

#endif /* _HAKIOS_AOC_CRASH_H_ */
