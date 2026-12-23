/* SPDX-License-Identifier: MIT-0 */
/*
 * How a phone's thermal level climbs and falls, whichever phone: up at once, down a step at a time and only when it has stayed
 * cooler for a while. What the levels mean, and at which temperatures they are wanted, is the phone's
 * (drivers/power/exynos/thermal/hakios.thermal_gov.h: the Galaxy S9; drivers/power/thermal/lga: the Pixel 10).
 *
 * It was the last part of the S9's tgov_step() and is that to the letter: tools/thermal_gov_test.c holds a hash of what the
 * S9's governor did before the move. Plain C, no kernel; docs/ios27/THERMAL.md says why the rule is this one.
 */
#ifndef HAKIOS_THERMAL_LADDER_H
#define HAKIOS_THERMAL_LADDER_H

#include <stdbool.h>
#include <stdint.h>

struct thermal_ladder {
	uint32_t level;
	uint32_t below;         /* readings in a row that allow one level down */
	uint32_t since;         /* readings since the level last changed */
	uint32_t changes;
};

/*
 * One reading. want: the level it asks for, taken at once. stay: the level it still justifies (its hysteresis counted in);
 * under the present one, the level falls by one after `dwell` such readings in a row, and not before it was held for `hold`
 * readings. True when the level changed.
 */
static inline bool
thermal_ladder_step(struct thermal_ladder *l, uint32_t want, uint32_t stay, uint32_t hold, uint32_t dwell)
{
	uint32_t before = l->level;

	l->since = l->since < UINT32_MAX ? l->since + 1 : l->since;
	if (want > l->level) {
		l->level = want;
		l->below = 0;
	} else if (stay < l->level && l->since > hold) {
		if (++l->below >= dwell) {
			l->level--;
			l->below = 0;
		}
	} else {
		l->below = 0;
	}
	if (l->level == before) {
		return false;
	}
	l->since = 0;
	l->changes++;
	return true;
}

/* the highest of `levels` levels (0 is none) whose trip t reaches; a trip of 0 is no trip, the others ascend */
static inline uint32_t
thermal_level_at(const int32_t *trip, uint32_t levels, int32_t t, int32_t less)
{
	uint32_t level = 0;

	for (uint32_t k = 1; k < levels; k++) {
		if (trip[k] != 0 && t >= trip[k] - less) {
			level = k;
		}
	}
	return level;
}

#endif /* HAKIOS_THERMAL_LADDER_H */
