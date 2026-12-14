/* SPDX-License-Identifier: MIT-0 */
/*
 * The framebuffer stand-in's lock blank (boot-arg sweetfb_lockblank, on by default; sweetfb_lockblank=0 is the old way):
 * when the Power key locks the phone, the panel goes black, and it lights again with the first frame iOS draws after.
 * Plain C over times in nanoseconds, no kernel: the kernel's iokit/Kernel/arm/SweetFramebuffer.cpp (the xnu fork) calls
 * sflb_tick() from its vsync tick, tools/sweetfb_lockblank_test.c checks it on a host.
 *
 * Why (phone 2, 14 December 2026, notes/scion/lockhang-1214.md). iOS 27 never asks this framebuffer to turn the display
 * off after boot (RequestPowerChange(0), selector 12): SpringBoard's backlight code waits on CoreBrightness, which has no
 * container for the panel (docs/ios27/SLEEP.md, row 1e). So after a lock the panel stays lit and shows the lock screen,
 * while iOS holds the display to be off and drops every touch: a swipe up "does nothing" until Power is pressed again.
 * The owner took that for a hang. On the console log the two states differ in one thing: awake, the window server swaps
 * frames all the time (60 a second on the lock screen and Home); after a lock it swaps the lock animation's ~15 frames
 * and then none at all (10 minutes and more, minute changes included), until a Power press it takes as a wake.
 *
 * The rule. A Power press (key down) is looked at once. If the swaps stop for QUIET within ANIM of it (the lock
 * animation's frames end it; no frame at all after the press counts from the press), the panel fades to black as for
 * RequestPowerChange(0): that is the display iOS holds to be off. The first swap after that lights it again (a wake, a
 * notification, anything iOS draws is a display iOS holds to be on). A wake is told from a lock by its frames: a wake
 * draws on past ANIM (the lock screen draws all the time), a lock's animation is over well within it. So a press in the
 * dark that iOS takes as a lock (after losing the one before) blanks again, and a wake does not. When iOS itself turns
 * the display off (selector 12), this stays out of the way and forgets its own blank. A press iOS did not take as a
 * lock (its own lost presses; an app that draws nothing) at worst blanks a display iOS holds to be on: the next touch
 * makes iOS draw, and that lights it.
 *
 * The panel is only drawn black (the off path's fade): it stays powered, nothing else is told (starlte_display_power_set
 * is not called), so a wrong guess costs one dark screen until the next frame, never a driver left asleep.
 */
#ifndef HAKIOS_SWEETFB_LOCKBLANK_H
#define HAKIOS_SWEETFB_LOCKBLANK_H

#include <stdint.h>

#define SFLB_QUIET_NS   1500000000ULL   /* no swap for this long after a press: the display iOS holds to be off */
#define SFLB_ANIM_NS    1200000000ULL   /* that quiet must begin within this of the press: a lock animation, not a wake */

enum { SFLB_NONE = 0, SFLB_BLANK = 1, SFLB_UNBLANK = 2 };

struct sflb_state {
	uint64_t press_done;    /* the press last looked at (its time); a press is looked at once */
	uint64_t blank_at;      /* when the panel went black (valid while blanked) */
	int blanked;            /* black by this rule (not by iOS's selector 12) */
	uint32_t blanks, unblanks;
};

/*
 * One look, at `now`. `press`: the time of the last Power key down (0: none yet); `swap`: the time of the last swap (0:
 * none yet); `ios_off`: iOS itself has the display off (selector 12). All times on one clock, in ns. Returns what the
 * caller does to the panel: SFLB_BLANK (fade to black, as for an off), SFLB_UNBLANK (on, redraw the latest frame) or
 * SFLB_NONE.
 */
static inline int
sflb_tick(struct sflb_state *s, uint64_t now, uint64_t press, uint64_t swap, int ios_off)
{
	if (ios_off) {
		s->blanked = 0;         /* iOS's own off: its own on will follow; nothing of ours to undo */
		s->press_done = press;
		return SFLB_NONE;
	}
	if (s->blanked) {
		if (swap > s->blank_at) {
			s->blanked = 0;
			s->unblanks++;
			return SFLB_UNBLANK;
		}
		return SFLB_NONE;
	}
	if (press == 0 || press == s->press_done || press > now) {
		return SFLB_NONE;
	}
	uint64_t start = swap > press ? swap : press;   /* the quiet starts with the last frame after the press */
	if (start - press > SFLB_ANIM_NS) {
		s->press_done = press;  /* still drawing after the press: a wake, not a lock */
		return SFLB_NONE;
	}
	if (now < start || now - start < SFLB_QUIET_NS) {
		return SFLB_NONE;
	}
	s->press_done = press;
	s->blanked = 1;
	s->blank_at = now;
	s->blanks++;
	return SFLB_BLANK;
}

#endif /* HAKIOS_SWEETFB_LOCKBLANK_H */
