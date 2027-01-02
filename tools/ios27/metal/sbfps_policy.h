/* SPDX-License-Identifier: MIT-0 */
/*
 * sbfps's rules as plain C (tools/ios27/metal/sbfps.m includes this; tools/ios27/metal/sbfps-policy-test.sh tests it on the
 * host). No Objective-C, no clock, no state: the caller passes what it knows.
 *
 * Requests (CAFrameRateRange: minimum, maximum, preferred; 0 = "not said"):
 *   sbfps_raise()      a request whose most is under 60 gets 60 as its most and preferred; one whose preferred is under
 *                      60 gets 60 as preferred; a range that already allows 60 keeps its minimum and maximum.
 *   sbfps_link_range() what a display link gets. While the phone is in use (a touch in the last SBFPS_HOLD_MS) it is
 *                      raised as above: flicks, the switcher, launches. When nothing has touched the screen for that long
 *                      the link gets what SpringBoard asked for. A link SpringBoard runs only to show the time (the Clock
 *                      icon's second hand) is never raised, and while idle gets at most SBFPS_IDLE_FPS frames a second: an idle
 *                      home screen is then composed a few times a second instead of 60 (idle redraws cost the GPU, the
 *                      DPP copy and a big core every frame).
 *   sbfps_in_use()     the touch rule: a touch at or after now - SBFPS_HOLD_MS (times in ms, any epoch the caller keeps).
 */
#ifndef SBFPS_POLICY_H
#define SBFPS_POLICY_H
#include <stdint.h>

#define SBFPS_FLOOR     60.0f   /* the panel's rate: what a raised request asks for */
#define SBFPS_HOLD_MS   3000u   /* a touch keeps display links raised this long (a flick's glide, a launch, a close) */
#define SBFPS_IDLE_FPS  4.0f    /* a clock-only link while nothing is in use: at most this many frames a second */

typedef struct { float minimum, maximum, preferred; } sbfps_range;   /* CAFrameRateRange's layout */

static inline sbfps_range sbfps_raise(sbfps_range r)
{
	if (r.maximum > 0.0f && r.maximum < SBFPS_FLOOR) {
		r.maximum = SBFPS_FLOOR;
		r.preferred = SBFPS_FLOOR;
	}
	if (r.preferred > 0.0f && r.preferred < SBFPS_FLOOR)
		r.preferred = SBFPS_FLOOR;
	return r;
}

static inline int sbfps_changed(sbfps_range a, sbfps_range b)
{
	return a.minimum != b.minimum || a.maximum != b.maximum || a.preferred != b.preferred;
}

static inline int sbfps_in_use(uint64_t now_ms, uint64_t last_touch_ms, int touched_ever)
{
	return touched_ever && now_ms - last_touch_ms < SBFPS_HOLD_MS;   /* a stamp after now wraps: idle */
}

/* A link that only shows the time, while idle: SBFPS_IDLE_FPS at most (its minimum lowered with it, so the range stays a range). */
static inline sbfps_range sbfps_idle_cap(sbfps_range r)
{
	if (r.maximum == 0.0f || r.maximum > SBFPS_IDLE_FPS)
		r.maximum = SBFPS_IDLE_FPS;
	if (r.preferred == 0.0f || r.preferred > r.maximum)
		r.preferred = r.maximum;
	if (r.minimum > r.maximum)
		r.minimum = r.maximum;
	return r;
}

/* asked: SpringBoard's request; in_use: sbfps_in_use(); clock_only: the link's target is one that only shows the time */
static inline sbfps_range sbfps_link_range(sbfps_range asked, int in_use, int clock_only)
{
	if (clock_only)
		return in_use ? asked : sbfps_idle_cap(asked);   /* a second hand never needs the panel's every refresh */
	return in_use ? sbfps_raise(asked) : asked;
}

#endif /* SBFPS_POLICY_H */
