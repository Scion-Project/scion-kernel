/* SPDX-License-Identifier: MIT-0 */
/*
 * clock_floor.h -- where the calendar may start, and what is worth remembering (scion-clockd.c; clock_floor_test.c).
 *
 * The S9's hardware clock was never set (the kernel reads it and finds 2018), so every boot starts at sweetepoch=,
 * the moment the BOOT image was made: ten days behind on 20 Dec 2026, until Apple's timed hears from the network
 * some minutes after Wi-Fi is up. Two times a root can know without a network:
 *   build   when this root image was made (steps.d/42-clock.sh writes it), or when the daemon was compiled
 *   saved   the last time the daemon wrote down while the phone ran
 * The floor is the newer of the two. The clock is only ever raised to it, never lowered, and a saved time is believed
 * only between the build and ten years after it (a clock set wrong once must not hold every later boot in 2040).
 * Pure: no calls, no state.
 */
#ifndef SCION_CLOCK_FLOOR_H
#define SCION_CLOCK_FLOOR_H

#include <stdint.h>

#define CLOCK_FLOOR_MAX_AHEAD   (10LL * 366 * 86400)    /* a saved time later than build + this is not believed */

/* the floor: 0 when nothing is known (no build time) */
static inline int64_t
clock_floor_pick(int64_t build, int64_t saved)
{
	if (build <= 0) {
		return 0;
	}
	if (saved > build && saved - build <= CLOCK_FLOOR_MAX_AHEAD) {
		return saved;
	}
	return build;
}

/* what to set the clock to: 0 when it is left alone (at or past the floor, or no floor) */
static inline int64_t
clock_floor_raise(int64_t now, int64_t floor)
{
	return floor > 0 && now < floor ? floor : 0;
}

/* is `now` worth writing down: newer than what is saved, and a time the next boot would believe */
static inline int
clock_floor_keep(int64_t now, int64_t build, int64_t saved)
{
	return build > 0 && now > saved && now >= build && now - build <= CLOCK_FLOOR_MAX_AHEAD;
}

#endif /* SCION_CLOCK_FLOOR_H */
