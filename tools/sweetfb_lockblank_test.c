/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetfb/hakios.sweetfb_lockblank.h, the framebuffer stand-in's lock blank. A model of what
 * iOS 27 does on phone 2 (notes/scion/lockhang-1214.md) drives sflb_tick() at the vsync rate:
 *   - awake, iOS swaps a frame every refresh (the lock screen and Home draw all the time), or, in a still app, only for
 *     a while after a touch;
 *   - a Power press it takes while awake locks: the lock animation's 15 frames, then the display is off and nothing is
 *     swapped; one it takes while off wakes: frames from the next refresh on; it loses some presses (as it does);
 *   - touches while off are dropped; a notification while off draws (the display is on again for iOS);
 *   - now and then iOS's own selector 12 turns the display off and on.
 * Checked, over random schedules and the cycles phone 2 ran: after a lock the panel is black once the animation is over
 * (no lit lock screen that ignores touches); while iOS draws the panel is never black for more than a refresh; a wake
 * after a lost press, a still app, a press with no lock, and iOS's own off all come out right. Then four broken rules
 * (never blank, light on the press, blank on any quiet, a 5 s window) are each shown to fail.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/display/sweetfb/hakios.sweetfb_lockblank.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; if (failures < 30) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

typedef int (*tick_fn)(struct sflb_state *, uint64_t, uint64_t, uint64_t, int);

/* --- broken rules: each must be caught ---------------------------------------------------------------------------- */
static int
never_blank(struct sflb_state *s, uint64_t now, uint64_t press, uint64_t swap, int ios_off)
{
	(void)s; (void)now; (void)press; (void)swap; (void)ios_off;
	return SFLB_NONE;       /* the old way: the lit, dead lock screen */
}

static int
light_on_press(struct sflb_state *s, uint64_t now, uint64_t press, uint64_t swap, int ios_off)
{
	if (s->blanked && press > s->blank_at) {
		s->blanked = 0;         /* lights on any press in the dark, drawn or not */
		s->press_done = press;
		return SFLB_UNBLANK;
	}
	return sflb_tick(s, now, press, swap, ios_off);
}

static int
blank_on_quiet(struct sflb_state *s, uint64_t now, uint64_t press, uint64_t swap, int ios_off)
{
	(void)press;
	if (ios_off) {
		s->blanked = 0;
		return SFLB_NONE;
	}
	if (s->blanked) {
		if (swap > s->blank_at) {
			s->blanked = 0;
			return SFLB_UNBLANK;
		}
		return SFLB_NONE;
	}
	if (now - swap >= SFLB_QUIET_NS) {      /* no press needed: a still app goes black */
		s->blanked = 1;
		s->blank_at = now;
		return SFLB_BLANK;
	}
	return SFLB_NONE;
}

static int
long_window(struct sflb_state *s, uint64_t now, uint64_t press, uint64_t swap, int ios_off)
{
	/* the rule with a 5 s window in place of ANIM: a wake into a still screen is taken for a lock */
	if (ios_off || s->blanked || press == 0 || press == s->press_done || press > now) {
		return sflb_tick(s, now, press, swap, ios_off);
	}
	uint64_t start = swap > press ? swap : press;
	if (start - press > 5000000000ULL) {
		s->press_done = press;
		return SFLB_NONE;
	}
	if (now - start < SFLB_QUIET_NS) {
		return SFLB_NONE;
	}
	s->press_done = press;
	s->blanked = 1;
	s->blank_at = now;
	s->blanks++;
	return SFLB_BLANK;
}

/* --- the model ------------------------------------------------------------------------------------------------------ */
#define MS 1000000ULL
#define VSYNC (16667 * 1000ULL)

struct model {
	uint64_t now, press, swap;
	int awake;              /* iOS holds the display on */
	int still;              /* the app on screen draws only after a touch */
	uint64_t draw_until;    /* a still app draws until then */
	int anim_left;          /* lock animation frames to come */
	int ios_off;            /* iOS's own selector 12 off */
	int black;              /* the panel as the kernel shows it */
	uint64_t lock_at;       /* when the last lock took (0: awake) */
	uint64_t anim_end;      /* the lock animation's last frame */
	uint64_t ev[6];         /* the last events (debug) */
	uint64_t frame_since;   /* the first swap the panel has not lit for (0: none) */
	int last_lost;          /* iOS did not take the last press */
	uint32_t lp, wp, lost, notes, touches;
	struct sflb_state s;
	tick_fn tick;
	int bad_lit_dead, bad_black_drawing, bad_black_awake;
};

static uint64_t rng = 0x9e3779b97f4a7c15ULL;
static uint32_t
rnd(uint32_t n)
{
	rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
	return (uint32_t)(rng % n);
}

static void
m_press(struct model *m, int lost)
{
	m->press = m->now;
	m->last_lost = lost;
	if (lost) {
		m->lost++;
		return;
	}
	if (m->awake) {
		m->lp++;
		m->anim_left = 15;
		m->awake = 0;
		m->lock_at = m->now;
	} else {
		m->wp++;
		m->awake = 1;
		m->lock_at = 0;
		m->draw_until = m->now + 2000 * MS;     /* a still screen draws its wake for a while */
	}
}

static void
m_refresh(struct model *m)
{
	int draws = 0;
	if (m->anim_left > 0) {
		if (rnd(3) != 0) {      /* a slow compositor spreads the animation's frames */
			m->anim_left--;
			draws = 1;
			m->anim_end = m->now;
		}
	} else if (m->awake && !m->ios_off && (!m->still || m->now < m->draw_until)) {
		draws = 1;
	}
	if (draws) {
		m->swap = m->now;
		if (m->black && m->frame_since == 0) {
			m->frame_since = m->now;
		}
	}
	int r = m->tick(&m->s, m->now, m->press, m->swap, m->ios_off);
	if (r == SFLB_BLANK) {
		m->black = 1;
	} else if (r == SFLB_UNBLANK) {
		m->black = 0;
	}
	if (!m->black) {
		m->frame_since = 0;
	}
	int shown_black = m->black || m->ios_off;
	/* after a lock, once the animation and the quiet are over, a lit panel is the lit, dead lock screen */
	uint64_t from = m->anim_end > m->press ? m->anim_end : m->press;
	if (m->anim_left == 0 && !m->awake && !m->ios_off && m->lock_at && m->now > from + SFLB_QUIET_NS + 2 * VSYNC && !shown_black) {
		if (getenv("SFLB_WHY") && m->bad_lit_dead == 0) {
			printf("lit dead at %llu: press %llu swap %llu lock_at %llu anim_end %llu press_done %llu blanked %d lost %d\n",
			    (unsigned long long)(m->now / MS), (unsigned long long)(m->press / MS), (unsigned long long)(m->swap / MS),
			    (unsigned long long)(m->lock_at / MS), (unsigned long long)(m->anim_end / MS),
			    (unsigned long long)(m->s.press_done / MS), m->s.blanked, m->last_lost);
		}
		m->bad_lit_dead++;
	}
	/* while iOS draws, black for more than a refresh is a frame the user never sees */
	if (m->black && m->frame_since && m->now > m->frame_since + VSYNC) {
		m->bad_black_drawing++;
	}
	/* awake, black only after a press iOS did not take (it may look like a lock): never after a wake, a
	 * notification or a touch */
	if (m->black && m->awake && !m->ios_off && !m->last_lost) {
		if (getenv("SFLB_WHY") && m->bad_black_awake == 0) {
			printf("black awake at %llu: press %llu swap %llu blank_at %llu press_done %llu draw_until %llu lp %u wp %u\n",
			    (unsigned long long)(m->now / MS), (unsigned long long)(m->press / MS), (unsigned long long)(m->swap / MS),
			    (unsigned long long)(m->s.blank_at / MS), (unsigned long long)(m->s.press_done / MS),
			    (unsigned long long)(m->draw_until / MS), m->lp, m->wp);
		}
		m->bad_black_awake++;
	}
}

static void
m_run(struct model *m, uint64_t dur)
{
	uint64_t end = m->now + dur;
	while (m->now < end) {
		m->now += VSYNC;
		m_refresh(m);
	}
}

static void
m_init(struct model *m, tick_fn t, int still)
{
	memset(m, 0, sizeof(*m));
	m->now = 1000 * MS;
	m->awake = 1;
	m->still = still;
	m->tick = t;
}

static int
bad(const struct model *m)
{
	return m->bad_lit_dead + m->bad_black_drawing + m->bad_black_awake;
}

/* phone 2's cycles (marks-t1.txt, 21:32-21:37): lock, wait W, wake (the first one lost), swipe */
static int
phone_cycles(tick_fn t)
{
	struct model m;
	int b = 0;
	static const uint64_t waits[] = { 6000, 3000, 15000, 40000, 600000 };
	for (int still = 0; still < 2; still++) {
		m_init(&m, t, still);
		for (unsigned i = 0; i < sizeof(waits) / sizeof(waits[0]); i++) {
			m_press(&m, 0);                 /* lock */
			m_run(&m, waits[i] * MS);
			m_press(&m, i == 0);            /* wake, the first lost as on phone 2 */
			m_run(&m, 2000 * MS);
			if (i == 0) {
				m_press(&m, 0);         /* the second press wakes */
				m_run(&m, 2000 * MS);
			}
			m.draw_until = m.now + 500 * MS; /* the swipe */
			m_run(&m, 8000 * MS);
		}
		b += bad(&m);
	}
	return b;
}

static int
random_run(tick_fn t, uint32_t seed, int still)
{
	struct model m;
	rng = 0x9e3779b97f4a7c15ULL ^ ((uint64_t)seed * 0x100000001b3ULL);
	m_init(&m, t, still);
	for (int ev = 0; ev < 400; ev++) {
		switch (rnd(8)) {
		case 0: case 1: case 2:
			m_press(&m, rnd(6) == 0);
			break;
		case 3:
			m.touches++;
			if (m.awake && !m.ios_off && m.draw_until < m.now + 100 * MS) {
				m.draw_until = m.now + (100 + rnd(900)) * MS;   /* a touch: the app answers */
			}
			break;
		case 4:
			if (!m.awake && rnd(3) == 0) {
				m.notes++;          /* a notification: iOS wakes the display and draws */
				m.awake = 1;
				m.lock_at = 0;
				m.draw_until = m.now + 2000 * MS;
			}
			break;
		case 5:
			if (rnd(4) == 0) {
				m.ios_off = !m.ios_off; /* iOS's own selector 12 */
				m.lock_at = 0;
				if (m.ios_off) {
					m.black = 0;    /* the kernel's off path draws it black: not ours */
				} else {
					m.awake = 1;    /* iOS's own on: the display is on */
				}
			}
			break;
		default:
			break;
		}
		m_run(&m, (uint64_t)(rnd(4) == 0 ? 20000 + rnd(60000) : 16 + rnd(4000)) * MS);
	}
	if (getenv("SFLB_WHY") && bad(&m)) {
		printf("seed %u still %d: lit dead %d, black drawing %d, black awake %d\n", seed, still, m.bad_lit_dead,
		    m.bad_black_drawing, m.bad_black_awake);
	}
	return bad(&m);
}

int
main(int argc, char **argv)
{
	unsigned seeds = argc > 1 ? (unsigned)atoi(argv[1]) : 300;
	long checks = 0;

	/* the rule itself */
	CHECK(phone_cycles(sflb_tick) == 0, "phone 2's cycles: %d bad looks", phone_cycles(sflb_tick));
	checks++;
	for (unsigned i = 0; i < seeds; i++) {
		for (int still = 0; still < 2; still++) {
			int b = random_run(sflb_tick, i, still);
			CHECK(b == 0, "seed %u still %d: %d bad looks", i, still, b);
			checks++;
		}
	}

	/* the exact moments: a lock on a drawing screen blanks QUIET after the animation, a frame lights at once */
	{
		struct sflb_state s = { 0 };
		uint64_t t0 = 10000 * MS, last = t0 + 250 * MS;
		CHECK(sflb_tick(&s, last + SFLB_QUIET_NS - 1, t0, last, 0) == SFLB_NONE, "blanked before the quiet");
		CHECK(sflb_tick(&s, last + SFLB_QUIET_NS, t0, last, 0) == SFLB_BLANK, "not blanked after the quiet");
		CHECK(sflb_tick(&s, last + SFLB_QUIET_NS + VSYNC, t0, last, 0) == SFLB_NONE, "blanked twice");
		CHECK(sflb_tick(&s, last + 3 * SFLB_QUIET_NS, t0, last + 2 * SFLB_QUIET_NS, 0) == SFLB_UNBLANK, "a frame left it black");
		CHECK(sflb_tick(&s, last + 9 * SFLB_QUIET_NS, t0, last + 2 * SFLB_QUIET_NS, 0) == SFLB_NONE, "one press blanked twice");
		CHECK(s.blanks == 1 && s.unblanks == 1, "counts %u %u", s.blanks, s.unblanks);
		checks += 6;
	}
	/* a press after which iOS draws on for longer than ANIM is a wake, not a lock, even when it stops later */
	{
		struct sflb_state s = { 0 };
		uint64_t p = 10000 * MS, sw = p + SFLB_ANIM_NS + MS;
		CHECK(sflb_tick(&s, sw, p, sw, 0) == SFLB_NONE, "blank while drawing");
		CHECK(sflb_tick(&s, sw + 10 * SFLB_QUIET_NS, p, sw, 0) == SFLB_NONE, "a late quiet blanked");
		checks += 2;
	}
	/* iOS's own off: nothing, and a blank of ours is forgotten */
	{
		struct sflb_state s = { 0 };
		uint64_t p = 10000 * MS;
		CHECK(sflb_tick(&s, p + 2 * SFLB_QUIET_NS, p, 0, 0) == SFLB_BLANK, "no blank with no frame after the press");
		CHECK(sflb_tick(&s, p + 3 * SFLB_QUIET_NS, p, 0, 1) == SFLB_NONE && !s.blanked, "iOS's off kept our blank");
		CHECK(sflb_tick(&s, p + 4 * SFLB_QUIET_NS, p, 0, 0) == SFLB_NONE, "the same press blanked again after iOS's on");
		checks += 3;
	}
	/* no press yet, a press in the future (a clock read out of order): nothing */
	{
		struct sflb_state s = { 0 };
		CHECK(sflb_tick(&s, 99000 * MS, 0, 0, 0) == SFLB_NONE, "blank with no press");
		CHECK(sflb_tick(&s, 99000 * MS, 99001 * MS, 0, 0) == SFLB_NONE, "blank on a future press");
		checks += 2;
	}

	/* each broken rule is caught */
	static const struct { const char *name; tick_fn f; } broken[] = {
		{ "never blank (the old way)", never_blank },
		{ "light on any press", light_on_press },
		{ "blank on any quiet", blank_on_quiet },
		{ "a 5 s window", long_window },
	};
	for (unsigned k = 0; k < sizeof(broken) / sizeof(broken[0]); k++) {
		int b = phone_cycles(broken[k].f);
		unsigned caught = b > 0;
		for (unsigned i = 0; i < seeds; i++) {
			for (int still = 0; still < 2; still++) {
				caught += random_run(broken[k].f, i, still) > 0;
			}
		}
		printf("broken rule \"%s\": caught in %u of %u runs (phone cycles: %d bad looks)\n", broken[k].name, caught,
		    2 * seeds + 1, b);
		CHECK(caught >= 1 + seeds / 10, "broken rule \"%s\" caught only %u times", broken[k].name, caught);
		checks++;
	}

	printf("sweetfb_lockblank: %ld checks, %d failed\n", checks, failures);
	return failures != 0;
}
