/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's thermal governor (drivers/power/exynos/thermal/hakios.thermal_gov.h: the state machine the iOS 27 kernel's TMU
 * driver runs on every reading, whose caps its CPU governor and GPU driver apply) checked on this machine:
 *
 *   cc -O1 -Wall -Wextra tools/thermal_gov_test.c -o thermal_gov_test && ./thermal_gov_test
 * (tools/thermal-gov-test.sh does that under the sanitizers.)
 *
 * What is checked:
 *   - the defaults hold together, the caps only ever fall as the level rises and are levels of the S9's tables;
 *   - trip: a rise enters each level on the reading that reaches its trip, several at once on a jump;
 *   - hysteresis: a level holds down to its trip less 5 C, any time; it falls one level after 5 readings in a row under
 *     that, never two at once; a reading that wanders around a trip changes the level once, not each time;
 *   - release: from the top to nothing as it cools, one level each 5 readings;
 *   - a failing sensor: a reading or two missing changes nothing; three in a row put the level at the fail-safe (3) or
 *     keep it where it is if higher, never lower and never nothing; good readings again release it as usual;
 *   - absurd readings (under -20 C, over 125, a jump of more than 25 C a reading) are not believed, counted, and fail safe
 *     the same way; a real jump gets through on the second reading;
 *   - the TMU driver stopping: tgov_effective() gives the fail-safe after 5 s without a step; off gives nothing;
 *   - the battery: its trips, its 2 C hysteresis, never the top level, its odd readings left out;
 *   - the boot-arguments' lists: what reads, what does not, and that nothing is written on a failure;
 *   - a million random readings (good, missing, absurd, battery or not): the invariants above at every step;
 *   - the tuned defaults (8 C, 10 readings, a 30-reading hold, the release average): a level is kept its hold, a dip of a
 *     second does not release it, the entry is still on the first reading over a trip;
 *   - replay: phone 1's own readings (tools/thermal-traces/, the BIG and LITTLE zones' hotter, a reading a second, from the
 *     9-10 Dec console logs) through the first and the tuned parameters: the number of level changes, and that the tuned
 *     level is at every reading at least the first one's (no cap later, none lifted sooner).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/power/exynos/thermal/hakios.thermal_gov.h"

static int failures, checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* the mechanism tests below run on the first parameters (5 C, 5 readings, no hold, no average), whose numbers they spell
 * out; the tuned defaults have tests of their own (test_tuned, test_replay) */
static const struct tgov_cfg dflt = TGOV_CFG_FIRST;
static const struct tgov_cfg tuned = TGOV_CFG_TUNED_1210;
static const struct tgov_cfg now = TGOV_CFG_DEFAULT;      /* what the kernel runs (20 Dec) */

/* the S9's levels (exynos9810-starlte_eur_open_26.dts; the APM's table has the same) */
static const uint32_t big_levels[] = { 2886000, 2860000, 2704000, 2652000, 2496000, 2314000, 2106000, 2002000, 1924000,
	                               1794000, 1690000, 1586000, 1469000, 1261000, 1170000, 1066000, 962000, 858000, 741000,
	                               650000, 598000 };
static const uint32_t lit_levels[] = { 1950000, 1794000, 1690000, 1456000, 1248000, 1053000, 949000, 832000, 715000, 598000,
	                               455000 };
static const uint32_t gpu_levels[] = { 572000, 546000, 455000, 338000, 299000, 260000 };

static int
in_table(uint32_t khz, const uint32_t *t, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (t[i] == khz) {
			return 1;
		}
	}
	return 0;
}

static struct tgov_in
soc(int32_t mc)
{
	return (struct tgov_in){ .soc_mc = mc, .batt_dc = TGOV_NOT_READ_DC };
}

static struct tgov_in
both(int32_t mc, int32_t dc)
{
	return (struct tgov_in){ .soc_mc = mc, .batt_dc = dc };
}

/* n readings of the same */
static void
feed(struct tgov *g, struct tgov_in in, int n)
{
	for (int i = 0; i < n; i++) {
		(void)tgov_step(g, &dflt, in);
	}
}

static void
test_defaults(void)
{
	CHECK(tgov_cfg_ok(&dflt), "the defaults hold together");
	for (int k = 1; k < TGOV_LEVELS; k++) {
		const struct tgov_caps *a = &tgov_caps_of[k - 1], *b = &tgov_caps_of[k];

		CHECK(b->big_khz != 0, "level %d caps the M3s", k);
		CHECK(a->big_khz == 0 || b->big_khz <= a->big_khz, "M3 cap falls or holds at level %d", k);
		CHECK(a->lit_khz == 0 || (b->lit_khz != 0 && b->lit_khz <= a->lit_khz), "A55 cap falls or holds at level %d", k);
		CHECK(a->gpu_khz == 0 || (b->gpu_khz != 0 && b->gpu_khz <= a->gpu_khz), "GPU cap falls or holds at level %d", k);
		CHECK(in_table(b->big_khz, big_levels, sizeof(big_levels) / sizeof(big_levels[0])), "level %d M3 cap %u in the table", k,
		    b->big_khz);
		CHECK(b->big_khz >= 650000, "never under the M3s' min-freq");
		CHECK(b->lit_khz == 0 || in_table(b->lit_khz, lit_levels, sizeof(lit_levels) / sizeof(lit_levels[0])), "A55 cap in table");
		CHECK(b->gpu_khz == 0 || in_table(b->gpu_khz, gpu_levels, sizeof(gpu_levels) / sizeof(gpu_levels[0])), "GPU cap in table");
		CHECK(b->big_khz < 1794000, "level %d below today's ceiling", k);
		CHECK(b->m3_park == (k == TGOV_TOP), "parking only at the top level");
	}
	CHECK(tgov_caps_of[0].big_khz == 0 && tgov_caps_of[0].lit_khz == 0 && tgov_caps_of[0].gpu_khz == 0, "level 0 caps nothing");
	CHECK(dflt.soc_mc[TGOV_TOP] < 110000, "the top trip under the 110 C end of the run");
	CHECK(dflt.batt_dc[TGOV_TOP] == 0, "the battery never reaches the top level");

	struct tgov_cfg c = dflt;
	c.soc_mc[3] = c.soc_mc[2];
	CHECK(!tgov_cfg_ok(&c), "equal trips refused");
	c = dflt;
	c.soc_mc[5] = 110000;
	CHECK(!tgov_cfg_ok(&c), "a trip at 110 refused");
	c = dflt;
	c.soc_mc[1] = 40000;
	CHECK(!tgov_cfg_ok(&c), "a trip at 40 refused");
	c = dflt;
	c.batt_dc[5] = 500;
	CHECK(!tgov_cfg_ok(&c), "a battery trip into the top level refused");
	c = dflt;
	c.batt_dc[1] = c.batt_dc[2] = c.batt_dc[3] = c.batt_dc[4] = 0;
	CHECK(tgov_cfg_ok(&c), "no battery trips is fine");
	c = dflt;
	c.failsafe = 0;
	CHECK(!tgov_cfg_ok(&c), "a fail-safe of nothing refused");
	c = dflt;
	c.dwell = 0;
	CHECK(!tgov_cfg_ok(&c), "no dwell refused");
}

static void
test_trip(void)
{
	struct tgov g = TGOV_INIT;
	uint32_t expect = 0;

	feed(&g, soc(45000), 10);
	CHECK(g.level == 0 && g.cause == TGOV_NONE, "cool: nothing (level %u)", g.level);
	for (int32_t mc = 45000; mc <= 100000; mc += 500) {
		bool changed = tgov_step(&g, &dflt, soc(mc));

		for (uint32_t k = 1; k < TGOV_LEVELS; k++) {
			if (mc >= dflt.soc_mc[k]) {
				expect = k > expect ? k : expect;
			}
		}
		CHECK(g.level == expect, "rising at %d mC: level %u, expected %u", mc, g.level, expect);
		CHECK(changed == (mc % 5000 == 0 && mc >= 70000 && mc <= 95000 && mc != 90000), "a change said at %d mC exactly", mc);
		CHECK(g.level == 0 || g.cause == TGOV_SOC, "cause SoC");
	}
	CHECK(g.changes == 5, "five changes on the way up (%u)", g.changes);

	g = (struct tgov)TGOV_INIT;
	feed(&g, soc(65000), 3);
	CHECK(tgov_step(&g, &dflt, soc(86000)) && g.level == 4, "a 21 C jump: level 4 at once (%u)", g.level);
	g = (struct tgov)TGOV_INIT;
	CHECK(tgov_step(&g, &dflt, soc(96000)) && g.level == 5, "a first reading at 96 C: the top at once");
}

static void
test_hysteresis(void)
{
	struct tgov g = TGOV_INIT;

	feed(&g, soc(60000), 2);
	(void)tgov_step(&g, &dflt, soc(80000));
	CHECK(g.level == 3, "80 C: level 3");
	feed(&g, soc(75000), 200);
	CHECK(g.level == 3, "75 C (80 less 5) holds level 3 for good (%u)", g.level);
	feed(&g, soc(74900), 4);
	CHECK(g.level == 3, "four readings under: still 3");
	(void)tgov_step(&g, &dflt, soc(74900));
	CHECK(g.level == 2, "the fifth: level 2 (%u)", g.level);
	feed(&g, soc(74900), 100);
	CHECK(g.level == 2, "74.9 holds level 2 (70 less 5 is 65) (%u)", g.level);

	/* the dwell starts again when a reading is back over */
	g = (struct tgov)TGOV_INIT;
	(void)tgov_step(&g, &dflt, soc(80000));
	feed(&g, soc(74000), 4);
	(void)tgov_step(&g, &dflt, soc(75500));
	feed(&g, soc(74000), 4);
	CHECK(g.level == 3, "a reading back over the release point restarts the dwell (%u)", g.level);
	(void)tgov_step(&g, &dflt, soc(74000));
	CHECK(g.level == 2, "then five under: 2");

	/* wandering around a trip: one change */
	g = (struct tgov)TGOV_INIT;
	feed(&g, soc(60000), 2);
	for (int i = 0; i < 1000; i++) {
		(void)tgov_step(&g, &dflt, soc(i % 2 ? 69000 : 71000));
	}
	CHECK(g.changes == 1 && g.level == 1, "69/71 C alternating: one change (%u), level 1", g.changes);
	g = (struct tgov)TGOV_INIT;
	for (int i = 0; i < 1000; i++) {
		(void)tgov_step(&g, &dflt, soc(79000 + (i * 7919 % 3) * 1000));      /* 79, 80, 81 C */
	}
	CHECK(g.changes == 2 && g.level == 3, "79-81 C from cold: 2 then 3, and no more changes (%u), level 3", g.changes);
	/* noise of 5 C around 72: level 1 only, once */
	g = (struct tgov)TGOV_INIT;
	srand(7);
	for (int i = 0; i < 10000; i++) {
		(void)tgov_step(&g, &dflt, soc(72000 + rand() % 5001 - 2500));
	}
	CHECK(g.changes <= 3, "72 +- 2.5 C: %u changes", g.changes);
}

static void
test_release(void)
{
	struct tgov g = TGOV_INIT;
	uint32_t last;
	int steps = 0;

	(void)tgov_step(&g, &dflt, soc(97000));
	CHECK(g.level == 5, "the top");
	/* cooling fast (the jump allowance: by 20 C a reading) */
	(void)tgov_step(&g, &dflt, soc(77000));
	(void)tgov_step(&g, &dflt, soc(57000));
	CHECK(g.level == 5, "two readings: still the top (%u)", g.level);
	last = g.level;
	for (int i = 0; i < 100 && g.level != 0; i++) {
		(void)tgov_step(&g, &dflt, soc(40000));
		CHECK(g.level == last || g.level == last - 1, "one level at a time (%u after %u)", g.level, last);
		if (g.level != last) {
			steps++;
		}
		last = g.level;
	}
	CHECK(g.level == 0 && steps == 5 && g.cause == TGOV_NONE, "released to nothing in five steps (%u, %d)", g.level, steps);

	/* each level takes the dwell: 5 levels in 5 * 5 readings under the release point exactly (77 and 57 count) */
	g = (struct tgov)TGOV_INIT;
	(void)tgov_step(&g, &dflt, soc(97000));
	(void)tgov_step(&g, &dflt, soc(77000));
	(void)tgov_step(&g, &dflt, soc(57000));
	feed(&g, soc(40000), 22);
	CHECK(g.level == 1, "after 24 readings under: level 1 (%u)", g.level);
	feed(&g, soc(40000), 1);
	CHECK(g.level == 0, "after 25: nothing (%u)", g.level);
}

static void
test_failure(void)
{
	struct tgov g = TGOV_INIT;

	feed(&g, soc(50000), 5);
	feed(&g, soc(TGOV_NOT_READ_MC), 2);
	CHECK(g.level == 0, "two readings missing change nothing");
	CHECK(tgov_step(&g, &dflt, soc(TGOV_NOT_READ_MC)) && g.level == 3 && g.cause == TGOV_FAILSAFE,
	    "the third: the fail-safe (%u, %s)", g.level, tgov_cause_name(g.cause));
	feed(&g, soc(TGOV_NOT_READ_MC), 1000);
	CHECK(g.level == 3, "and it stays (%u)", g.level);
	feed(&g, soc(50000), 4);
	CHECK(g.level == 3, "good readings: the dwell first");
	feed(&g, soc(50000), 11);
	CHECK(g.level == 0, "then released level by level (%u)", g.level);

	/* never from no reading at all to nothing */
	g = (struct tgov)TGOV_INIT;
	feed(&g, soc(TGOV_NOT_READ_MC), 3);
	CHECK(g.level == 3, "a sensor that never reads: the fail-safe (%u)", g.level);

	/* failing while higher: held there, not lowered to the fail-safe */
	g = (struct tgov)TGOV_INIT;
	(void)tgov_step(&g, &dflt, soc(86000));
	feed(&g, soc(TGOV_NOT_READ_MC), 100);
	CHECK(g.level == 4, "failing at level 4: kept at 4 (%u)", g.level);
	(void)tgov_step(&g, &dflt, soc(96000));
	CHECK(g.level == 5, "the allowance has grown: 96 C believed after 100 missing (%u)", g.level);

	/* the stale rule */
	CHECK(tgov_effective(true, 0, 6000, &dflt) == 3, "no step for 6 s: the fail-safe");
	CHECK(tgov_effective(true, 4, 6000, &dflt) == 4, "no step for 6 s at 4: 4");
	CHECK(tgov_effective(true, 1, 4000, &dflt) == 1, "fresh: the level");
	CHECK(tgov_effective(false, 5, 60000, &dflt) == 0, "off: nothing");
	CHECK(tgov_effective(true, 0, UINT64_MAX, &dflt) == 3, "never stepped at all: the fail-safe");
}

static void
test_absurd(void)
{
	static const int32_t bad[] = { 200000, -100000, 126000, -21000, 160000, INT32_MAX, INT32_MIN };
	struct tgov g = TGOV_INIT;

	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		g = (struct tgov)TGOV_INIT;
		feed(&g, soc(50000), 3);
		(void)tgov_step(&g, &dflt, soc(bad[i]));
		CHECK(g.level == 0 && g.rejected == 1, "%d mC not believed (level %u, rejected %u)", bad[i], g.level, g.rejected);
		feed(&g, soc(bad[i]), 2);
		CHECK(g.level == 3 && g.cause == TGOV_FAILSAFE, "three of %d mC: the fail-safe, not the top (%u)", bad[i], g.level);
	}
	/* a spike up and down */
	g = (struct tgov)TGOV_INIT;
	feed(&g, soc(60000), 3);
	(void)tgov_step(&g, &dflt, soc(112000));
	CHECK(g.level == 0 && g.rejected == 1, "60 -> 112 C in a reading: not believed");
	(void)tgov_step(&g, &dflt, soc(61000));
	CHECK(g.level == 0, "back to 61: nothing happened");
	/* a real jump: believed the second time */
	(void)tgov_step(&g, &dflt, soc(100000));
	CHECK(g.level == 0, "61 -> 100 C: not yet");
	(void)tgov_step(&g, &dflt, soc(100000));
	CHECK(g.level == 5, "100 again: believed (%u)", g.level);
	/* a spike down while hot keeps the level */
	g = (struct tgov)TGOV_INIT;
	feed(&g, soc(90000), 2);
	feed(&g, soc(30000), 2);
	CHECK(g.level == 4, "90 -> 30 C twice: still 4 (%u)", g.level);
	/* the first reading of all is believed if in range */
	g = (struct tgov)TGOV_INIT;
	(void)tgov_step(&g, &dflt, soc(30000));
	CHECK(g.seen && g.rejected == 0 && g.level == 0, "a first reading of 30 C");
}

static void
test_battery(void)
{
	struct tgov g = TGOV_INIT;

	feed(&g, both(50000, 380), 3);
	CHECK(g.level == 0, "battery 38.0: nothing");
	CHECK(tgov_step(&g, &dflt, both(50000, 400)) && g.level == 1 && g.cause == TGOV_BATTERY, "40.0: level 1, battery");
	(void)tgov_step(&g, &dflt, both(50000, 465));
	CHECK(g.level == 4 && g.cause == TGOV_BATTERY, "46.5: level 4 (%u)", g.level);
	(void)tgov_step(&g, &dflt, both(50000, 700));
	CHECK(g.level == 4, "70.0: still 4, the battery never takes the top (%u)", g.level);
	feed(&g, both(50000, 440), 50);
	CHECK(g.level == 4, "44.0 holds 4 (46 less 2)");
	feed(&g, both(50000, 439), 5);
	CHECK(g.level == 3, "43.9 for 5: 3 (%u)", g.level);
	feed(&g, both(50000, 399), 30);
	CHECK(g.level == 1, "39.9 holds 1 (40 less 2 is 38) (%u)", g.level);
	feed(&g, both(50000, 379), 5);
	CHECK(g.level == 0, "37.9: released (%u)", g.level);
	/* odd battery readings are left out, not failed safe */
	g = (struct tgov)TGOV_INIT;
	feed(&g, both(50000, 950), 20);
	CHECK(g.level == 0 && g.rejected == 0, "95.0 C battery: ignored (%u)", g.level);
	feed(&g, both(50000, -300), 20);
	CHECK(g.level == 0, "-30.0 C battery: ignored");
	feed(&g, both(50000, TGOV_NOT_READ_DC), 20);
	CHECK(g.level == 0, "no battery: nothing");
	/* the battery gone while it held a level: released as it would be */
	g = (struct tgov)TGOV_INIT;
	(void)tgov_step(&g, &dflt, both(50000, 425));
	feed(&g, soc(50000), 10);
	CHECK(g.level == 0, "the battery reading gone: released (%u)", g.level);
	/* SoC and battery both: the higher */
	g = (struct tgov)TGOV_INIT;
	(void)tgov_step(&g, &dflt, both(81000, 410));
	CHECK(g.level == 3 && g.cause == TGOV_SOC, "81 C SoC, 41 C battery: 3, SoC");
	feed(&g, both(60000, 445), 5);
	CHECK(g.level == 3 && g.cause == TGOV_BATTERY, "60 C SoC, 44.5 battery: 3, battery (%u %s)", g.level, tgov_cause_name(g.cause));
	/* no battery trips */
	struct tgov_cfg c = dflt;
	c.batt_dc[1] = c.batt_dc[2] = c.batt_dc[3] = c.batt_dc[4] = 0;
	g = (struct tgov)TGOV_INIT;
	for (int i = 0; i < 10; i++) {
		(void)tgov_step(&g, &c, both(50000, 600));
	}
	CHECK(g.level == 0, "thermgov_batt=0: the battery plays no part");
}

static void
test_parse(void)
{
	int32_t t[TGOV_LEVELS] = { 0 };

	CHECK(tgov_parse_trips("70,75,80,85,95", t, 5, 1000, false) && t[1] == 70000 && t[5] == 95000, "the defaults read");
	CHECK(tgov_parse_trips("40.5,42,44,46", t, 4, 10, true) && t[1] == 405 && t[2] == 420 && t[4] == 460, "tenths read");
	CHECK(tgov_parse_trips("66,72,78.5,84,92", t, 5, 1000, false) && t[3] == 78500, "a tenth in millidegrees");
	CHECK(tgov_parse_trips("0", t, 4, 10, true) && t[1] == 0 && t[4] == 0, "0: none");
	t[1] = 1234;
	static const char *const bad[] = { "", "70,75,80,85", "70,75,80,85,95,100", "70,,75,80,85", "70,75,80,85,95,", ",70,75,80,85",
		                           "a", "70 ,75,80,85,95", "70,75,80,85,9x", "99999,1,2,3,4", "70.,75,80,85,95", "70.55,75,80,85,95",
		                           "-70,75,80,85,95", "0" };
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!tgov_parse_trips(bad[i], t, 5, 1000, false), "\"%s\" refused", bad[i]);
	}
	CHECK(t[1] == 1234, "nothing written on a refusal");
	CHECK(!tgov_parse_trips(NULL, t, 5, 1000, false), "NULL refused");
	CHECK(!tgov_parse_trips("1,2,3,4,5,6", t, 6, 1000, false), "too many levels refused");
}

static uint32_t rng = 12345;

static uint32_t
rnd(uint32_t n)
{
	rng = rng * 1103515245u + 12345u;
	return (rng >> 8) % n;
}

static void
test_random(void)
{
	struct tgov g = TGOV_INIT;
	int32_t t = 50000;
	uint32_t down_run = 0;

	for (long i = 0; i < 1000000; i++) {
		struct tgov_in in;
		struct tgov before = g;
		uint32_t r = rnd(100);
		bool changed;

		if (rnd(3000) == 0) {
			t = 30000 + (int32_t)rnd(80000);
		}
		t += (int32_t)rnd(2001) - 1000;
		t = t < 20000 ? 20000 : t > 120000 ? 120000 : t;
		in.soc_mc = r < 3 ? TGOV_NOT_READ_MC : r < 4 ? (int32_t)rnd(400000) - 200000 : t;
		in.batt_dc = rnd(2) ? TGOV_NOT_READ_DC : 250 + (int32_t)rnd(300);
		changed = tgov_step(&g, &dflt, in);
		CHECK(g.level <= TGOV_TOP, "level in range");
		CHECK(changed == (g.level != before.level), "a change said exactly when it happens");
		CHECK(g.level + 1 >= before.level, "never two levels down at once (%u -> %u)", before.level, g.level);
		if (g.level < before.level) {
			CHECK(down_run + 1 >= dflt.dwell, "a fall only after the dwell (%u)", down_run);
		}
		down_run = g.level < before.level || g.level > before.level ? 0 : down_run + 1;
		if (g.missed >= dflt.fail_reads) {
			CHECK(g.level >= dflt.failsafe, "failing: at least the fail-safe (%u)", g.level);
		}
		if (g.missed == 0) {
			for (uint32_t k = 1; k < TGOV_LEVELS; k++) {
				if (in.soc_mc >= dflt.soc_mc[k]) {
					CHECK(g.level >= k, "a reading used at %d: at least level %u (%u)", in.soc_mc, k, g.level);
				}
			}
		}
		CHECK(g.level == 0 || g.cause != TGOV_NONE, "a level has a cause");
		CHECK(g.level != 0 || g.cause == TGOV_NONE, "no level, no cause");
		if (failures > 40) {
			break;
		}
	}
}

static void
test_tuned(void)
{
	struct tgov g = TGOV_INIT;
	struct tgov_cfg c = tuned;

	CHECK(tgov_cfg_ok(&tuned), "the tuned defaults hold together");
	c.filter = 5;
	CHECK(!tgov_cfg_ok(&c), "an average over 2^5 refused");
	c = tuned;
	c.hold = 601;
	CHECK(!tgov_cfg_ok(&c), "a hold of 601 readings refused");

	/* the entry is not filtered: 50 C then one reading at 70 C is level 1 at once */
	for (int i = 0; i < 20; i++) {
		(void)tgov_step(&g, &tuned, soc(50000));
	}
	CHECK(tgov_step(&g, &tuned, soc(70000)) && g.level == 1, "70 C after 50: level 1 on that reading (%u)", g.level);
	/* the hold: 30 readings at 40 C do not release it (the 31st may start the dwell) */
	for (int i = 0; i < 30; i++) {
		(void)tgov_step(&g, &tuned, soc(40000));
	}
	CHECK(g.level == 1, "held its 30 readings at 40 C (%u)", g.level);
	for (int i = 0; i < 10; i++) {
		(void)tgov_step(&g, &tuned, soc(40000));
	}
	CHECK(g.level == 0, "then the dwell of 10: released (%u)", g.level);

	/* bursts: 6 s at 71 C, 6 s at 58 C, for a long time: one change (the average stays over 62 C) */
	g = (struct tgov)TGOV_INIT;
	for (int i = 0; i < 3000; i++) {
		(void)tgov_step(&g, &tuned, soc(i % 12 < 6 ? 71000 : 58000));
	}
	CHECK(g.changes == 1 && g.level == 1, "71/58 C bursts of 6 s: one change (%u), level 1 (%u)", g.changes, g.level);
	/* the first parameters change on each burst there */
	g = (struct tgov)TGOV_INIT;
	for (int i = 0; i < 3000; i++) {
		(void)tgov_step(&g, &dflt, soc(i % 12 < 6 ? 71000 : 58000));
	}
	CHECK(g.changes > 100, "the first parameters: %u changes on the same", g.changes);

	/* a rise during the hold still goes up at once */
	g = (struct tgov)TGOV_INIT;
	(void)tgov_step(&g, &tuned, soc(70000));
	(void)tgov_step(&g, &tuned, soc(80000));
	CHECK(g.level == 3, "a rise within the hold: level 3 at once (%u)", g.level);
	/* the fail-safe is not delayed by the hold */
	for (int i = 0; i < 3; i++) {
		(void)tgov_step(&g, &tuned, soc(TGOV_NOT_READ_MC));
	}
	CHECK(g.level >= 3 && g.cause == TGOV_FAILSAFE, "three missing: the fail-safe (%u)", g.level);
}

/*
 * The 20 Dec trips (TGOV_CFG_DEFAULT), on phone 1's readings of 20 Dec 19:32Z: a battery at 40.9-44.0 C and a SoC at
 * 52-75.4 C cap nothing now (the 10 Dec trips gave levels 1, 2 and 3 there: 1586, 1261 and 962 MHz), Samsung's control
 * point is level 2, the level comes back when the SoC has cooled, and the battery still caps from 44.0 C.
 */
static void
test_now(void)
{
	static const struct { int32_t mc, dc; int n; } phone1[] = {
		{ 52100, 409, 20 }, { 58700, 412, 36 }, { 73700, 414, 14 }, { 75400, 416, 1 }, { 66200, 418, 60 },
		{ 70900, 427, 400 }, { 70900, 439, 300 },
	};
	struct tgov g = TGOV_INIT, old = TGOV_INIT;
	uint32_t top_old = 0;

	CHECK(tgov_cfg_ok(&now), "the 20 Dec defaults hold together");
	for (size_t i = 0; i < sizeof(phone1) / sizeof(phone1[0]); i++) {
		for (int k = 0; k < phone1[i].n; k++) {
			(void)tgov_step(&g, &now, both(phone1[i].mc, phone1[i].dc));
			(void)tgov_step(&old, &tuned, both(phone1[i].mc, phone1[i].dc));
			top_old = old.level > top_old ? old.level : top_old;
			CHECK(g.level == 0, "phone 1's boot: no cap at SoC %d mC, battery %d dC (level %u)", phone1[i].mc, phone1[i].dc,
			    g.level);
		}
	}
	(void)tgov_step(&old, &tuned, both(70900, 440));
	CHECK(old.level == 3 && top_old == 2, "the 10 Dec trips on the same: level 2, then 3 at 44.0 C (%u, %u)", top_old, old.level);
	CHECK(g.changes == 0, "phone 1's boot: no change at all (%u)", g.changes);

	/* the SoC: 77.9 nothing, 78 level 1, 83 (Samsung's control point) level 2, 88 level 3, 92 level 4, 95 level 5 */
	g = (struct tgov)TGOV_INIT;
	for (int i = 0; i < 100; i++) {
		(void)tgov_step(&g, &now, soc(77900));
	}
	CHECK(g.level == 0, "77.9 C for 100 s: no cap (%u)", g.level);
	CHECK(tgov_step(&g, &now, soc(78000)) && g.level == 1 && tgov_caps_of[g.level].big_khz == 1586000, "78 C: level 1");
	CHECK(tgov_step(&g, &now, soc(83000)) && g.level == 2 && tgov_caps_of[g.level].big_khz == 1261000, "83 C: level 2");
	CHECK(tgov_step(&g, &now, soc(88000)) && g.level == 3 && tgov_caps_of[g.level].gpu_khz == 455000, "88 C: level 3");
	CHECK(tgov_step(&g, &now, soc(92000)) && g.level == 4 && tgov_caps_of[g.level].big_khz == 650000, "92 C: level 4");
	CHECK(tgov_step(&g, &now, soc(95000)) && g.level == 5, "95 C: level 5");
	/* it comes back: a level each 10 readings once the hold is over and the average is under the trip less 8 C */
	for (int i = 0; i < 200 && g.level != 0; i++) {
		(void)tgov_step(&g, &now, soc(66000));
	}
	CHECK(g.level == 0, "200 s at 66 C: back to no cap (%u)", g.level);
	/* held at Samsung's control point: 1261 MHz stays while the SoC is at 76 C or more */
	g = (struct tgov)TGOV_INIT;
	(void)tgov_step(&g, &now, soc(83500));
	for (int i = 0; i < 300; i++) {
		(void)tgov_step(&g, &now, soc(76000));
	}
	CHECK(g.level == 2, "83.5 C, then 300 s at 76 C: level 2 stays (%u)", g.level);
	for (int i = 0; i < 60; i++) {
		(void)tgov_step(&g, &now, soc(72000));
	}
	CHECK(g.level == 1, "then 60 s at 72 C: level 1, which 72 C holds (%u)", g.level);

	/* the battery: 43.9 nothing, 44.0 level 1, 46.0 level 2, 48.0 level 3, 50.0 level 4; back under 42.0 */
	g = (struct tgov)TGOV_INIT;
	for (int i = 0; i < 100; i++) {
		(void)tgov_step(&g, &now, both(50000, 439));
	}
	CHECK(g.level == 0, "a battery at 43.9 C: no cap (%u)", g.level);
	CHECK(tgov_step(&g, &now, both(50000, 440)) && g.level == 1 && g.cause == TGOV_BATTERY, "44.0 C: level 1, the battery");
	CHECK(tgov_step(&g, &now, both(50000, 460)) && g.level == 2, "46.0 C: level 2");
	CHECK(tgov_step(&g, &now, both(50000, 480)) && g.level == 3, "48.0 C: level 3");
	CHECK(tgov_step(&g, &now, both(50000, 500)) && g.level == 4, "50.0 C: level 4");
	for (int i = 0; i < 300; i++) {
		(void)tgov_step(&g, &now, both(50000, 425));
	}
	CHECK(g.level == 1, "300 s at 42.5 C: level 1 still (its release is under 42.0) (%u)", g.level);
	for (int i = 0; i < 60; i++) {
		(void)tgov_step(&g, &now, both(50000, 415));
	}
	CHECK(g.level == 0, "then 41.5 C: no cap (%u)", g.level);
	/* the fail-safe is as it was: three readings missing, level 3 */
	g = (struct tgov)TGOV_INIT;
	for (int i = 0; i < 3; i++) {
		(void)tgov_step(&g, &now, soc(TGOV_NOT_READ_MC));
	}
	CHECK(g.level == 3 && g.cause == TGOV_FAILSAFE, "no SoC temperature: the fail-safe level 3 as before (%u)", g.level);
}

/* one phone trace: n readings (mC), one a line */
static int
read_trace(const char *name, int32_t *out, int max)
{
	char path[256];
	FILE *f;
	int n = 0;
	long v;

	snprintf(path, sizeof(path), "tools/thermal-traces/%s.trace", name);
	f = fopen(path, "r");
	if (f == NULL) {
		return -1;
	}
	while (n < max && fscanf(f, "%ld", &v) == 1) {
		out[n++] = (int32_t)v;
	}
	fclose(f);
	return n;
}

static void
test_replay(void)
{
	static const struct {
		const char *name, *what;
		int32_t trips[TGOV_LEVELS];
		uint32_t first_changes, tuned_most;
	} runs[] = {
		/* T1: thermgov=1, the default trips; 23 minutes with an 8-minute UI load. The kernel logged 20 level lines over the
		 * same; the replay of the CPU zones alone gives 28 (the kernel also saw the G3D and ISP zones, which held level 1
		 * from 23:46:36; before that the replay gives the kernel's 17 changes to the second) */
		{ "T1-1209-2336", "T1 (70,75,80,85,95)", { 0, 70000, 75000, 80000, 85000, 95000 }, 28, 4 },
		{ "T2-1210-0001", "T2 (60,65,70,75,95)", { 0, 60000, 65000, 70000, 75000, 95000 }, 35, 12 },
		/* log-only boots (thermgov=2: what the levels would have been; no cap acted on these readings) */
		{ "M1P-1209-2210", "M1P (log only)", { 0, 70000, 75000, 80000, 85000, 95000 }, 20, 15 },
		{ "CM-1210-0040", "CM (log only, camera through Metal)", { 0, 70000, 75000, 80000, 85000, 95000 }, 11, 9 },
	};
	static int32_t t[4000];

	for (size_t r = 0; r < sizeof(runs) / sizeof(runs[0]); r++) {
		struct tgov_cfg a = dflt, b = tuned;
		struct tgov ga = TGOV_INIT, gb = TGOV_INIT;
		int n = read_trace(runs[r].name, t, 4000), below = 0, at_a = 0, at_b = 0;
		int32_t peak = 0;
		uint32_t top_a = 0, top_b = 0;

		CHECK(n > 200, "%s: the trace reads (%d readings)", runs[r].name, n);
		if (n <= 0) {
			continue;
		}
		memcpy(a.soc_mc, runs[r].trips, sizeof(a.soc_mc));
		memcpy(b.soc_mc, runs[r].trips, sizeof(b.soc_mc));
		for (int i = 0; i < n; i++) {
			(void)tgov_step(&ga, &a, soc(t[i]));
			(void)tgov_step(&gb, &b, soc(t[i]));
			below += gb.level < ga.level;
			at_a += ga.level != 0;
			at_b += gb.level != 0;
			top_a = ga.level > top_a ? ga.level : top_a;
			top_b = gb.level > top_b ? gb.level : top_b;
			peak = t[i] > peak ? t[i] : peak;
		}
		printf("replay %-40s %4d s, peak %.1f C: first %2u changes (%.1f per 23 min), top level %u, %4d s capped | tuned %2u "
		    "changes (%.1f per 23 min), top level %u, %4d s capped\n", runs[r].what, n, peak / 1000.0, ga.changes,
		    ga.changes * 1380.0 / n, top_a, at_a, gb.changes, gb.changes * 1380.0 / n, top_b, at_b);
		CHECK(ga.changes == runs[r].first_changes, "%s: the first parameters give %u changes (expected %u)", runs[r].name,
		    ga.changes, runs[r].first_changes);
		CHECK(gb.changes <= runs[r].tuned_most, "%s: tuned, %u changes (at most %u)", runs[r].name, gb.changes,
		    runs[r].tuned_most);
		CHECK(below == 0, "%s: the tuned level never under the first one's (%d readings under)", runs[r].name, below);
		CHECK(top_a == top_b, "%s: the same top level (%u, %u)", runs[r].name, top_a, top_b);
	}
}

/*
 * Nothing the Galaxy S9 does changed when its steps moved to drivers/power/thermal's shared headers (hakios.thermal_ladder.h,
 * hakios.thermal_reading.h): a hash of everything tgov_step() says and keeps, over 300,000 readings a parameter set (slow
 * climbs and falls, jumps, missing and absurd readings, the battery there or not). The three numbers are what the header gave
 * on 22 December 2026, before the move (commit 1738d7cd).
 */
static uint32_t
hash_of_a_run(const struct tgov_cfg *cfg)
{
	struct tgov g = TGOV_INIT;
	uint32_t h = 2166136261u;
	int32_t mc = 40000, dc = 300;

	rng = 20261222;
	for (int i = 0; i < 300000; i++) {
		uint32_t kind = rnd(100);
		struct tgov_in in;

		mc += (int32_t)rnd(6001) - 3000 + (mc < 45000 ? 400 : mc > 100000 ? -400 : 0);
		dc += (int32_t)rnd(7) - 3 + (dc < 250 ? 1 : dc > 520 ? -1 : 0);
		in = (struct tgov_in){ kind < 3 || (i / 500) % 40 == 7 ? TGOV_NOT_READ_MC : kind < 5 ? (int32_t)rnd(400000) - 100000 : mc,
			(i / 3000) % 3 == 1 ? TGOV_NOT_READ_DC : kind == 50 ? 2000 : dc };
		const bool changed = tgov_step(&g, cfg, in);
		const uint32_t say[] = { changed, g.level, (uint32_t)g.cause, g.below, g.since, (uint32_t)g.avg_mc, g.missed, g.seen,
			(uint32_t)g.last_mc, (uint32_t)g.batt_dc, g.rejected, g.changes };

		for (size_t k = 0; k < sizeof(say) / sizeof(say[0]); k++) {
			h = (h ^ say[k]) * 16777619u;
		}
	}
	printf("300000 readings: hash %08x, %u level changes, %u not believed\n", h, g.changes, g.rejected);
	return h;
}

static void
test_as_before(void)
{
	CHECK(hash_of_a_run(&now) == 0x4842eedbu, "today's parameters: every step as before the move");
	CHECK(hash_of_a_run(&tuned) == 0xc8c48867u, "the 10 Dec ones");
	CHECK(hash_of_a_run(&dflt) == 0x4c0de893u, "the first ones");
}

int
main(void)
{
	test_defaults();
	test_trip();
	test_hysteresis();
	test_release();
	test_failure();
	test_absurd();
	test_battery();
	test_parse();
	test_random();
	test_tuned();
	test_now();
	test_replay();
	test_as_before();
	printf("thermal_gov_test: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
