/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/idle_big_test.c: drivers/power/exynos/cpufreq/hakios.idle_big.h on a computer, under the address and undefined-behaviour
 * sanitizers (tools/idle-big-test.sh). The Galaxy S9's big cores while nobody uses the phone (docs/ios27/SLEEP.md).
 *
 * What is checked:
 *   - with no boot-argument (0) both rules give today's behaviour, whatever the inputs;
 *   - the idle floor: never above the floor it replaces, never under 650000, only after gov_idle_after_ms with nothing in
 *     use, today's floor in the same call that sees a finger or a frame; no overflow;
 *   - parking: only with the screen off long enough, the interface still, the path safe, all four M3s online and the load
 *     fitting for three looks running; never again within 5 s of the cores coming back;
 *   - the way back: the very first look after the screen is on, a finger lands or the path turns unsafe returns
 *     IBIG_UNPARK, whatever the dwell; a load two cores cannot carry brings them back at the second look;
 *   - wake latency, on a model of the governor's looks (40 ms on, 1000 ms off): from 20000 screen-on moments at any phase
 *     of the window, the time to four cores running is at most ibig_wake_us(0, 2) = 600 us when the event wakes the
 *     governor's thread, and at most one window more when it does not;
 *   - a random walk of 200000 looks: the cores are never parked while the screen is on or the phone is in use.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../drivers/power/exynos/cpufreq/hakios.idle_big.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 12345;

static uint32_t
rnd(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static void
test_floor(void)
{
	CHECK(ibig_idle_floor(1794000, 0, false, 1000000, 3000) == 1794000, "no arg");
	CHECK(ibig_idle_floor(1794000, 962000, true, 1000000, 3000) == 1794000, "in use");
	CHECK(ibig_idle_floor(1794000, 962000, false, 2999, 3000) == 1794000, "not yet");
	CHECK(ibig_idle_floor(1794000, 962000, false, 3000, 3000) == 962000, "idle 3 s");
	CHECK(ibig_idle_floor(1794000, 962000, false, 0, 0) == 962000, "after 0: at once");
	CHECK(ibig_idle_floor(1794000, 1, false, 5000, 3000) == 650000, "under min-freq");
	CHECK(ibig_idle_floor(1794000, 2314000, false, 5000, 3000) == 1794000, "above the floor");
	CHECK(ibig_idle_floor(650000, 962000, false, 5000, 3000) == 650000, "a floor already low");
	CHECK(ibig_idle_floor(1794000, 650000, false, 600000, UINT32_MAX) == 650000, "after capped");
	CHECK(ibig_idle_floor(1794000, 650000, false, 599999, UINT32_MAX) == 1794000, "after capped, not yet");
	CHECK(ibig_idle_floor(1794000, 650000, false, UINT64_MAX, UINT32_MAX) == 650000, "huge");
	for (uint32_t floor = 600000; floor <= 2400000; floor += 100000) {
		for (uint32_t idle = 0; idle <= 2400000; idle += 50000) {
			for (uint64_t t = 0; t <= 6000; t += 500) {
				uint32_t got = ibig_idle_floor(floor, idle, false, t, 3000);

				CHECK(got <= floor, "grid: %u above the floor %u", got, floor);
				CHECK(got == floor || got >= IBIG_MIN_KHZ, "grid: %u under min-freq", got);
				CHECK(ibig_idle_floor(floor, idle, true, t, 3000) == floor, "grid: in use");
			}
		}
	}
}

static struct ibig_look
quiet_look(uint64_t now_ms)
{
	struct ibig_look l;

	memset(&l, 0, sizeof(l));
	l.enabled = 1;
	l.screen_off = true;
	l.off_for_ms = 60000;
	l.after_s = 10;
	l.safe = true;
	l.online = 4;
	l.load = 10;
	l.now_ms = now_ms;
	return l;
}

/* looks until the cores are parked (0: never within `most`) */
static unsigned
park(struct ibig_park *s, uint64_t *now_ms, unsigned most)
{
	for (unsigned i = 1; i <= most; i++) {
		struct ibig_look l = quiet_look(*now_ms);

		*now_ms += 1000;
		if (ibig_park_step(s, &l) == IBIG_PARK) {
			return i;
		}
	}
	return 0;
}

static void
test_park(void)
{
	struct ibig_park s;
	struct ibig_look l;
	uint64_t now = 100000;

	/* the rule off: never */
	memset(&s, 0, sizeof(s));
	for (int i = 0; i < 100; i++) {
		l = quiet_look(now += 1000);
		l.enabled = 0;
		CHECK(ibig_park_step(&s, &l) == IBIG_KEEP && !s.parked, "off: parked");
	}
	/* each condition missing: never */
	for (int which = 0; which < 6; which++) {
		memset(&s, 0, sizeof(s));
		for (int i = 0; i < 50; i++) {
			l = quiet_look(now += 1000);
			switch (which) {
			case 0: l.screen_off = false; break;
			case 1: l.off_for_ms = 9999; break;
			case 2: l.in_use = true; break;
			case 3: l.safe = false; break;
			case 4: l.online = 3; break;
			default: l.load = IBIG_PARK_LOAD + 1; break;
			}
			CHECK(ibig_park_step(&s, &l) == IBIG_KEEP && !s.parked, "condition %d missing: parked", which);
		}
	}
	/* all there: at the third look, not before */
	memset(&s, 0, sizeof(s));
	CHECK(park(&s, &now, 10) == IBIG_FIT_LOOKS, "parked at the wrong look");
	CHECK(s.parked, "not parked");
	/* a look of load in between starts the count again */
	memset(&s, 0, sizeof(s));
	l = quiet_look(now += 1000);
	(void)ibig_park_step(&s, &l);
	(void)ibig_park_step(&s, &l);
	l.load = 100;
	CHECK(ibig_park_step(&s, &l) == IBIG_KEEP, "busy look");
	l.load = 10;
	CHECK(ibig_park_step(&s, &l) == IBIG_KEEP && ibig_park_step(&s, &l) == IBIG_KEEP, "count not started again");
	CHECK(ibig_park_step(&s, &l) == IBIG_PARK, "third quiet look");
	/* gov_off_after_s is capped at an hour */
	memset(&s, 0, sizeof(s));
	l = quiet_look(now += 1000);
	l.after_s = UINT32_MAX;
	l.off_for_ms = 3600000;
	(void)ibig_park_step(&s, &l);
	(void)ibig_park_step(&s, &l);
	CHECK(ibig_park_step(&s, &l) == IBIG_PARK, "after capped");
}

static void
test_unpark(void)
{
	struct ibig_park s;
	struct ibig_look l;
	uint64_t now = 100000;

	/* each reason, at the very first look after it, whatever the dwell (0 ms after parking) */
	for (int which = 0; which < 4; which++) {
		memset(&s, 0, sizeof(s));
		CHECK(park(&s, &now, 10) != 0, "setup");
		l = quiet_look(now - 1000);     /* the same millisecond the cores were asked offline */
		switch (which) {
		case 0: l.screen_off = false; l.off_for_ms = 0; break;
		case 1: l.in_use = true; break;
		case 2: l.safe = false; break;
		default: l.enabled = 0; break;
		}
		CHECK(ibig_park_step(&s, &l) == IBIG_UNPARK && !s.parked, "reason %d: not back at the first look", which);
		CHECK(ibig_park_step(&s, &l) == IBIG_KEEP, "reason %d: asked twice", which);
	}
	/* load two cannot carry: the second look running, not the first; a look under it starts the count again */
	memset(&s, 0, sizeof(s));
	CHECK(park(&s, &now, 10) != 0, "setup");
	l = quiet_look(now += 1000);
	l.online = 2;
	l.load = IBIG_UNPARK_LOAD;
	CHECK(ibig_park_step(&s, &l) == IBIG_KEEP, "one busy look");
	l.load = IBIG_UNPARK_LOAD - 1;
	CHECK(ibig_park_step(&s, &l) == IBIG_KEEP, "under");
	l.load = 200;
	CHECK(ibig_park_step(&s, &l) == IBIG_KEEP, "count not started again");
	l.now_ms = now += 1000;
	CHECK(ibig_park_step(&s, &l) == IBIG_UNPARK, "two busy looks");
	/* and not parked again for 5 s, then again after three quiet looks */
	for (uint64_t t = 0; t < IBIG_REPARK_MS; t += 500) {
		l = quiet_look(now + t);
		CHECK(ibig_park_step(&s, &l) == IBIG_KEEP, "parked again %llu ms after coming back", (unsigned long long)t);
	}
	l = quiet_look(now + IBIG_REPARK_MS);
	CHECK(ibig_park_step(&s, &l) == IBIG_PARK, "not parked again after 5 s");
}

/*
 * The model: the governor looks every `window` ms; at `event_us` the screen comes on. With `kick` the display's change
 * wakes the governor's thread (a look at once); without, the next look is the next window's. The way back is then one
 * start per parked core. Returns microseconds from the event to four cores running, or UINT64_MAX if they never are.
 */
static uint64_t
wake_model(uint32_t window_ms, uint64_t event_us, bool kick)
{
	struct ibig_park s;
	struct ibig_look l;
	uint64_t t_us = 0, look_us;

	memset(&s, 0, sizeof(s));
	for (int i = 0; i < 20 && !s.parked; i++) {
		l = quiet_look(t_us / 1000);
		(void)ibig_park_step(&s, &l);
		t_us += (uint64_t)window_ms * 1000;
	}
	if (!s.parked) {
		return UINT64_MAX;
	}
	event_us += t_us;                               /* some time into the window after the one that parked */
	look_us = kick ? event_us : t_us + (uint64_t)window_ms * 1000 * ((event_us - t_us) / ((uint64_t)window_ms * 1000) + 1);
	for (int i = 0; i < 4; i++) {
		l = quiet_look(look_us / 1000);
		l.screen_off = false;
		l.off_for_ms = 0;
		if (ibig_park_step(&s, &l) == IBIG_UNPARK) {
			return look_us - event_us + (uint64_t)IBIG_PARKED_CORES * IBIG_GIVE_US;
		}
		look_us += (uint64_t)window_ms * 1000;
	}
	return UINT64_MAX;
}

static void
test_wake_latency(void)
{
	static const uint32_t windows[] = { 40, 200, 1000 };
	uint64_t worst_kick = 0, worst_wait = 0;

	CHECK(ibig_wake_us(0, IBIG_PARKED_CORES) == 600, "the bound with the thread woken: %llu us",
	    (unsigned long long)ibig_wake_us(0, IBIG_PARKED_CORES));
	for (unsigned w = 0; w < 3; w++) {
		for (int i = 0; i < 20000; i++) {
			uint64_t event_us = rnd() % (windows[w] * 3000u);
			uint64_t kick = wake_model(windows[w], event_us, true), wait = wake_model(windows[w], event_us, false);

			CHECK(kick <= ibig_wake_us(0, IBIG_PARKED_CORES), "window %u, woken: %llu us", windows[w],
			    (unsigned long long)kick);
			CHECK(wait <= ibig_wake_us(windows[w], IBIG_PARKED_CORES), "window %u, not woken: %llu us", windows[w],
			    (unsigned long long)wait);
			worst_kick = kick > worst_kick ? kick : worst_kick;
			worst_wait = wait > worst_wait ? wait : worst_wait;
		}
	}
	printf("wake latency (model, 60000 screen-on moments): thread woken at most %llu us; not woken at most %llu us\n",
	    (unsigned long long)worst_kick, (unsigned long long)worst_wait);
}

static void
test_walk(void)
{
	struct ibig_park s;
	uint64_t now = 0, off_since = 0;
	bool off = false;
	unsigned long parks = 0, unparks = 0;

	memset(&s, 0, sizeof(s));
	for (int i = 0; i < 200000; i++) {
		struct ibig_look l;
		enum ibig_act act;

		now += 40 + rnd() % 1000;
		if (rnd() % 50 == 0) {
			off = !off;
			off_since = now;
		}
		memset(&l, 0, sizeof(l));
		l.enabled = 1;
		l.screen_off = off;
		l.off_for_ms = off ? now - off_since : 0;
		l.after_s = 10;
		l.in_use = rnd() % 20 == 0;
		l.safe = rnd() % 100 != 0;
		l.online = s.parked ? 2 : 4;
		l.load = rnd() % 8 == 0 ? rnd() % 200 : rnd() % 40;
		l.now_ms = now;
		act = ibig_park_step(&s, &l);
		parks += act == IBIG_PARK;
		unparks += act == IBIG_UNPARK;
		CHECK(!s.parked || (l.screen_off && !l.in_use && l.safe), "walk: parked with the screen %s, in use %d, safe %d",
		    l.screen_off ? "off" : "on", l.in_use, l.safe);
		CHECK(act != IBIG_PARK || l.off_for_ms >= 10000, "walk: parked %llu ms after the screen went off",
		    (unsigned long long)l.off_for_ms);
	}
	CHECK(parks > 100 && unparks > 100 && parks - unparks <= 1, "walk: %lu parks, %lu returns", parks, unparks);
}

int
main(void)
{
	test_floor();
	test_park();
	test_unpark();
	test_wake_latency();
	test_walk();
	printf("idle-big: %lu checks, %lu failed\n", checks, failures);
	return failures != 0;
}
