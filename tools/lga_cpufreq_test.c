// SPDX-License-Identifier: MIT-0
/*
 * The plain C of the Pixel 10's CPU speeds on a computer (tools/lga-cpufreq-test.sh, under the sanitizers):
 * hakios.lga_speed_table.h (which table is believed, which level is which speed) and hakios.lga_speed_ceiling.h (how fast it may go
 * at a temperature), hakios.lga_speed_battery.h (with which battery at full speed). tools/lga_cpufreq_driver_test.c runs the driver over them on a made-up phone.
 */
#include <stdio.h>
#include "hakios.lga_speed_battery.h"
#include "hakios.lga_speed_ceiling.h"
#include "hakios.lga_speed_table.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { if (failed++ < 40) printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
IS(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

static struct cpm_speed_table
table(void)
{
	struct cpm_speed_table t = { .name = "cpu0", .found = true, .steps = 6 };
	static const uint16_t mhz[] = { 2246, 1996, 1632, 1190, 1036, 422 };

	for (int i = 0; i < 6; i++) {
		t.step[i] = (struct cpm_speed_step){ mhz[i], 700, i != 1 };
	}
	return t;
}

static void
table_tests(void)
{
	struct cpm_speed_table t = table();
	struct lga_speeds s;

	CHECK(lga_speeds_from(&t, &s) == NULL && s.n == 5, "a table with a step fused off");
	CHECK(s.khz[0] == 2246000 && s.level[0] == 0 && s.khz[1] == 1632000 && s.level[1] == 2 && s.khz[4] == 422000 && s.level[4] == 5,
	    "the levels are the places in the chip's table, not in ours");
	CHECK(lga_speeds_place(&s, 2) == 1 && lga_speeds_place(&s, 5) == 4 && lga_speeds_place(&s, 0) == 0, "a register's level found again");
	CHECK(lga_speeds_place(&s, 1) == 5 && lga_speeds_place(&s, 6) == 5 && lga_speeds_place(&s, 0x100) == 5 && lga_speeds_place(&s, 0xffffffffu) == 5,
	    "a level that is off, past the end, or no level");
	CHECK(lga_speeds_at_most(&s, 1632000) == 1 && lga_speeds_at_most(&s, 1631999) == 2 && lga_speeds_at_most(&s, 9999999) == 0 &&
	    lga_speeds_at_most(&s, 1) == 4, "the fastest not over a speed");
	CHECK(lga_speeds_at_least(&s, 1632000) == 1 && lga_speeds_at_least(&s, 1632001) == 0 && lga_speeds_at_least(&s, 0) == 4 &&
	    lga_speeds_at_least(&s, 9999999) == 0, "the slowest not under one");

	t.found = false;
	CHECK(IS(lga_speeds_from(&t, &s), "the CPM has no clock domain of that name") && s.n == 0, "not there");
	t = table();
	t.step[2].mhz = 2246;
	CHECK(IS(lga_speeds_from(&t, &s), "its steps are not in order, the fastest first"), "two alike");
	t = table();
	t.step[2].mhz = 2300;
	CHECK(IS(lga_speeds_from(&t, &s), "its steps are not in order, the fastest first"), "one out of order");
	t = table();
	t.step[1].mhz = 9;
	CHECK(lga_speeds_from(&t, &s) == NULL && s.n == 5, "what a step that is off says is not looked at");
	t.step[5].mhz = 99;
	CHECK(IS(lga_speeds_from(&t, &s), "a step of it is no CPU's speed"), "too slow to be one");
	t = table();
	t.step[0].mhz = 4501;
	CHECK(IS(lga_speeds_from(&t, &s), "a step of it is no CPU's speed"), "too fast");
	t = table();
	for (int i = 1; i < 6; i++) {
		t.step[i].usable = false;
	}
	CHECK(IS(lga_speeds_from(&t, &s), "it has no two usable steps"), "one step is no table");
}

static void
cluster_tests(void)
{
	static const uint8_t of[] = { 0, 0, 1, 1, 1, 2, 2, 3, 4, 4 };

	for (uint32_t core = 0; core < 10; core++) {
		CHECK(lga_speed_cluster_of(core) == of[core], "which domain a core is in, by hand from the device tree");
	}
	for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
		const struct lga_speed_cluster *cl = &lga_speed_cluster[c];

		CHECK(cl->floor_khz < cl->safe_khz && cl->safe_khz < cl->normal_khz && cl->normal_khz < cl->most_khz, "a cluster's limits in order");
	}
	/* the stock device tree's numbers as they are in it, and Android's highest */
	CHECK(lga_speed_cluster[0].floor_khz == 0x67070 && lga_speed_cluster[1].floor_khz == 0x79d38 && lga_speed_cluster[2].floor_khz == 0x79d38 &&
	    lga_speed_cluster[3].floor_khz == 0x95e70, "soft_min_freq");
	CHECK(lga_speed_cluster[0].normal_khz == 0x18e700 && lga_speed_cluster[1].normal_khz == 0x1b3ca8 && lga_speed_cluster[2].normal_khz == 0x1b3ca8 &&
	    lga_speed_cluster[3].normal_khz == 0x1fa1a8, "soft_max_freq");
	CHECK(lga_speed_cluster[0].most_khz == 2246000 && lga_speed_cluster[1].most_khz == 3052000 && lga_speed_cluster[2].most_khz == 3052000 &&
	    lga_speed_cluster[3].most_khz == 3782000, "the powerhint's normal limits");
}

/* one window */
static struct lga_speed_heat h;
static struct lga_speed_ceiling c;
static struct lga_speeds s;

static uint32_t
window(int reads, int mc, int pressure)
{
	h.reads += reads;
	h.max_mc = mc;
	h.pressure = pressure;
	lga_speed_ceiling_look(&c, &h, 40);
	return s.khz[lga_speed_ceiling_of(&c, 0, &s, 2246000, mc)] / 1000;
}

static void
anew(void)
{
	struct cpm_speed_table t = { .found = true, .steps = 20 };

	for (int i = 0; i < 20; i++) {          /* 2300, 2200 ... 400 */
		t.step[i] = (struct cpm_speed_step){ (uint16_t)(2300 - 100 * i), 0, true };
	}
	CHECK(lga_speeds_from(&t, &s) == NULL, "a table to rise and fall in");
	c = (struct lga_speed_ceiling){ 0 };
	h = (struct lga_speed_heat){ .known = true, .reads = 7, .caps = 3 };
	lga_speed_ceiling_begin(&c, 0, &s, 2246000);
	CHECK(s.khz[c.place[0]] == 1200000, "it begins at the safe speed");
}

static void
ceiling_tests(void)
{
	uint32_t was, now;

	/* by hand: between 60 and 80 C from 2246 to 422 MHz, 91.2 a degree */
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 2246000, LGA_SPEED_COOL, 60000) == 2246000, "up to 60 C the limit");
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 2246000, LGA_SPEED_WARM, 61000) == 2154800, "61 C");
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 2246000, LGA_SPEED_WARM, 70000) == 1334000, "70 C");
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 2246000, LGA_SPEED_HOT, 80000) == 422000, "80 C: the floor");
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 2246000, LGA_SPEED_PRESSED, 40000) == 1200000, "pressed while cool: the safe speed");
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 2246000, LGA_SPEED_PRESSED, 75000) == 878000, "pressed and warm: the lower of the two");
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 1000000, LGA_SPEED_BLIND, 0) == 1000000, "a limit under the safe speed holds");
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 2246000, LGA_SPEED_BLIND, 0) == 1200000, "blind: the safe speed");
	CHECK(lga_speed_for_heat(&lga_speed_cluster[0], 422000, LGA_SPEED_WARM, 70000) == 422000, "a limit at the floor");

	anew();
	CHECK(window(0, 40000, 0) == 1200 && c.why == LGA_SPEED_BLIND, "the first look: a reading of unknown age");
	CHECK(window(0, 40000, 0) == 1200 && c.why == LGA_SPEED_BLIND, "still the same one");
	CHECK(window(1, 40000, 0) == 1300 && c.why == LGA_SPEED_COOL, "a new one: a step up");
	CHECK(window(0, 40000, 0) == 1300, "no second step for the same reading");
	was = 1300;
	for (int i = 0; i < 12; i++) {
		now = window(1, 40000, 0);
		CHECK(now == was || now == was + 100, "a step at a time");
		was = now;
	}
	CHECK(was == 2200, "and to the limit, never over it");
	CHECK(window(1, 70000, 0) == 1300 && c.why == LGA_SPEED_WARM, "70 C: down at once");
	CHECK(window(1, 85000, 0) == 400 && c.why == LGA_SPEED_HOT, "85 C: the slowest at once");
	/* the sensor stops with the chip hot, then with it warm: nothing rises */
	for (int i = 0; i < 100; i++) {
		CHECK(window(0, 85000, 0) == 400, "a hot reading that stays");
	}
	CHECK(window(1, 75000, 0) == 500, "cooler: a step");
	for (int i = 0; i < 100; i++) {
		CHECK(window(0, 40000, 0) == 500, "no new reading: it stays where it is");
	}
	CHECK(c.why == LGA_SPEED_BLIND, "and is blind");

	/* a quarter of a second between two readings is no silence, half a second is */
	anew();
	window(0, 40000, 0);
	for (int i = 0; i < 20; i++) {
		window(1, 40000, 0);
	}
	for (int i = 0; i < 12; i++) {
		CHECK(window(0, 40000, 0) == 2200, "12 windows are 480 ms");
	}
	CHECK(window(0, 40000, 0) == 1200 && c.why == LGA_SPEED_BLIND, "the 13th is over half a second: the safe speed");

	/* a round in which no sensor answered: a new reading that is none */
	anew();
	window(0, 40000, 0);
	for (int i = 0; i < 20; i++) {
		window(1, 40000, 0);
	}
	CHECK(window(1, -273000, 0) == 1200 && c.why == LGA_SPEED_BLIND, "none read");
	CHECK(window(1, -273000, 0) == 1200, "and no step up for it");
	CHECK(window(1, -273000, 2) == 400 && c.why == LGA_SPEED_HOT, "a sensor lost: the thermal driver says 2");
	CHECK(window(1, 0, 0) == 500 && c.why == LGA_SPEED_COOL, "0 C is a temperature");

	/* the pressure */
	anew();
	window(0, 40000, 0);
	for (int i = 0; i < 20; i++) {
		window(1, 40000, 0);
	}
	CHECK(window(0, 40000, 1) == 1200 && c.why == LGA_SPEED_PRESSED, "pressure 1, from the battery: the safe speed");
	CHECK(window(0, 40000, 2) == 400, "2: the floor");
	CHECK(window(1, 40000, 3) == 400, "3: the same");
	CHECK(window(1, 40000, 1) == 500, "back at 1");
	for (int i = 0; i < 20; i++) {
		window(1, 40000, 1);
	}
	CHECK(window(1, 40000, 1) == 1200, "to the safe speed and no further");

	/* no driver at all */
	h.known = false;
	CHECK(window(1, 40000, 0) == 1200 && c.why == LGA_SPEED_BLIND, "no driver: the safe speed");
	h.known = true;

	/* the CPM lowers a clock: a second without a rise, which begins again with the next */
	window(1, 40000, 0);
	was = window(1, 40000, 0);
	h.caps++;
	for (int i = 0; i < 25; i++) {
		CHECK(window(1, 40000, 0) == was, "nothing rises for a second");
	}
	CHECK(window(1, 40000, 0) == was + 100, "then it does");
	h.caps++;
	CHECK(window(1, 70000, 0) == 1300 && window(1, 80000, 0) == 400, "it falls all the same");

	/* somebody else wrote a slower level */
	anew();
	window(0, 40000, 0);
	window(1, 40000, 0);
	lga_speed_ceiling_lowered(&c, 0, 15);
	CHECK(s.khz[c.place[0]] == 800000 && s.khz[lga_speed_ceiling_of(&c, 0, &s, 2246000, 40000)] == 800000, "his is the ceiling");
	lga_speed_ceiling_lowered(&c, 0, 3);
	CHECK(s.khz[c.place[0]] == 800000, "a faster one is not");
	for (int i = 0; i < 24; i++) {
		CHECK(window(1, 40000, 0) == 800, "for a second");
	}
	CHECK(window(1, 40000, 0) == 900, "then a step up");
}

/* why, after so many seconds of one report; a drawn current is less than 0 */
static enum lga_speed_battery_why
report(struct lga_speed_battery *b, unsigned seconds, unsigned percent, unsigned mv, int ma, int centi)
{
	const struct lga_speed_charge is = { true, percent, mv, ma, centi };

	for (unsigned i = 0; i < seconds; i++) {
		lga_speed_battery_look(b, &is, 1000);
	}
	return b->why;
}

static struct lga_speed_battery
good_one(void)
{
	struct lga_speed_battery b = { 0 };

	CHECK(report(&b, 60, 80, 4100, -500, 2500) == LGA_SPEED_ENOUGH, "a good battery for a minute");
	return b;
}

static void
battery_tests(void)
{
	const struct lga_speed_charge nothing = { false, 100, 4400, 0, 2500 };
	struct lga_speed_battery b = { 0 };

	CHECK(b.why == LGA_SPEED_NO_GAUGE, "before any report: not enough");
	lga_speed_battery_look(&b, &nothing, 1000);
	CHECK(b.why == LGA_SPEED_NO_GAUGE, "no answer is not enough, whatever else is in it");
	CHECK(report(&b, 59, 50, 3800, -5199, 1000) == LGA_SPEED_NOT_YET, "just good enough, 59 s");
	CHECK(report(&b, 1, 50, 3800, -5199, 1000) == LGA_SPEED_ENOUGH, "a minute");
	/* the edges to get it, each alone */
	static const struct { unsigned percent, mv; int ma, centi; enum lga_speed_battery_why why; } bad[] = {
		{ 49, 4100, 0, 2500, LGA_SPEED_LOW }, { 90, 3799, 0, 2500, LGA_SPEED_SAGS }, { 90, 4100, 0, 999, LGA_SPEED_COLD },
		{ 90, 4100, -5200, 2500, LGA_SPEED_DRAWN }, { 90, 4100, 0, -1500, LGA_SPEED_COLD },
	};
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		b = (struct lga_speed_battery){ 0 };
		CHECK(report(&b, 200, bad[i].percent, bad[i].mv, bad[i].ma, bad[i].centi) == bad[i].why, "not good enough, however long");
		CHECK(report(&b, 59, 90, 4100, 0, 2500) == LGA_SPEED_NOT_YET, "the minute begins with the first good one");
		CHECK(report(&b, 1, bad[i].percent, bad[i].mv, bad[i].ma, bad[i].centi) == bad[i].why, "one bad second");
		CHECK(report(&b, 59, 90, 4100, 0, 2500) == LGA_SPEED_NOT_YET && report(&b, 1, 90, 4100, 0, 2500) == LGA_SPEED_ENOUGH, "and it begins again");
	}
	/* once had: kept a little lower */
	b = good_one();
	CHECK(report(&b, 500, 40, 3600, -5199, 500) == LGA_SPEED_ENOUGH, "kept at the lower edges");
	/* and lost at once, and not back for a minute */
	static const struct { unsigned percent, mv; int ma, centi; enum lga_speed_battery_why why; } end[] = {
		{ 39, 4100, 0, 2500, LGA_SPEED_LOW }, { 90, 3599, 0, 2500, LGA_SPEED_SAGS }, { 90, 4100, 0, 499, LGA_SPEED_COLD },
		{ 90, 4100, -5200, 2500, LGA_SPEED_DRAWN },
	};
	for (unsigned i = 0; i < sizeof(end) / sizeof(end[0]); i++) {
		b = good_one();
		CHECK(report(&b, 1, end[i].percent, end[i].mv, end[i].ma, end[i].centi) == end[i].why, "lost with one report");
		CHECK(report(&b, 59, 90, 4100, 0, 2500) == LGA_SPEED_NOT_YET && report(&b, 1, 90, 4100, 0, 2500) == LGA_SPEED_ENOUGH, "a minute until it is back");
	}
	b = good_one();
	lga_speed_battery_look(&b, &nothing, 1000);
	CHECK(b.why == LGA_SPEED_NO_GAUGE && report(&b, 59, 90, 4100, 0, 2500) == LGA_SPEED_NOT_YET, "lost with the gauge");
	/* charging is not drawing */
	b = good_one();
	CHECK(report(&b, 5, 90, 4100, 6000, 2500) == LGA_SPEED_ENOUGH, "6 A into the battery");
}

int
main(void)
{
	table_tests();
	cluster_tests();
	ceiling_tests();
	battery_tests();
	printf("lga_cpufreq_test: %d checks, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
