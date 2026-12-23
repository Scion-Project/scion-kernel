/* SPDX-License-Identifier: MIT-0 */
/*
 * A line a second about the Pixel 10's heat, for the first runs on a phone (hakios.lga_thermal_watch.c; lga_thermal_watch=1): what
 * each zone of the chip and the phone's surface reached in that second, and what share of it each core was idle. A core that never idles heats at full
 * speed whether it does anything useful or not. Reading only.
 */
#ifndef HAKIOS_LGA_THERMAL_WATCH_H
#define HAKIOS_LGA_THERMAL_WATCH_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.lga_thermal_rules.h"

#define LGA_WATCH_TICK_MS       10              /* the kernel counts a core's idle time in hundredths of a second */

/* how much of `ms` a core was idle, in per cent, from its idle ticks at the beginning and the end (they may wrap round) */
static inline uint32_t
lga_watch_idle_percent(uint32_t before, uint32_t now, uint64_t ms)
{
	uint64_t share = ms != 0 ? (uint64_t)(uint32_t)(now - before) * LGA_WATCH_TICK_MS * 100 / ms : 0;

	return share < 100 ? (uint32_t)share : 100;
}

/* after each round of readings; `line`: with it the second is over and written to the log */
void lga_thermal_watch(const struct lga_thermal *t, bool line);

#endif /* HAKIOS_LGA_THERMAL_WATCH_H */
