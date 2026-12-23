// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's temperature rules on a computer (tools/lga-thermal-test.sh, under the sanitizers): hakios.lga_thermal_rules.h
 * the level and the shutdown, hakios.lga_ntc.h a thermistor's degrees, hakios.lga_thermal_cores.h the cores left idle. The numbers
 * expected are written out from the stock device tree, not taken from the headers.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "hakios.lga_ntc.h"
#include "hakios.lga_skin.h"
#include "hakios.lga_thermal_cores.h"
#include "hakios.lga_thermal_rules.h"
#include "hakios.lga_thermal_watch.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { if (failed++ < 40) printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

enum { BIG, BIG_MID, MID, LITTLE, GPU, TPU, AUR, ISP, MEM, AOC, RFPA, QUIET, CHARGING, USB_PWR, FLASH, DISP0, NORTH, SOC, BATTERY, SKIN, N };
#define NOBODY N
#define MISSING (-273000)
#define OFF     (-274000)
#define NOT_ASKED (-275000)

static struct lga_thermal t;
static struct lga_thermal_verdict v;
static int32_t mc[N];

/* a phone at rest: the chip at 40, the board at 32 */
static void
rest(void)
{
	memset(&t, 0, sizeof(t));
	for (int i = 0; i < N; i++) {
		mc[i] = i <= AOC ? 40000 : 32000;
	}
}

static void
step(int n)
{
	while (n-- > 0) {
		v = lga_thermal_step(&t, mc, 0, 0);
	}
}

/* a sensor brought to a temperature in steps that are believed, the rest of the chip warm */
static void
warm_to(int i, int32_t to)
{
	while (mc[i] != to) {
		int32_t d = to - mc[i];

		mc[i] += d > 10000 ? 10000 : d < -10000 ? -10000 : d;
		step(1);
	}
}

static void
table_tests(void)
{
	/* stock: where each zone starts to throttle, what it aims at, "dfs" */
	static const int32_t trips[10][3] = {
		{ 85, 95, 102 }, { 90, 100, 105 }, { 90, 100, 105 }, { 97, 100, 105 }, { 95, 100, 105 }, { 95, 100, 105 }, { 95, 100, 105 },
		{ 90, 95, 105 }, { 90, 95, 105 }, { 90, 95, 105 },
	};
	static const char *const name[N] = { "BIG", "BIG_MID", "MID", "LITTLE", "GPU", "TPU", "AUR", "ISP", "MEM", "AOC", "rfpa", "quiet",
		"charging", "usb_pwr", "flash", "disp0", "north", "soc_therm", "battery", "skin" };

	CHECK(LGA_THERMAL_SENSORS == N && LGA_THERMAL_NOBODY == NOBODY, "twenty sensors");
	for (uint32_t i = 0; i < N; i++) {
		struct lga_thermal_sensor s = lga_thermal_sensor(i);
		CHECK(strcmp(s.name, name[i]) == 0, "a sensor's name");
		CHECK(s.trip_mc[0] == 0, "no point for level 0");
		if (i <= AOC) {
			CHECK(s.trip_mc[1] == trips[i][0] * 1000 && s.trip_mc[2] == trips[i][1] * 1000 && s.trip_mc[3] == trips[i][2] * 1000 &&
			    s.stop_mc == 115000, "a zone's points are its stock ones");
		} else if (i == SOC) {
			CHECK(s.stop_mc == 80000 && s.trip_mc[1] > 0 && s.trip_mc[1] < s.trip_mc[2] && s.trip_mc[2] < s.trip_mc[3] &&
			    s.trip_mc[3] < s.stop_mc, "the board beside the chip: stock's critical 80, its levels under it");
		} else if (i == BATTERY) {
			CHECK(s.trip_mc[1] == 46000 && s.trip_mc[2] == 48000 && s.trip_mc[3] == 55000 && s.stop_mc == 60000,
			    "the charger's three limits, Android's shutdown at 60");
		} else if (i == SKIN) {
			CHECK(s.trip_mc[1] == 43000 && s.trip_mc[2] == 45000 && s.trip_mc[3] == 52000 && s.stop_mc == 55000, "the surface: Android's");
		} else {
			CHECK(s.trip_mc[1] == 0 && s.trip_mc[2] == 0 && s.trip_mc[3] == 0 && s.stop_mc == 0, "only shown");
		}
	}
}

static void
ntc_tests(void)
{
	static const struct { uint16_t share; int32_t c; } published[] = {      /* Google's module: a register and its degrees */
		{ 63500, -23 }, { 47000, 20 }, { 33000, 40 }, { 26000, 50 }, { 20000, 61 }, { 15000, 71 }, { 10000, 86 }, { 2900, 132 },
	};
	int32_t last = 200000;

	for (unsigned i = 0; i < sizeof(published) / sizeof(published[0]); i++) {
		int32_t got = lga_ntc_mc(published[i].share);
		CHECK(got >= published[i].c * 1000 - 1000 && got <= published[i].c * 1000 + 1000, "a published pair, to a degree");
	}
	for (int i = 0; i < LGA_NTC_POINTS; i++) {
		double kelvin = -25 + 5 * i + 273.15, r = 100000 * exp(4250 * (1 / kelvin - 1 / 298.15));
		CHECK(fabs(lga_ntc_share[i] - 65536 * r / (r + 49900)) < 0.51, "the table is the formula's");
		CHECK(lga_ntc_mc(lga_ntc_share[i]) == (-25 + 5 * i) * 1000, "and read back at each point");
	}
	for (uint32_t share = 0; share < 65536; share++) {
		int32_t got = lga_ntc_mc((uint16_t)share);
		if (share < 2702 || share > 63737) {
			CHECK(got == MISSING, "a short or nothing connected: no temperature");
		} else {
			CHECK(got <= last && got >= -25000 && got <= 135000, "it falls as the register rises");
			double r = 49900.0 * share / (65536.0 - share), c = 1 / (log(r / 100000) / 4250 + 1 / 298.15) - 273.15;
			CHECK(fabs(got / 1000.0 - c) < 0.2, "between the points: the formula to a fifth of a degree");
			last = got;
		}
	}
}

static int32_t
skin(const int32_t ntc[8])
{
	return lga_skin_mc(ntc, 45000);
}

static void
skin_tests(void)
{
	/* the largest sum, worked out apart from the header: every thermistor alike, then one at 60 in turn beside seven at 30 */
	static const int32_t one_hot[8] = { 33995, 36233, 36274, 43523, 46310, 38404, 43407, 33050 };
	int32_t ntc[8];

	for (int i = 0; i < 8; i++) {
		ntc[i] = 40000;
	}
	CHECK(skin(ntc) == 40475 && lga_skin_sure_mc(ntc) == 40475, "a phone at 40 all through: 1008 thousandths of it and 155");
	for (int i = 0; i < 8; i++) {
		ntc[i] = 0;
	}
	CHECK(skin(ntc) == 350, "and at 0");
	for (int hot = 0; hot < 8; hot++) {
		for (int i = 0; i < 8; i++) {
			ntc[i] = i == hot ? 60000 : 30000;
		}
		CHECK(skin(ntc) >= one_hot[hot] - 1 && skin(ntc) <= one_hot[hot] + 1, "one place hotter than the rest");
		CHECK(lga_skin_whole(ntc) && lga_skin_sure_mc(ntc) < 36000, "but by its word alone no more than 10 degrees over the others");
		ntc[hot] = MISSING;
		CHECK(!lga_skin_whole(ntc) && skin(ntc) == MISSING, "one missing: no answer, not a cooler one");
	}

	/* a hot phone, and one thermistor in turn missing, stuck in the frost or stuck at 125: worked out apart, the others at 60 */
	static const int32_t least[8] = { 60250, 60057, 60285, 59767, 59565, 60073, 60120, 60037 };
	for (int bad = 0; bad < 8; bad++) {
		for (int i = 0; i < 8; i++) {
			ntc[i] = 60000;
		}
		ntc[bad] = MISSING;
		CHECK(skin(ntc) >= least[bad] - 1 && skin(ntc) <= least[bad] + 1, "seven at 60 and one missing: hot, at the least this much");
		CHECK(lga_skin_mc(ntc, 61000) == MISSING, "but an answer only from the point asked for");
		int32_t missing = skin(ntc);
		ntc[bad] = -20000;
		CHECK(skin(ntc) == missing, "one stuck in the frost hides no more than that");
		ntc[(bad + 3) % 8] = MISSING;
		ntc[bad] = MISSING;
		CHECK(skin(ntc) == MISSING && lga_skin_sure_mc(ntc) == MISSING, "two missing: nothing");
		for (int i = 0; i < 8; i++) {
			ntc[i] = i == bad ? 125000 : i == 7 ? 70000 : 40000;
		}
		CHECK(lga_skin_sure_mc(ntc) < 47000, "one stuck at 125 in a phone at 40 whose chip works: nothing for a shutdown to stand on");
	}
}

static void
level_tests(void)
{
	/* each sensor alone, each of its points: a degree under it nothing, at it the level, at once */
	for (int i = 0; i < N; i++) {
		struct lga_thermal_sensor s = lga_thermal_sensor((uint32_t)i);
		for (uint32_t k = 1; k <= 3 && s.trip_mc[k] != 0; k++) {
			rest();
			step(3);
			warm_to(i, s.trip_mc[k] - 1000);
			CHECK(t.ladder.level == k - 1 && (k > 1 || v.cause == NOBODY), "a degree under its point");
			warm_to(i, s.trip_mc[k]);
			CHECK(t.ladder.level == k && v.changed && v.cause == (uint32_t)i, "at it: the level, at once, and the sensor named");
		}
		if (s.trip_mc[1] == 0) {
			rest();
			warm_to(i, 125000);
			step(10);
			CHECK(t.ladder.level == 0 && v.stop == NOBODY, "a thermistor without a point changes nothing");
		}
	}

	/* down: five degrees under, for ten seconds of readings, after thirty at the level; a level at a time */
	rest();
	warm_to(BIG, 95000);
	CHECK(t.ladder.level == 2 && v.hottest == BIG, "the big core at 95: level 2");
	mc[BIG] = 91000;
	step(1000);
	CHECK(t.ladder.level == 2, "four degrees under: held for good");
	mc[BIG] = 89000;
	step(99);
	CHECK(t.ladder.level == 2, "six under, ten seconds but one reading");
	step(1);
	CHECK(t.ladder.level == 1 && v.changed, "the hundredth: a level down");
	mc[BIG] = 66000;
	step(1);
	mc[BIG] = 42000;
	step(299);
	CHECK(t.ladder.level == 1, "the next only after thirty seconds");
	step(101);
	CHECK(t.ladder.level == 0 && v.cause == NOBODY, "and then nothing");
	rest();
	warm_to(BIG, 85000);
	mc[BIG] = 70000;
	step(250);
	CHECK(t.ladder.level == 1, "a level just begun is kept");

	/* the hottest zone is a zone, whatever the board says */
	rest();
	mc[GPU] = 45000;
	mc[QUIET] = 60000;
	step(1);
	CHECK(v.hottest == GPU, "the hottest of the chip");
}

static void
failure_tests(void)
{
	/* a zero, a wild number, a jump, silence: never cool */
	static const int32_t bad[] = { MISSING, 0, 151000, 255000, -5000 };

	for (unsigned b = 0; b < sizeof(bad) / sizeof(bad[0]); b++) {
		rest();
		warm_to(BIG, 102000);
		CHECK(t.ladder.level == 3, "hot");
		mc[BIG] = bad[b];
		step(1000);
		CHECK(t.ladder.level == 3 && v.lost == BIG && v.cause == BIG && v.stop == NOBODY, "a hot sensor that fails: the level stays, no shutdown");
		CHECK(v.hottest != BIG && v.hottest != NOBODY, "and it is not the hottest any more");

		rest();
		step(2);
		mc[MID] = bad[b];
		step(2);
		CHECK(t.ladder.level == 0 && v.lost == NOBODY, "two readings missing: nothing yet");
		step(1);
		CHECK(t.ladder.level == 2 && v.lost == MID && v.cause == MID, "three: lost, level 2");
		step(3000);
		CHECK(t.ladder.level == 2 && v.stop == NOBODY, "for as long as it is, and no shutdown");
		mc[MID] = 40000;
		step(99);
		CHECK(t.ladder.level == 2 && v.lost == NOBODY, "back: not believed cool at once");
		step(1);
		CHECK(t.ladder.level == 1, "but in time");
	}
	/* everything silent from the start: a core's zone counts, and nobody is the hottest */
	rest();
	for (int i = 0; i < N; i++) {
		mc[i] = MISSING;
	}
	step(3);
	CHECK(t.ladder.level == 2 && v.lost == BIG && v.hottest == NOBODY && v.stop == NOBODY, "blind: level 2");

	/* a block that is not there, or is off */
	rest();
	mc[AUR] = mc[SOC] = mc[BATTERY] = MISSING;
	step(100);
	CHECK(t.ladder.level == 0 && v.lost == NOBODY, "one that never read is left out");
	mc[BATTERY] = 30000;
	step(1);
	mc[BATTERY] = MISSING;
	step(3);
	CHECK(t.ladder.level == 2 && v.lost == BATTERY, "one that did read and stopped is lost");
	rest();
	step(1);
	mc[QUIET] = MISSING;
	step(100);
	CHECK(t.ladder.level == 0 && v.lost == NOBODY, "but not one that is only shown");
	rest();
	warm_to(GPU, 100000);
	mc[GPU] = OFF;
	step(250);
	CHECK(t.ladder.level == 2, "the GPU switched off while hot: the level is still held for its time");
	step(1000);
	CHECK(t.ladder.level == 0 && v.lost == NOBODY, "the GPU switched off: no longer hot");
	mc[GPU] = 90000;
	step(1);
	CHECK(t.s[GPU].reading.missed == 0 && t.s[GPU].reading.last_mc == 90000, "and on again: its first reading is no jump");
	rest();
	warm_to(GPU, 100000);
	mc[GPU] = OFF;
	step(1);
	mc[GPU] = MISSING;
	step(1000);
	CHECK(t.ladder.level == 0, "what it read before it was off is forgotten");
	rest();
	mc[LITTLE] = OFF;
	step(3);
	CHECK(t.ladder.level == 2 && v.lost == LITTLE, "a core's zone is never off: this kernel runs on it");

	/* the surface: nothing known of it is no failure as long as no thermistor reads at all, as before lga_thermal=3 */
	rest();
	for (int i = RFPA; i <= SOC; i++) {
		mc[i] = MISSING;
	}
	mc[SKIN] = MISSING;
	step(1000);
	CHECK(t.ladder.level == 0 && v.lost == NOBODY, "no thermistor: the surface is not watched");
	mc[QUIET] = 32000;
	step(1);
	CHECK(t.ladder.level == 2 && v.lost == SKIN, "one of them reads: then the surface is lost, not cool");

	/* a jump of more than 25 degrees waits for the second reading */
	rest();
	step(1);
	mc[BIG] = 86000;
	step(1);
	CHECK(t.ladder.level == 0 && t.s[BIG].reading.rejected == 1, "46 degrees in a second: not believed");
	step(1);
	CHECK(t.ladder.level == 1, "twice: believed");
	rest();
	warm_to(BIG, 100000);
	mc[BIG] = 40000;
	step(1);
	CHECK(t.s[BIG].reading.rejected == 1 && t.s[BIG].reading.last_mc == 100000, "60 degrees cooler in a second: not believed either");
	step(2);
	CHECK(t.s[BIG].reading.last_mc == 40000 && v.lost == NOBODY, "three times: it is");
}

static void
stop_tests(void)
{
	rest();
	mc[LITTLE] = 60000;
	warm_to(BIG, 114000);
	step(20);
	CHECK(v.stop == NOBODY && t.ladder.level == 3, "114: not yet");
	mc[BIG] = 115000;
	step(2);
	CHECK(v.stop == NOBODY, "two readings at 115");
	step(1);
	CHECK(v.stop == BIG && v.odd == NOBODY, "three: shut down");

	for (int i = BIG_MID; i <= AOC; i++) {
		rest();
		mc[BIG] = 50000;
		warm_to(i, 115000);
		step(2);
		CHECK(v.stop == (uint32_t)i, "every zone has the point");
	}

	/* a missing reading in between neither counts nor clears; a cooler one clears */
	rest();
	mc[LITTLE] = 60000;
	warm_to(BIG, 115000);
	step(1);
	mc[BIG] = MISSING;
	step(1);
	CHECK(v.stop == NOBODY, "two and a missing one");
	mc[BIG] = 116000;
	step(1);
	CHECK(v.stop == BIG, "and then the third");
	rest();
	mc[LITTLE] = 60000;
	warm_to(BIG, 115000);
	step(1);
	mc[BIG] = 110000;
	step(1);
	mc[BIG] = 116000;
	step(2);
	CHECK(v.stop == NOBODY, "a cooler one starts the count again");
	mc[BIG] = MISSING;
	step(50);
	CHECK(v.stop == NOBODY, "silence at the limit does not shut the phone down");

	/* the board beside the chip */
	rest();
	mc[BIG] = 78000;
	step(2);
	warm_to(SOC, 79900);
	step(10);
	CHECK(v.stop == NOBODY && t.ladder.level == 3, "79.9 on the board: not yet");
	mc[SOC] = 80000;
	step(3);
	CHECK(v.stop == SOC, "80: stock's critical point");

	/* a broken sensor among cool ones */
	rest();
	warm_to(SOC, 90000);
	step(100);
	CHECK(v.stop == NOBODY && v.odd == SOC && t.ladder.level == 3, "90 beside a chip at 40: not believed enough to shut down, still hot");
	mc[SOC] = MISSING;
	mc[TPU] = 69000;
	step(2);
	CHECK(v.stop == NOBODY, "silent now, and a zone warm: a reading of a while ago shuts nothing down");
	mc[SOC] = 90000;
	step(1);
	CHECK(v.stop == NOBODY && v.odd == SOC, "the chip more than 20 degrees cooler than the board it heats: no");
	mc[TPU] = 70000;
	step(1);
	CHECK(v.stop == SOC && v.odd == NOBODY, "20: it is");
	rest();
	mc[AOC] = 125000;
	step(100);
	CHECK(v.stop == NOBODY && v.odd == AOC && t.ladder.level == 3, "a zone stuck at its highest from the start: no shutdown");
	rest();
	for (int i = 0; i < SOC; i++) {
		mc[i] = MISSING;
	}
	warm_to(SOC, 85000);
	step(3);
	CHECK(v.stop == SOC, "nothing else to ask: believed");

	/* lga_thermal_stop= lowers, never raises */
	rest();
	for (int i = 0; i < 5; i++) {
		mc[LITTLE] = 50000;
		v = lga_thermal_step(&t, mc, 50000, 0);
	}
	CHECK(v.stop == NOBODY && v.odd == LITTLE, "50 by itself in a chip at 40");
	mc[BIG] = 46000;
	v = lga_thermal_step(&t, mc, 50000, 0);
	CHECK(v.stop == LITTLE, "the limit lowered to 50");
	rest();
	mc[LITTLE] = 60000;
	mc[BATTERY] = 60000;
	warm_to(BIG, 115000);
	for (int i = 0; i < 2; i++) {
		v = lga_thermal_step(&t, mc, 200000, 200000);
	}
	CHECK(v.stop == BIG, "a higher one is not taken");
	rest();
	mc[BATTERY] = 55000;
	for (int i = 0; i < 9; i++) {
		mc[BIG] = 46000;
		v = lga_thermal_step(&t, mc, 50000, 0);
	}
	CHECK(v.stop == BATTERY, "the battery's is lowered too");

	/* Android's limits: the surface at 55, the battery at 60 */
	for (int i = BATTERY; i <= SKIN; i++) {
		const int32_t at = i == SKIN ? 55000 : 60000;

		rest();
		mc[BIG] = 58000;
		for (int n = RFPA; n <= SOC; n++) {
			mc[n] = 46000;
		}
		mc[FLASH] = i == SKIN ? 65000 : 46000;          /* a hot spot, by itself */
		warm_to(i, at - 100);
		step(20);
		CHECK(v.stop == NOBODY && t.ladder.level == 3, "a tenth of a degree under it: not yet");
		mc[i] = at;
		step(2);
		CHECK(v.stop == NOBODY, "two readings");
		step(1);
		if (i == SKIN) {
			CHECK(v.stop == NOBODY && v.odd == SKIN && t.ladder.level == 3, "one thermistor alone has the surface at 55: not enough, still hot");
			mc[NORTH] = 60000;
			step(1);
		}
		CHECK(v.stop == (uint32_t)i && v.odd == NOBODY, "three");
	}
	/* two degrees under a point and not five: a battery does not swing as a core does */
	rest();
	warm_to(SKIN, 43000);
	mc[SKIN] = 41100;
	step(1000);
	CHECK(t.ladder.level == 1, "1.9 under: kept");
	mc[SKIN] = 40900;
	step(99);
	CHECK(t.ladder.level == 1, "2.1, not for ten seconds yet");
	step(1);
	CHECK(t.ladder.level == 0, "2.1: left");
}

static void
cut_tests(void)
{
	/* 120: off at once, at the second reading, if the chip is hot around it */
	for (int i = BIG; i <= AOC; i++) {
		rest();
		mc[i == LITTLE ? BIG : LITTLE] = 60000;
		warm_to(i, 119000);
		step(20);
		CHECK(v.cut == NOBODY && v.stop == (uint32_t)i, "119: iOS is shut down, not cut off");
		mc[i] = 120000;
		step(1);
		CHECK(v.cut == NOBODY, "one reading at 120");
		mc[i] = 128000;
		step(1);
		CHECK(v.cut == (uint32_t)i, "two: off, and over 125 is still a temperature");
	}
	rest();
	mc[LITTLE] = 59000;
	warm_to(BIG, 125000);
	step(100);
	CHECK(v.cut == NOBODY && v.stop == BIG, "125 beside a chip that is only warm: in good order");
	mc[LITTLE] = 60000;
	step(1);
	CHECK(v.cut == BIG, "until another is hot");
	mc[BIG] = MISSING;
	step(1);
	CHECK(v.cut == NOBODY, "not on a reading of a while ago");
	mc[BIG] = 119000;
	step(1);
	mc[BIG] = 121000;
	step(1);
	CHECK(v.cut == NOBODY, "a cooler one starts the count again");
	rest();
	mc[LITTLE] = 105000;
	warm_to(SOC, 125000);
	mc[QUIET] = 125000;
	step(50);
	CHECK(v.cut == NOBODY && v.stop == SOC, "the board is slow: in good order");
	rest();
	mc[LITTLE] = 90000;
	warm_to(GPU, 125000);
	mc[GPU] = OFF;
	step(1);
	mc[GPU] = 125000;
	step(1);
	CHECK(v.cut == NOBODY, "what a block read before it was off is forgotten here too");

	/* lga_thermal_cut= lowers, never raises */
	rest();
	mc[LITTLE] = 62000;
	mc[BIG] = 61000;
	v = lga_thermal_step(&t, mc, 0, 61000);
	CHECK(v.cut == NOBODY, "once");
	v = lga_thermal_step(&t, mc, 0, 61000);
	CHECK(v.cut == BIG && v.stop == NOBODY, "the point lowered to 61");
	rest();
	mc[LITTLE] = 90000;
	warm_to(BIG, 120000);
	v = lga_thermal_step(&t, mc, 200000, 200000);
	CHECK(v.cut == BIG, "a higher one is not taken");
}

static void
watch_tests(void)
{
	CHECK(lga_watch_idle_percent(100, 200, 1000) == 100 && lga_watch_idle_percent(100, 150, 1000) == 50 &&
	    lga_watch_idle_percent(100, 100, 1000) == 0, "all of a second, half, nothing");
	CHECK(lga_watch_idle_percent(100, 201, 1000) == 100 && lga_watch_idle_percent(0, 5, 0) == 0, "never over 100, and no time is no share");
	CHECK(lga_watch_idle_percent(UINT32_MAX - 9, 40, 1000) == 50, "the count wrapped round");
}

/* one round the way the driver has them: all sensors, or the fast zones alone */
static void
step_fast(void)
{
	int32_t some[N];

	for (int i = 0; i < N; i++) {
		some[i] = i <= GPU ? mc[i] : NOT_ASKED;
	}
	v = lga_thermal_step(&t, some, 0, 0);
}

static void
pace_tests(void)
{
	/* a sensor that is not asked stands as it was: neither missing nor read again */
	rest();
	step(1);
	warm_to(SOC, 65000);
	CHECK(t.ladder.level == 1 && v.cause == SOC, "the board at 65");
	for (int i = 0; i < 1000; i++) {
		step_fast();
	}
	CHECK(t.ladder.level == 1 && v.cause == SOC && v.lost == NOBODY && t.s[SOC].reading.missed == 0, "asked no more: it still holds the level");
	mc[BIG] = 46000;
	warm_to(SOC, 80000);
	for (int i = 0; i < 50; i++) {
		step_fast();
	}
	CHECK(v.stop == NOBODY && t.s[SOC].at_stop == 1, "one reading at 80 is one, however many rounds go by");
	/* the slow ones: three in a row are three that were asked for, at the fast pace too */
	for (int i = BATTERY; i <= SKIN; i++) {
		rest();
		mc[BIG] = 58000;
		for (int n = RFPA; n <= SOC; n++) {
			mc[n] = 56000;
		}
		warm_to(i, 60000);
		for (int asked = 1; asked <= 3; asked++) {
			CHECK((v.stop == (uint32_t)i) == (asked == 3), "a shutdown at the third second and not at the third round");
			for (int k = 0; k < 9; k++) {
				step_fast();
			}
			CHECK((v.stop == (uint32_t)i) == (asked == 3), "nor on a round that did not ask");
			step(asked < 3);
		}
		mc[i] = MISSING;
		step(1);
		CHECK(v.stop == NOBODY, "silent: not on what it said before");
	}
	rest();
	warm_to(TPU, 60000);
	step_fast();
	CHECK(v.hottest == TPU, "the hottest may be one that was asked a while ago");
	mc[SOC] = 32000;
	step(1);
	mc[SOC] = MISSING;
	step(3);
	step_fast();
	CHECK(v.lost == SOC && t.ladder.level == 2, "a lost one is lost until it is asked again");

	/* how soon the next round is */
	rest();
	CHECK(lga_thermal_pause_ms(&t) == 250, "before the first");
	step(1);
	CHECK(lga_thermal_pause_ms(&t) == 250, "cool: four times a second");
	mc[MID] = 60000;
	step(1);
	CHECK(lga_thermal_pause_ms(&t) == 100, "a core's zone at 60: ten times");
	rest();
	mc[GPU] = 60000;
	step(1);
	CHECK(lga_thermal_pause_ms(&t) == 100, "or the GPU's");
	rest();
	mc[GPU] = MISSING;
	step(5);
	CHECK(lga_thermal_pause_ms(&t) == 250, "a GPU that never read is waited for by nobody");
	mc[LITTLE] = MISSING;
	step(1);
	CHECK(lga_thermal_pause_ms(&t) == 100, "a core's zone silent: asked again soon");
	rest();
	mc[BATTERY] = 46000;
	step(1);
	CHECK(t.ladder.level == 1 && lga_thermal_pause_ms(&t) == 100, "a level holds: its seconds are counted in fast rounds");
}

/*
 * Eight cores at full load, as measured on a phone of this chip: 40 to 103 C in two seconds, and here straight on with nothing
 * cooling it. The load begins at any moment between two rounds. Each level has to come with the first reading after its point,
 * so within 100 ms and 3.2 degrees, and the shutdown within three.
 */
static void
fast_heat_tests(void)
{
	static const int32_t point[5] = { 0, 90000, 100000, 105000, 115000 };

	for (uint32_t begin = 0; begin < 250; begin++) {
		uint32_t now = 0, since_all = 1000;
		int32_t at[5] = { 0 };          /* the zone's temperature when each level, and the shutdown, came */

		rest();
		while (at[4] == 0 && now < 5000) {
			const bool all = since_all >= 1000;

			mc[MID] = now <= begin ? 40000 : 40000 + (int32_t)(now - begin) * 63 / 2;
			mc[BIG] = mc[BIG_MID] = mc[LITTLE] = now <= begin ? 40000 : 40000 + (int32_t)(now - begin) * 40 / 2;
			mc[MID] = mc[MID] / 1000 * 1000;        /* the CPM gives whole degrees */
			mc[BIG] = mc[BIG_MID] = mc[LITTLE] = mc[BIG] / 1000 * 1000;
			if (all) {
				step(1);
			} else {
				step_fast();
			}
			for (uint32_t k = 1; k <= t.ladder.level; k++) {
				at[k] = at[k] != 0 ? at[k] : mc[MID];
			}
			at[4] = v.stop != NOBODY ? mc[MID] : 0;
			CHECK(v.cut == NOBODY || at[4] != 0, "the order to shut down is never after the cut");
			const uint32_t pause = lga_thermal_pause_ms(&t);
			since_all = pause + (all ? 0 : since_all);
			now += pause;
		}
		for (int k = 1; k <= 3; k++) {
			CHECK(at[k] >= point[k] && at[k] <= point[k] + 4000, "a level at the first reading after its point");
		}
		CHECK(at[4] >= 115000 && at[4] <= 125000, "the shutdown at the third");
		while (v.cut == NOBODY && now < 5000) {         /* iOS is on its way down and it goes on getting hotter */
			mc[MID] = (40000 + (int32_t)(now - begin) * 63 / 2) / 1000 * 1000;
			step_fast();
			now += lga_thermal_pause_ms(&t);
		}
		CHECK(v.cut == MID && mc[MID] >= 120000 && mc[MID] <= 127000, "and off before 127");
		CHECK(t.s[MID].reading.rejected == 0, "and no reading taken for a jump");
	}
}

static void
core_tests(void)
{
	struct lga_thermal_core c[8];
	for (uint32_t i = 0; i < 8; i++) {
		c[i] = (struct lga_thermal_core){ (uint8_t)i, lga_thermal_core_of(0x80000000u | i << 8) };
		CHECK(c[i].core == i && lga_thermal_core_of(i) == i, "a core's number, on the phone and in QEMU");
	}
	CHECK(lga_thermal_cores(0, c, 8, 0) == UINT32_MAX, "level 0: every core");
	CHECK(lga_thermal_cores(1, c, 8, 0) == 0xffffff7fu, "level 1: the big one rests");
	CHECK(lga_thermal_cores(2, c, 8, 0) == 0xffffff1fu, "level 2: the three largest");
	CHECK(lga_thermal_cores(3, c, 8, 0) == 0xffffff03u, "level 3: two are left, the little ones");
	CHECK(lga_thermal_cores(1, c, 8, 7) == 0xffffffbfu && lga_thermal_cores(3, c, 8, 7) == 0xffffff81u, "started on the big one: the next ones");
	/* the kernel's numbers need not be the chip's */
	for (uint32_t i = 0; i < 8; i++) {
		c[i].cpu = (uint8_t)((i + 1) % 8);
	}
	CHECK(lga_thermal_cores(1, c, 8, 1) == 0xfffffffeu, "core 7 is cpu 0 here");
	for (uint32_t n = 0; n <= 8; n++) {
		for (uint8_t boot = 0; boot < 8; boot++) {
			uint32_t mask = lga_thermal_cores(3, c, n, boot), work = 0;
			for (uint32_t i = 0; i < n; i++) {
				work += mask >> c[i].cpu & 1;
			}
			CHECK(work >= (n < 2 ? n : 2) && (mask >> boot & 1), "two always work, and the one started on");
		}
	}
}

int
main(void)
{
	table_tests();
	ntc_tests();
	skin_tests();
	level_tests();
	failure_tests();
	stop_tests();
	cut_tests();
	watch_tests();
	pace_tests();
	fast_heat_tests();
	core_tests();
	printf("lga_thermal_test: %d checks, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
