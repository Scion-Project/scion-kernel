/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Galaxy S9's kernel does differently while the screen is off (iOS 27; docs/ios27/SLEEP.md, stage 1), as plain C
 * tested on the host (tools/screen-off-test.sh). Copied into the fork as bsd/dev/hakios.screen_off.h (profiles/ios-27.copy).
 *
 * "The screen is off" is iOS's word for it: backboardd's RequestPowerChange(0) to the display service
 * (SweetFramebuffer.cpp), kept by bsd/dev/starlte_display_power.c of the fork. Every rule below is off unless its own
 * boot-argument names a value (0, or none: exactly today's behaviour), and every rule gives today's value back the moment
 * the screen is on again, or a finger or a boost says the phone is in use.
 *
 *   gov_off_big_min=KHZ   the M3s' floor (cpufreq_gov_big_min=, 1794000 on the built-in line) lowered to KHZ once the
 *                         screen has been off for gov_off_after_s seconds (10 if not given). Never under Samsung's
 *                         min-freq (650000) and never above the floor it replaces: it only ever lowers the floor.
 *   gov_off_ms=MS         the governor's load window while the screen is off (40 ms on): 40 to 1000, never shorter
 *                         than the window on; a boost (touch, frames) brings the short window back at once.
 *   startouch_off_ms=MS   the touch controller's polling period while the screen is off (5 ms on): 5 to 200; a finger
 *                         seen, or any event in the last second, brings the short period back.
 *
 * Nothing here talks to hardware, takes a lock or allocates; the callers own the state.
 */
#ifndef HAKIOS_SCREEN_OFF_H
#define HAKIOS_SCREEN_OFF_H

#include <stdbool.h>
#include <stdint.h>

#define SOFF_BIG_MIN_KHZ        650000u         /* cpucl1 min-freq (Samsung's tree): the floor is never lower */
#define SOFF_AFTER_S_DEFAULT    10u             /* gov_off_after_s= when not given */
#define SOFF_AFTER_S_MAX        3600u
#define SOFF_WINDOW_MAX_MS      1000u           /* gov_off_ms= at most */
#define SOFF_TOUCH_MAX_MS       200u            /* startouch_off_ms= at most */
#define SOFF_TOUCH_QUIET_MS     1000u           /* a touch event this recent keeps the short period */

/* the M3s' floor in kHz: `floor_khz` (cpufreq_gov_big_min=) unless the screen has been off long enough and
 * gov_off_big_min= (`off_khz`, 0: not given) asks for a lower one */
static inline uint32_t
soff_big_floor(uint32_t floor_khz, uint32_t off_khz, bool screen_off, uint64_t off_for_ms, uint32_t after_s)
{
	uint32_t want;

	if (off_khz == 0 || !screen_off) {
		return floor_khz;
	}
	if (after_s > SOFF_AFTER_S_MAX) {
		after_s = SOFF_AFTER_S_MAX;
	}
	if (off_for_ms < (uint64_t)after_s * 1000u) {
		return floor_khz;
	}
	want = off_khz < SOFF_BIG_MIN_KHZ ? SOFF_BIG_MIN_KHZ : off_khz;
	return want < floor_khz ? want : floor_khz;
}

/* the governor's window in ms: `on_ms` unless the screen is off, gov_off_ms= (`off_ms`, 0: not given) is set and no
 * boost holds */
static inline uint32_t
soff_window_ms(uint32_t on_ms, uint32_t off_ms, bool screen_off, bool boost_holds)
{
	if (off_ms == 0 || !screen_off || boost_holds) {
		return on_ms;
	}
	if (off_ms > SOFF_WINDOW_MAX_MS) {
		off_ms = SOFF_WINDOW_MAX_MS;
	}
	return off_ms < on_ms ? on_ms : off_ms;
}

/* the touch controller's polling period in ms: `on_ms` unless the screen is off, startouch_off_ms= (`off_ms`, 0: not
 * given) is set, no finger is down and the last event is at least SOFF_TOUCH_QUIET_MS old */
static inline uint32_t
soff_touch_ms(uint32_t on_ms, uint32_t off_ms, bool screen_off, bool finger_down, uint64_t since_event_ms)
{
	if (off_ms == 0 || !screen_off || finger_down || since_event_ms < SOFF_TOUCH_QUIET_MS) {
		return on_ms;
	}
	if (off_ms > SOFF_TOUCH_MAX_MS) {
		off_ms = SOFF_TOUCH_MAX_MS;
	}
	return off_ms < on_ms ? on_ms : off_ms;
}

#endif /* HAKIOS_SCREEN_OFF_H */
