/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetfb/hakios.sweetfb_fadeoff.h, the framebuffer stand-in's display off and on in the
 * panel. A model of phone 2 on iOS 27 (notes/scion/fadeoff-1216.md) drives it at the vsync rate, with a caller that acts
 * as SweetFramebuffer.cpp does (sets the brightness, display off then the buffer black, display on):
 *   - lit: a frame every refresh; now and then a brightness change (the slider, auto-brightness);
 *   - a lock: the swap brightness to iOS's minimum at the press, its display off (selector 12) up to 300 ms after, or
 *     before it; the lock animation's frames for 250 ms; dark for 0.5-10 s;
 *   - a wake: the display on, the first frame 1-300 ms later (sometimes none for a second), iOS's brightness again or not;
 *     sometimes an unlock while still dimming.
 * Checked over random schedules: the dim goes in small steps and reaches 0 before the display off, which comes within
 * SFO_OFF_MAX_NS; no brightness jump while lit; the display on comes only after a fresh frame is on the panel (never the
 * old picture), never later than SFO_WAKE_MAX_NS after the on (a wake is never lost), and at the level from before the
 * lock's dim, set before the display on. Then six broken variants are each shown to fail.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/display/sweetfb/hakios.sweetfb_fadeoff.h"

static int failures, quiet;
#define CHECK(c, ...) do { if (!(c)) { failures++; if (!quiet && failures < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* --- the rules under test, real or broken ----------------------------------------------------------------------- */
struct ops {
	const char *name;
	void (*want)(struct sfo_state *, uint64_t, int);
	void (*off)(struct sfo_state *, uint64_t, uint64_t);
	void (*on)(struct sfo_state *, uint64_t);
	unsigned (*tick)(struct sfo_state *, uint64_t, int, int *);
};

/* 1: the display on at the on request: the old picture shows until the first frame */
static unsigned
b_on_at_once(struct sfo_state *s, uint64_t now, int fresh, int *level)
{
	(void)fresh;
	return sfo_tick(s, now, 1, level);
}

/* 2: the display off at once, the brightness where it was: no dim */
static unsigned
b_off_no_ramp(struct sfo_state *s, uint64_t now, int fresh, int *level)
{
	if (s->phase == SFO_DIMMING) {
		s->phase = SFO_DARK;
		return SFO_ACT_OFF;
	}
	return sfo_tick(s, now, fresh, level);
}

/* 3: the wake waits for a frame however long: a wake with no frame stays dark */
static unsigned
b_wait_forever(struct sfo_state *s, uint64_t now, int fresh, int *level)
{
	if (s->phase == SFO_WAKING && !fresh) {
		return 0;
	}
	return sfo_tick(s, now, fresh, level);
}

/* 4: lit again at the lock's dim (iOS's minimum), not at the level before it */
static void
b_restore_dim(struct sfo_state *s, uint64_t now, uint64_t press)
{
	int was = s->phase;

	sfo_off(s, now, press);
	if (was == SFO_LIT && s->target >= 0) {
		s->restore = s->target;
	}
}

/* 5: the display on first, the brightness a tick later */
static unsigned
b_on_before_level(struct sfo_state *s, uint64_t now, int fresh, int *level)
{
	static int owed = -1;
	unsigned act;

	if (owed >= 0 && s->phase == SFO_LIT) {
		*level = owed;
		owed = -1;
		return SFO_ACT_LEVEL;
	}
	act = sfo_tick(s, now, fresh, level);
	if ((act & SFO_ACT_ON) && (act & SFO_ACT_LEVEL)) {
		owed = *level;
		s->level = 0;
		return SFO_ACT_ON;
	}
	return act;
}

/* 6: iOS's brightness changes taken at once (the old way): a jump while lit */
static void
b_jump(struct sfo_state *s, uint64_t now, int level)
{
	sfo_want(s, now, level);
	if (s->phase == SFO_LIT) {
		s->step = SFO_LEVEL_MAX;
	}
}

static const struct ops real = { "the rule", sfo_want, sfo_off, sfo_on, sfo_tick };
static const struct ops broken[] = {
	{ "display on at the on request (old picture shown)", sfo_want, sfo_off, sfo_on, b_on_at_once },
	{ "display off with no dim", sfo_want, sfo_off, sfo_on, b_off_no_ramp },
	{ "a wake waits for a frame forever", sfo_want, sfo_off, sfo_on, b_wait_forever },
	{ "lit again at the lock's dim", sfo_want, b_restore_dim, sfo_on, sfo_tick },
	{ "display on before the brightness", sfo_want, sfo_off, sfo_on, b_on_before_level },
	{ "brightness changes jump", b_jump, sfo_off, sfo_on, sfo_tick },
};

/* --- the model ---------------------------------------------------------------------------------------------------- */
#define MS(x)   ((uint64_t)(x) * 1000000ULL)
#define DIM     12              /* iOS's minimum, as phone 2's panel took it */
#define MAXJUMP 22              /* 255 over SFO_RAMP_NS's 12 ticks, rounded up */

static uint64_t rnd_state;
static uint32_t
rnd(uint32_t n)
{
	rnd_state = rnd_state * 6364136223846793005ULL + 1442695040888963407ULL;
	return (uint32_t)(rnd_state >> 33) % n;
}

struct panel {
	int on;                 /* the panel's display on (DCS 29) / off (DCS 28) */
	int level;              /* its brightness */
	int black;              /* the buffer drawn black */
	uint64_t shown_swap;    /* the swap time of the frame on the panel */
};

struct run {
	const struct ops *o;
	struct sfo_state s;
	struct panel p;
	uint64_t now;
	uint64_t on_req;        /* the last on request (0: none) */
	int ios_on;             /* the display as iOS holds it */
	uint64_t pending;       /* a swap waiting to be shown (its time; 0 none) */
	int bad;                /* checks failed in this run */
};

/* one vsync: the caller as SweetFramebuffer.cpp: the frame first (if iOS has the display on, or while dimming), then the
 * rule's actions on the panel. Returns the actions. */
static unsigned
vsync(struct run *r)
{
	int level = -1, fresh = r->on_req != 0 && r->p.shown_swap > r->on_req;
	unsigned act = r->o->tick(&r->s, r->now, fresh, &level);

	if (act & SFO_ACT_LEVEL) {
		int jump = level > r->p.level ? level - r->p.level : r->p.level - level;

		if (r->p.on && r->p.level >= 0 && jump > MAXJUMP) {
			CHECK(0, "%s: a jump of %d levels while lit (%d -> %d) at %llu ms", r->o->name, jump, r->p.level, level,
			    (unsigned long long)(r->now / 1000000));
			r->bad++;
		}
		r->p.level = level;
	}
	if (act & SFO_ACT_OFF) {
		r->p.on = 0;
		r->p.black = 1;         /* (only after the display off) */
	}
	if (act & SFO_ACT_ON) {
		r->p.on = 1;
	}
	/* frames go to the panel while iOS has it on, or while it dims (the lock animation) */
	if (r->pending != 0 && (r->ios_on || r->s.phase == SFO_DIMMING)) {
		r->p.shown_swap = r->pending;
		r->p.black = 0;
		r->pending = 0;
	}
	r->now += SFO_TICK_NS;
	return act;
}

static void
ticks_until(struct run *r, uint64_t t, int frames)
{
	while (r->now < t) {
		if (frames) {
			r->pending = r->now;
		}
		vsync(r);
	}
}

/* one lock and wake; checks the off, the dark, the on */
static void
cycle(struct run *r)
{
	int lit_level = r->s.target >= 0 ? r->s.target : r->p.level;
	int quick = rnd(10) == 0;               /* an unlock while still dimming */
	int noframe = rnd(10) == 0;             /* a wake with no frame for a second */
	int64_t d = (int64_t)rnd(350) - 50;     /* the off, ms after the dim (before it when < 0) */
	uint64_t press = r->now, off_req, dark_ms = 500 + rnd(9500);
	int steps = 0, offs = 0, i;
	unsigned act;

	/* the press: the dim and the off in either order, the lock animation's frames for 250 ms */
	if (d < 0) {
		r->ios_on = 0;
		r->o->off(&r->s, r->now, press);
		off_req = r->now;
		ticks_until(r, r->now + MS(-d), 1);
		r->o->want(&r->s, r->now, DIM);
	} else {
		r->o->want(&r->s, r->now, DIM);
		ticks_until(r, r->now + MS(d), 1);
		r->ios_on = 0;
		r->o->off(&r->s, r->now, press);
		off_req = r->now;
	}
	if (quick) {
		ticks_until(r, r->now + MS(60), 1);
		r->ios_on = 1;
		r->on_req = r->now;
		r->o->on(&r->s, r->now);
		for (i = 0; i < 40; i++) {
			r->pending = r->now;
			vsync(r);
		}
		CHECK(r->p.on && r->p.level == lit_level, "%s: an unlock while dimming left the panel %s at %d (want %d)",
		    r->o->name, r->p.on ? "on" : "off", r->p.level, lit_level);
		r->bad += !(r->p.on && r->p.level == lit_level);
		return;
	}
	/* the dim and the display off */
	while (r->now < off_req + SFO_OFF_MAX_NS + 3 * SFO_TICK_NS && r->p.on) {
		if (r->now < press + MS(250)) {
			r->pending = r->now;
		}
		int before = r->p.level;
		act = vsync(r);
		steps += (act & SFO_ACT_LEVEL) && r->p.level != before;
		offs += (act & SFO_ACT_OFF) != 0;
	}
	CHECK(!r->p.on, "%s: no display off within %llu ms of the off", r->o->name,
	    (unsigned long long)((SFO_OFF_MAX_NS + 3 * SFO_TICK_NS) / 1000000));
	r->bad += r->p.on;
	if (lit_level >= 24) {
		CHECK(steps >= 6 && r->p.level == 0, "%s: the dim from %d went in %d steps to %d before the display off",
		    r->o->name, lit_level, steps, r->p.level);
		r->bad += !(steps >= 6 && r->p.level == 0);
	}
	/* dark */
	ticks_until(r, r->now + MS(dark_ms), 0);
	CHECK(!r->p.on && r->p.black, "%s: lit or not black while dark", r->o->name);
	r->bad += !(!r->p.on && r->p.black);
	/* the wake */
	uint64_t frame_at = r->now + (noframe ? MS(1000) : MS(1 + rnd(300))), lit_at = 0, shown_at = 0;
	r->ios_on = 1;
	r->on_req = r->now;
	r->o->on(&r->s, r->now);
	if (rnd(2)) {
		r->o->want(&r->s, r->now + MS(rnd(200)), lit_level);   /* iOS's brightness with its wake */
	}
	while (r->now < r->on_req + MS(1200)) {
		if (r->now >= frame_at) {
			r->pending = r->now;
		}
		int was_on = r->p.on;
		uint64_t was_shown = r->p.shown_swap;
		act = vsync(r);
		if (shown_at == 0 && r->p.shown_swap != was_shown && r->p.shown_swap > r->on_req) {
			shown_at = r->now;
		}
		if (!was_on && r->p.on) {
			lit_at = r->now;
			int fresh = was_shown > r->on_req;
			CHECK(fresh || lit_at - r->on_req >= SFO_WAKE_MAX_NS, "%s: display on %llu ms after the on, before a new "
			    "frame was on the panel (the old picture shown)", r->o->name,
			    (unsigned long long)((lit_at - r->on_req) / 1000000));
			r->bad += !(fresh || lit_at - r->on_req >= SFO_WAKE_MAX_NS);
			CHECK(r->p.level == lit_level, "%s: display on at brightness %d, before the lock %d", r->o->name,
			    r->p.level, lit_level);
			r->bad += r->p.level != lit_level;
		}
	}
	CHECK(lit_at != 0 && lit_at - r->on_req <= SFO_WAKE_MAX_NS + 3 * SFO_TICK_NS, "%s: the wake %s", r->o->name,
	    lit_at == 0 ? "never lit the panel (a lost wake)" : "lit late");
	r->bad += !(lit_at != 0 && lit_at - r->on_req <= SFO_WAKE_MAX_NS + 3 * SFO_TICK_NS);
	if (!noframe && lit_at != 0) {
		CHECK(lit_at <= shown_at + 2 * SFO_TICK_NS, "%s: lit %llu ms after the first new frame was shown", r->o->name,
		    (unsigned long long)((lit_at - shown_at) / 1000000));
		r->bad += lit_at > shown_at + 2 * SFO_TICK_NS;
	}
}

/* lit with frames for `ms', with a brightness change now and then */
static void
lit(struct run *r, uint64_t ms)
{
	uint64_t end = r->now + MS(ms);

	while (r->now < end) {
		if (rnd(90) == 0) {
			int to = 16 + (int)rnd(240);
			int was = r->p.level;

			r->o->want(&r->s, r->now, to);
			ticks_until(r, r->now + SFO_RAMP_NS + 2 * SFO_TICK_NS, 1);
			CHECK(r->p.level == to, "%s: a brightness change %d -> %d ended at %d", r->o->name, was, to, r->p.level);
			r->bad += r->p.level != to;
		}
		r->pending = r->now;
		vsync(r);
	}
}

/* `cycles' locks and wakes from a seed; the number of failed checks */
static int
run(const struct ops *o, uint64_t seed, int cycles)
{
	struct run r;

	memset(&r, 0, sizeof(r));
	rnd_state = seed * 2654435761ULL + 1;
	r.o = o;
	sfo_init(&r.s);
	r.p.on = 1;
	r.p.level = -1;         /* (the boot loader's, unknown to the rule: its first set is taken at once) */
	r.ios_on = 1;
	r.now = MS(1000);
	o->want(&r.s, r.now, 44);
	lit(&r, 500);
	for (int c = 0; c < cycles; c++) {
		cycle(&r);
		lit(&r, 300 + rnd(3000));
	}
	return r.bad;
}

/* the orders phone 2 shows, by hand: the dim then the off in the same tick, and the off with no brightness ever set */
static void
fixed_cases(void)
{
	struct sfo_state s;
	int level = -1;
	unsigned act;

	/* no brightness ever known: the off goes dark at once, the on lights with no brightness touched */
	sfo_init(&s);
	sfo_off(&s, MS(10), 0);
	act = sfo_tick(&s, MS(11), 0, &level);
	CHECK(act == SFO_ACT_OFF, "unknown brightness: off gives %u", act);
	sfo_on(&s, MS(500));
	act = sfo_tick(&s, MS(501), 1, &level);
	CHECK(act == SFO_ACT_ON, "unknown brightness: on gives %u", act);

	/* 44, the dim to 12 and the off in one tick (phone 2's lock), on: lit at 44 */
	sfo_init(&s);
	sfo_want(&s, MS(0), 44);
	(void)sfo_tick(&s, MS(17), 0, &level);
	sfo_want(&s, MS(5000), DIM);
	sfo_off(&s, MS(5000), MS(4990));
	int n = 0;
	uint64_t t = MS(5000);
	while ((act = sfo_tick(&s, t, 0, &level)) == SFO_ACT_LEVEL) {
		n++;
		t += SFO_TICK_NS;
	}
	CHECK(act == SFO_ACT_OFF && s.level == 0 && n >= 10 && t - MS(5000) <= SFO_OFF_MAX_NS,
	    "phone 2's lock: %u after %d steps, level %d, %llu ms", act, n, s.level, (unsigned long long)((t - MS(5000)) / 1000000));
	sfo_on(&s, MS(9000));
	CHECK(sfo_tick(&s, MS(9001), 0, &level) == 0, "a wake lit before a frame");
	act = sfo_tick(&s, MS(9020), 1, &level);
	CHECK(act == (SFO_ACT_LEVEL | SFO_ACT_ON) && level == 44, "phone 2's wake: %u at %d", act, level);
	CHECK(s.offs == 1 && s.ons == 1 && s.late_ons == 0, "counts %u %u %u", s.offs, s.ons, s.late_ons);
}

int
main(int argc, char **argv)
{
	int seeds = argc > 1 ? atoi(argv[1]) : 200, bad = 0;

	fixed_cases();
	for (int i = 0; i < seeds; i++) {
		bad += run(&real, (uint64_t)i, 20);
	}
	printf("%s: %d seeds x 20 lock/wake cycles: %d failed checks\n", real.name, seeds, bad);
	if (failures != 0) {
		printf("FAILED (%d)\n", failures);
		return 1;
	}
	for (unsigned b = 0; b < sizeof(broken) / sizeof(broken[0]); b++) {
		int caught = 0, saved = failures;

		quiet = 1;

		for (int i = 0; i < seeds && caught == 0; i++) {
			caught = run(&broken[b], (uint64_t)i, 20);
		}
		failures = saved;       /* (expected) */
		quiet = 0;
		printf("broken %u (%s): %s\n", b + 1, broken[b].name, caught ? "caught" : "NOT CAUGHT");
		if (!caught) {
			failures++;
		}
	}
	printf(failures == 0 ? "ALL PASS\n" : "FAILED (%d)\n", failures);
	return failures != 0;
}
