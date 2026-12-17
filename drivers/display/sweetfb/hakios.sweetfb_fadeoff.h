/* SPDX-License-Identifier: MIT-0 */
/*
 * The framebuffer stand-in's display off and on in the panel (boot-arg sweetfb_fadeoff, on by default; sweetfb_fadeoff=0
 * is the old pixel fade). Plain C over times in nanoseconds, no kernel: the kernel's iokit/Kernel/arm/SweetFramebuffer.cpp
 * (the xnu fork) calls it from its vsync tick, tools/sweetfb_fadeoff_test.c checks it on a host.
 *
 * Why (phone 2, 16 December 2026, notes/scion/fadeoff-1216.md). A lock went dark "like three lines going down the screen,
 * dimming it in three stages". The old off path faded the picture by the CPU: each vsync it read and halved every pixel of
 * the buffer the panel scans out (10 MB, not cached), then wrote black. The scan-out read the same buffer while the CPU
 * was halfway down it, so each step showed as a band sweeping down the screen. On top of that the panel's brightness
 * jumped in one step at the press: iOS 27 sets the swap brightness to its minimum just before its display off (selector
 * 12), and the panel took it at once (s6e3ha8: brightness 44 -> 12, one set, then "display off" in the same second).
 * CoreBrightness's own ramps go to the backlight service, which takes nothing (the swap brightness is the panel's only
 * source), so no ramp of iOS's reaches the panel: on Apple's hardware the display firmware ramps; here this does.
 *
 * What it does instead. No pixel is written while the panel is lit.
 *   - Brightness: every level iOS asks for (the swap brightness) is reached over SFO_RAMP_NS, a step each vsync, through
 *     the panel's own brightness (each set is taken whole by the panel at its next frame: nothing to tear).
 *   - Off (selector 12(0), or the lock blank's rule): the brightness ramps from where it is to 0 within SFO_OFF_MAX_NS,
 *     then the panel is told display off (DCS 28, Samsung's key around it). Only then may the caller draw the buffer
 *     black (nobody sees it). The panel stays powered and keeps its state; nothing goes to sleep.
 *     A dim of iOS's own after the Power press (its lock dims to its minimum before the off) is not what an on comes
 *     back at: the level before it is.
 *   - On (selector 12(1), or a frame after the lock blank): the panel stays off until a frame drawn after the on request
 *     has been put on the panel (on an earlier tick), so the old picture is never shown; then the brightness is set back
 *     to the level before the lock's dim and the panel is told display on (DCS 29), in that order, in one tick. If no
 *     such frame comes within SFO_WAKE_MAX_NS it lights anyway with what there is: a wake is never left dark.
 *   - An on while still dimming ramps back up (nothing went off); an off while waking goes back to dark at once.
 */
#ifndef HAKIOS_SWEETFB_FADEOFF_H
#define HAKIOS_SWEETFB_FADEOFF_H

#include <stdint.h>

#define SFO_TICK_NS      16666667ULL    /* a vsync at 60 Hz */
#define SFO_RAMP_NS      200000000ULL   /* a brightness change, and the lock's dim, over this */
#define SFO_OFF_MAX_NS   250000000ULL   /* off asked -> display off, at most */
#define SFO_WAKE_MAX_NS  500000000ULL   /* on asked -> display on without a fresh frame, at most */
#define SFO_LEVEL_MAX    255

enum { SFO_LIT = 0, SFO_DIMMING = 1, SFO_DARK = 2, SFO_WAKING = 3 };

/* what sfo_tick() asks of the caller, in this order: */
#define SFO_ACT_LEVEL   1u      /* set the panel brightness to *level */
#define SFO_ACT_OFF     2u      /* display off (DCS 28); after it, and only after it, the buffer may be drawn black */
#define SFO_ACT_ON      4u      /* display on (DCS 29), after the brightness of the same tick */

struct sfo_state {
	int phase;
	int level;              /* the brightness last asked of the panel (-1: unknown) */
	int target;             /* iOS's latest (-1: none yet) */
	int before;             /* iOS's one before that */
	uint64_t target_at;     /* when `target' changed */
	int step;               /* levels per tick toward the goal */
	int restore;            /* the level an on lights at */
	uint64_t off_at, on_at;
	uint32_t offs, ons, late_ons;
};

static inline void
sfo_init(struct sfo_state *s)
{
	s->phase = SFO_LIT;
	s->level = s->target = s->before = s->restore = -1;
	s->target_at = s->off_at = s->on_at = 0;
	s->step = 1;
	s->offs = s->ons = s->late_ons = 0;
}

/* levels per tick so that `from' reaches `to' within `ns' */
static inline int
sfo_step_for(int from, int to, uint64_t ns)
{
	int d = from > to ? from - to : to - from;
	int ticks = (int)((ns + SFO_TICK_NS / 2) / SFO_TICK_NS);

	ticks = ticks < 1 ? 1 : ticks;
	return d == 0 ? 1 : (d + ticks - 1) / ticks;
}

static inline int
sfo_clamp(int level)
{
	return level < 0 ? 0 : level > SFO_LEVEL_MAX ? SFO_LEVEL_MAX : level;
}

/* iOS asks for brightness `level' (0-255) at `now' */
static inline void
sfo_want(struct sfo_state *s, uint64_t now, int level)
{
	level = sfo_clamp(level);
	if (level == s->target) {
		return;
	}
	s->before = s->target;
	s->target = level;
	s->target_at = now;
	switch (s->phase) {
	case SFO_LIT:
		/* (the first level ever, with nothing known of the panel, is taken at once) */
		s->step = s->level < 0 ? SFO_LEVEL_MAX : sfo_step_for(s->level, level, SFO_RAMP_NS);
		break;
	case SFO_WAKING:
		s->restore = level;     /* the brightness iOS sends with its wake */
		break;
	default:
		break;                  /* dimming or dark: the off goes on; what to light at was settled by the off */
	}
}

/* iOS (or the lock blank) has the display off at `now'; `press': the last Power key down (0: none) */
static inline void
sfo_off(struct sfo_state *s, uint64_t now, uint64_t press)
{
	if (s->phase == SFO_WAKING) {
		s->phase = SFO_DARK;    /* the panel was not lit yet */
		return;
	}
	if (s->phase != SFO_LIT) {
		return;
	}
	s->phase = SFO_DIMMING;
	s->off_at = now;
	s->offs++;
	/* the lock dims to iOS's minimum after the press, just before its off: come back at the level before that dim */
	if (s->before >= 0 && s->before > s->target && press != 0 && press <= s->target_at && s->target_at <= now) {
		s->restore = s->before;
	} else {
		s->restore = s->target >= 0 ? s->target : s->level;
	}
	s->step = s->level < 0 ? SFO_LEVEL_MAX : sfo_step_for(s->level, 0, SFO_RAMP_NS);
}

/* iOS (or a frame after the lock blank) has the display on at `now' */
static inline void
sfo_on(struct sfo_state *s, uint64_t now)
{
	if (s->phase == SFO_DIMMING) {
		s->phase = SFO_LIT;     /* never went off: back up */
		s->target = s->restore;
		s->step = s->level < 0 ? SFO_LEVEL_MAX : sfo_step_for(s->level, s->restore, SFO_RAMP_NS);
		s->ons++;
	} else if (s->phase == SFO_DARK) {
		s->phase = SFO_WAKING;
		s->on_at = now;
		s->ons++;
	}
}

static inline int
sfo_toward(int from, int to, int step)
{
	if (from < to) {
		return from + step > to ? to : from + step;
	}
	return from - step < to ? to : from - step;
}

/*
 * One vsync at `now'. `fresh': a frame drawn after the last on request is already on the panel (put there by an earlier
 * tick). Returns SFO_ACT_* bits; *level is the brightness to set with SFO_ACT_LEVEL.
 */
static inline unsigned
sfo_tick(struct sfo_state *s, uint64_t now, int fresh, int *level)
{
	switch (s->phase) {
	case SFO_LIT:
		if (s->target < 0 || s->level == s->target) {
			return 0;
		}
		s->level = s->level < 0 ? s->target : sfo_toward(s->level, s->target, s->step);
		*level = s->level;
		return SFO_ACT_LEVEL;
	case SFO_DIMMING:
		if (s->level > 0 && now - s->off_at < SFO_OFF_MAX_NS) {
			s->level = sfo_toward(s->level, 0, s->step);
			*level = s->level;
			return SFO_ACT_LEVEL;   /* (0 is shown for a frame before the display off) */
		}
		s->phase = SFO_DARK;
		return SFO_ACT_OFF;
	case SFO_WAKING:
		if (!fresh && now - s->on_at < SFO_WAKE_MAX_NS) {
			return 0;
		}
		if (!fresh) {
			s->late_ons++;
		}
		s->phase = SFO_LIT;
		if (s->restore < 0) {
			return SFO_ACT_ON;      /* (no brightness ever known: none was changed by the off either) */
		}
		s->level = s->target = s->restore;
		*level = s->level;
		return SFO_ACT_LEVEL | SFO_ACT_ON;
	default:
		return 0;
	}
}

#endif /* HAKIOS_SWEETFB_FADEOFF_H */
