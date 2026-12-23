/* SPDX-License-Identifier: MIT-0 */
/*
 * Is a temperature to be believed, whichever phone: a sensor's reading against its range and against the reading before it.
 * A reading that is not believed counts as missing, never as cool; what a missing one means is the phone's governor's to say
 * (drivers/power/exynos/thermal/hakios.thermal_gov.h, drivers/power/thermal/lga/hakios.lga_thermal_rules.h).
 *
 * It was the first part of the S9's tgov_step() and is that to the letter (tools/thermal_gov_test.c's hash). Plain C.
 */
#ifndef HAKIOS_THERMAL_READING_H
#define HAKIOS_THERMAL_READING_H

#include <stdbool.h>
#include <stdint.h>

#define THERMAL_NOT_READ_MC     (-273000)

struct thermal_range {
	int32_t min_mc, max_mc;         /* outside: not believed */
	int32_t jump_mc;                /* the most it may move from the last one believed, per reading since */
};

struct thermal_reading {
	int32_t last_mc;                /* the last one believed */
	uint32_t missed;                /* in a row, missing or not believed */
	uint32_t rejected;              /* not believed, all told (a missing one is not counted) */
	bool seen;                      /* one was ever believed */
};

/* true when mc (or THERMAL_NOT_READ_MC) is believed. The room for a jump grows with each reading missed, so that a real one
 * gets through on the second or third. */
static inline bool
thermal_reading_take(struct thermal_reading *r, const struct thermal_range *range, int32_t mc)
{
	bool ok = mc != THERMAL_NOT_READ_MC && mc >= range->min_mc && mc <= range->max_mc;

	if (ok && r->seen) {
		int64_t d = (int64_t)mc - r->last_mc, allow = (int64_t)range->jump_mc * ((int64_t)r->missed + 1);

		ok = d <= allow && -d <= allow;
	}
	if (!ok) {
		r->rejected += mc != THERMAL_NOT_READ_MC;
		r->missed = r->missed < UINT32_MAX ? r->missed + 1 : r->missed;
		return false;
	}
	r->seen = true;
	r->last_mc = mc;
	r->missed = 0;
	return true;
}

#endif /* HAKIOS_THERMAL_READING_H */
