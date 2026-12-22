/* SPDX-License-Identifier: MIT-0 */
/*
 * The A55s' floor while the screen is animating (Galaxy S9, iOS 27; docs/ios27/PERFORMANCE.md, "The A55s during an
 * animation"), as plain C tested on the host (tools/anim-floor-test.sh). Copied into the fork as
 * bsd/dev/hakios.anim_floor.h (profiles/ios-27.copy); the governor (bsd/dev/hakios.exynos_cpufreq.c) asks it.
 *
 * Why. The scheduler gives interface threads an idle M3 first and an A55 only when the M3s are all busy, which is the
 * moment a frame can least afford a slow core: the A55s idle at 455 MHz and the load governor needs a window (40 ms, two
 * and a half refreshes) to see the thread and raise them. The M3s have a floor while frames come (gov_frame_big=); the A55s
 * had none. Measured on phone 2 on 12 December (63 gesture rounds, the governor's own lines): the A55s at or under 1053 MHz
 * for 41 to 98 % of a gesture while carrying 7 to 43 % of a core.
 *
 *   gov_frame_lit=KHZ   (kern.hakios.gov_frame_lit while running) the A55s at KHZ or more while frames are moving
 *                       (two frames under 50 ms apart, the last one no longer ago than gov_frame_lit_ms) or a touch
 *                       boost holds. 0, or none: no such floor, exactly today's behaviour.
 *   gov_frame_lit_ms=MS how long after the last moving frame the floor holds (100; 20 to 1000).
 *
 * It is a floor only, and only a request: the governor clamps it under every ceiling it already has (the boot-arg's, the
 * thermal governor's cap, the 76 C cooling, the lowest level at 96 C), so it never raises a limit. An idle screen, which
 * presents ten frames a second, is not moving and gets no floor. Nothing here talks to hardware, takes a lock or allocates.
 */
#ifndef HAKIOS_ANIM_FLOOR_H
#define HAKIOS_ANIM_FLOOR_H

#include <stdbool.h>
#include <stdint.h>

#define ANIM_LIT_MIN_KHZ        455000u         /* cpucl0 min-freq: a floor under it is no floor */
#define ANIM_LIT_MAX_KHZ        1950000u        /* cpucl0 max-freq (Samsung's tree): never asked above */
#define ANIM_HOLD_MS_DEFAULT    100u            /* gov_frame_lit_ms= when not given */
#define ANIM_HOLD_MS_MIN        20u
#define ANIM_HOLD_MS_MAX        1000u
#define ANIM_NEVER              UINT64_MAX      /* no moving frame yet */

/* gov_frame_lit= as given -> the floor asked for, kHz (0: none) */
static inline uint32_t
anim_lit_arg(uint32_t khz)
{
	if (khz == 0) {
		return 0;
	}
	if (khz < ANIM_LIT_MIN_KHZ) {
		return ANIM_LIT_MIN_KHZ;
	}
	return khz > ANIM_LIT_MAX_KHZ ? ANIM_LIT_MAX_KHZ : khz;
}

/* gov_frame_lit_ms= as given -> the hold, ms */
static inline uint32_t
anim_hold_arg(uint32_t ms)
{
	if (ms == 0) {
		return ANIM_HOLD_MS_DEFAULT;
	}
	if (ms < ANIM_HOLD_MS_MIN) {
		return ANIM_HOLD_MS_MIN;
	}
	return ms > ANIM_HOLD_MS_MAX ? ANIM_HOLD_MS_MAX : ms;
}

/* a frame `gap_ms` after the one before it: is something moving? (`moving_ms`: the governor's MOVING_MS, 50) */
static inline bool
anim_frame_moving(uint64_t gap_ms, uint32_t moving_ms)
{
	return gap_ms <= moving_ms;
}

/*
 * The A55s' floor now, kHz (0: none). `want_khz` gov_frame_lit= (0: off); `since_moving_ms` how long ago the last moving
 * frame was presented (ANIM_NEVER: none yet); `hold_ms` gov_frame_lit_ms=; `touch_on` a touch boost holds.
 */
static inline uint32_t
anim_lit_floor(uint32_t want_khz, uint64_t since_moving_ms, uint32_t hold_ms, bool touch_on)
{
	uint32_t want = anim_lit_arg(want_khz);

	if (want == 0) {
		return 0;
	}
	if (touch_on) {
		return want;
	}
	if (since_moving_ms == ANIM_NEVER || since_moving_ms > anim_hold_arg(hold_ms)) {
		return 0;
	}
	return want;
}

/*
 * Should the presenter wake the governor's thread for this frame? Only when the floor is asked for, this frame is a
 * moving one, and the floor was not already holding (the moving frame before it too long ago): once per animation, not
 * once per frame.
 */
static inline bool
anim_wake(uint32_t want_khz, uint64_t gap_ms, uint32_t moving_ms, uint64_t since_moving_ms, uint32_t hold_ms)
{
	if (anim_lit_arg(want_khz) == 0 || !anim_frame_moving(gap_ms, moving_ms)) {
		return false;
	}
	return since_moving_ms == ANIM_NEVER || since_moving_ms > anim_hold_arg(hold_ms);
}

#endif /* HAKIOS_ANIM_FLOOR_H */
