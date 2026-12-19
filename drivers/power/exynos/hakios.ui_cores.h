/* SPDX-License-Identifier: MIT-0 */
/*
 * Which cores the scheduler is offered while the interface is in use (iOS 27 on the Galaxy S9; docs/ios27/PACING.md), as
 * plain C tested on the host (tools/ui-cores-test.sh). Copied into the fork as bsd/dev/hakios.ui_cores.h
 * (profiles/ios-27.copy); the governor (bsd/dev/hakios.exynos_cpufreq.c) goes through it.
 *
 * Why: XNU here is symmetric (hw.nperflevels=1, one processor set). sweetspeed&65536 offers the scheduler cpu0 (an A55, the
 * boot processor) and the four M3s (0xf1). The UI's main threads then spend 16 to 25 % of their time on cpu0, which the
 * governor keeps at 455-715 MHz while the M3s run at 1794 MHz, and a frame whose work lands there is late.
 *
 * kern.hakios.ui_cpu0 (UICORES_*):
 *   0  cpu0 offered as before: the mask is the caller's, untouched
 *   1  cpu0 not offered while the interface is in use (a finger down, frames moving) and for UICORES_LINGER_MS after the
 *      last such look; offered again once still
 *   2  cpu0 never offered (diagnostic)
 *   3  cpu0 not offered only while a finger drives the frames: frames moving (as in 1, with its linger) and a touch less
 *      than UICORES_TOUCH_MS ago that came after the display last came on. Offered whatever else for UICORES_PRESS_MS
 *      after a Power press and while the display is off, so the lock, the wake and the lock screen keep it.
 * A recommendation moves no bound thread (an FP16 pin to an A55, a per-CPU kernel thread) and no interrupt: cpu0 still
 * runs those. The mask given back always keeps a core other than cpu0, or is the caller's own.
 *
 * Why mode 3: mode 1 holds cpu0 out whenever frames move, with or without a finger. After an unlock Home animates at
 * 60 fps for 5-8 s with no finger down; mode 1 keeps cpu0 out all that time, the A55s then carry only FP16-pinned threads
 * and sit at 455 MHz (with cpu0 offered, cpu0 runs at 1794 MHz and 60-100 % load in that phase). A Power press made in
 * it was acted on 4.4-5.4 s late in 7 of 17 locks (2 of 17 with cpu0 offered; the gate counts them as "not dark" and
 * "wake press lost"). Mode 3 gives cpu0 back once the finger has been gone UICORES_TOUCH_MS and holds it offered from
 * the press, and the stall win of mode 1 was measured on finger-driven workloads (flicks, Settings, open/close).
 *
 * Nothing here talks to hardware, takes a lock or allocates; the caller owns the state.
 */
#ifndef HAKIOS_UI_CORES_H
#define HAKIOS_UI_CORES_H

#include <stdbool.h>
#include <stdint.h>

#define UICORES_OFFERED         0u      /* cpu0 offered as before */
#define UICORES_OFF_IN_USE      1u      /* cpu0 not offered while the interface is in use */
#define UICORES_OFF_ALWAYS      2u      /* cpu0 never offered */
#define UICORES_OFF_DRIVEN      3u      /* cpu0 not offered while a finger drives the frames, never in a lock or a wake */
#define UICORES_MODE_MAX        UICORES_OFF_DRIVEN
#define UICORES_CPU0            0x1u    /* cpu0's bit in a recommended-cores mask */
#define UICORES_LINGER_MS       500u    /* after the last look in use: cpu0 still not offered for this long */
#define UICORES_TOUCH_MS        2000u   /* mode 3: a touch drives the frames for this long (a fling's coast) */
#define UICORES_PRESS_MS        3000u   /* mode 3: after a Power press cpu0 is offered for this long (the lock, the wake) */

struct uicores_state {
	/* the caller's, filled before each look (zeroed: no touch, no press, the display on) */
	uint64_t touch_ms;      /* the last finger event, on now_ms's clock */
	bool seen_touch;        /* there has been one */
	uint64_t press_ms;      /* the last Power press, on now_ms's clock */
	bool seen_press;        /* there has been one */
	bool display_off;       /* the display is off */
	/* this file's */
	uint64_t last_use_ms;   /* the last look that saw the interface in use */
	bool seen_use;          /* there has been one */
	uint64_t on_ms;         /* the look that first saw the display on again */
	bool seen_on;           /* there has been one */
	bool was_off;           /* the look before saw the display off */
};

/* `at` is less than `span` ms before now_ms, or stamped after it (an event between the caller's two reads of the clock) */
static inline bool
uicores_within(uint64_t now_ms, uint64_t at, uint32_t span)
{
	return now_ms < at || now_ms - at < span;
}

/* a lock or a wake under way: the display off, or a Power press less than UICORES_PRESS_MS ago */
static inline bool
uicores_transition(uint64_t now_ms, const struct uicores_state *s)
{
	return s->display_off || (s->seen_press && uicores_within(now_ms, s->press_ms, UICORES_PRESS_MS));
}

/* a finger drives the frames: a recent touch, and not one from before the display last came on */
static inline bool
uicores_driven(uint64_t now_ms, const struct uicores_state *s)
{
	return s->seen_touch && uicores_within(now_ms, s->touch_ms, UICORES_TOUCH_MS) &&
	       (!s->seen_on || s->touch_ms >= s->on_ms);
}

/* the mask to offer: `base` (what the rest of the governor offers), less cpu0 when this mode says so now */
static inline uint32_t
uicores_mask(uint32_t mode, uint32_t base, bool in_use, uint64_t now_ms, struct uicores_state *s)
{
	bool drop, moving;

	if (in_use) {
		s->last_use_ms = now_ms;
		s->seen_use = true;
	}
	if (s->was_off && !s->display_off) {
		s->on_ms = now_ms;
		s->seen_on = true;
	}
	s->was_off = s->display_off;
	if ((base & ~UICORES_CPU0) == 0) {
		return base;            /* cpu0 is all there is: never leave the scheduler nothing */
	}
	moving = s->seen_use && now_ms - s->last_use_ms < UICORES_LINGER_MS;
	switch (mode) {
	case UICORES_OFF_ALWAYS:
		drop = true;
		break;
	case UICORES_OFF_IN_USE:
		drop = moving;
		break;
	case UICORES_OFF_DRIVEN:
		drop = moving && uicores_driven(now_ms, s) && !uicores_transition(now_ms, s);
		break;
	default:
		drop = false;
		break;
	}
	return drop ? base & ~UICORES_CPU0 : base;
}

#endif /* HAKIOS_UI_CORES_H */
