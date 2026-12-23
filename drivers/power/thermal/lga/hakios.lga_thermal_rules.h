/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's sensors and what their readings mean: a level from 0 to 3, and whether the phone has to be shut down. Plain C, no
 * kernel: hakios.lga_thermal.c runs it four to ten times a second, tools/lga_thermal_test.c runs it on a computer.
 *
 * The points a level begins at are each zone's own in the stock device tree (hakios.cpm_thermal_stock.h), taken from there and
 * not written down again:
 *   level 1   the third trip point, where stock starts to lower the clocks (85 C for the big core, 90 to 97 the others)
 *   level 2   the fourth, the temperature stock's governor aims at (95 to 100)
 *   level 3   the seventh, "dfs" (102 to 105)
 *   shutdown  the last, "hot", 115
 * soc_therm, the thermistor on the board beside the chip, is the one sensor with a "critical" point in the stock tree: 80 C.
 * That is where the phone is shut down. The tree has no points under it, so its three levels, 65, 70 and 75 C, are this file's
 * choice. The battery's three, 46, 48 and 55 C, are the last three of the stock charger's limits (google,chg-temp-limits).
 * The skin is the phone's surface, worked out from the thermistors (hakios.lga_skin.h): 43, 45 and 52 C are Android's
 * "moderate", "severe" and "emergency". Android shuts down at 55 C there and at 60 C of the battery, and so does this. (Those
 * five numbers are in Android's settings for its thermal service, not in the tree.) The other thermistors have no point but
 * 125 C and are only shown.
 *
 * A reading that is missing or not believed is never a cool one. The level it last justified stays. After three in a row the
 * sensor counts as lost, and the level is at least 2 until it reads again. A core's zone counts from the start, the skin from the
 * first reading of any thermistor (one of the eight that is broken from the start is not to leave the surface unwatched), another
 * sensor only once it was read, as its block may not be there, and one without a point never. A block the CPM says is off has no
 * temperature and is left out.
 *
 * How often. With all eight cores at work a Tensor G5 went from 40 to 103 C in about two seconds (omamobile's kernel on a phone of
 * this chip, facts only): 32 degrees a second. So the zones of the cores and of the GPU, which are the ones that heat, are asked
 * every 250 ms, and every 100 ms from 60 C on, while a level holds and while one of them gives nothing. That is 8 degrees between
 * two readings when it begins and 3 further up. All sensors are asked once a second; the board, the skin and the battery are slow.
 * What counts readings in a row counts a sensor's own, so for those three in a row are three seconds, whatever the zones' pace.
 *
 * Nor does a bad reading shut the phone down. That takes three believed readings in a row at the point, of one sensor, and another
 * zone of the chip that is warm too (45 C): the chip is one piece of silicon and the thermistor sits beside it, so one of them
 * that is nearly boiling next to nine that are cool is a broken sensor. It still holds level 3. If no other zone can be read
 * there is nothing to say it is wrong, and it is believed.
 * For the thermistors 45 C is too little, as a chip at work is that warm next to any broken one. Heat goes from the chip to soc_therm,
 * so a zone has to be within 20 degrees of it (this file's choice). The skin has to be at its point with its hottest thermistor
 * held to what the others say (lga_skin_sure_mc). A thermistor that fails that test still holds its level.
 *
 * Shutting down in good order takes seconds, and at full load the chip gains 32 degrees in each. So there is a second point,
 * 120 C, for the zones alone, where the phone is switched off on the spot: two readings in a row, and another zone at 60 C or more.
 * That number is this file's choice: five over stock's last point, where the shutdown in good order has been ordered already.
 */
#ifndef HAKIOS_LGA_THERMAL_RULES_H
#define HAKIOS_LGA_THERMAL_RULES_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.cpm_thermal_stock.h"
#include "hakios.lga_skin.h"
#include "hakios.thermal_ladder.h"
#include "hakios.thermal_reading.h"

#define LGA_THERMAL_CORE_ZONES  4                               /* BIG, BIG_MID, MID, LITTLE */
#define LGA_THERMAL_FAST_ZONES  5                               /* and the GPU: asked in every round */
#define LGA_THERMAL_NTCS        8
#define LGA_THERMAL_BATTERY     (CPM_THERMAL_ZONES + LGA_THERMAL_NTCS)
#define LGA_THERMAL_SKIN        (LGA_THERMAL_BATTERY + 1)       /* no question to the CPM: made of the thermistors */
#define LGA_THERMAL_SENSORS     (LGA_THERMAL_SKIN + 1)
#define LGA_THERMAL_NTC_SOC     7                               /* soc_therm's channel */
#define LGA_THERMAL_SOC         (CPM_THERMAL_ZONES + LGA_THERMAL_NTC_SOC)

#define LGA_THERMAL_OFF_MC      (-274000)                       /* the CPM has nothing for that block: it is off */
#define LGA_THERMAL_NOT_ASKED_MC (-275000)                      /* not its turn: what it said last stands */
#define LGA_THERMAL_LEVELS      4
#define LGA_THERMAL_LOST_LEVEL  2
#define LGA_THERMAL_LOST_AFTER  3
#define LGA_THERMAL_STOP_AFTER  3
#define LGA_THERMAL_CUT_MC      120000                          /* a zone: switched off at once */
#define LGA_THERMAL_CUT_AFTER   2
#define LGA_THERMAL_CUT_WARM_MC 60000
#define LGA_THERMAL_WARM_MC     45000
#define LGA_THERMAL_SOC_OVER_MC 20000                           /* the most soc_therm can be over the hottest zone */
#define LGA_THERMAL_HYST_MC     5000
#define LGA_THERMAL_SLOW_HYST_MC 2000                           /* skin and battery: stock 1.9 C, the Galaxy S9's battery 2 */
#define LGA_THERMAL_SLOW_MS     250                             /* from one round to the next */
#define LGA_THERMAL_FAST_MS     100
#define LGA_THERMAL_ALL_MS      1000                            /* every sensor */
#define LGA_THERMAL_FAST_MC     60000
#define LGA_THERMAL_HOLD        300                             /* fast rounds: 30 seconds and 10, as the Galaxy S9's */
#define LGA_THERMAL_DWELL       100
#define LGA_THERMAL_NOBODY      LGA_THERMAL_SENSORS             /* no sensor */

struct lga_thermal_sensor {
	const char *name;
	struct thermal_range range;
	int32_t trip_mc[LGA_THERMAL_LEVELS];    /* [k]: where level k begins; 0: nowhere */
	int32_t stop_mc;                        /* 0: none */
	int32_t hyst_mc;                        /* how far under its point a level is left */
};

static inline struct lga_thermal_sensor
lga_thermal_sensor(uint32_t i)
{
	/* the overlay's names, without their "_therm" */
	static const char *const ntc[LGA_THERMAL_NTCS] = {
		"rfpa", "quiet", "charging", "usb_pwr", "flash", "disp0", "north", "soc_therm",
	};

	if (i < CPM_THERMAL_ZONES) {
		const struct cpm_thermal_stock *z = &cpm_thermal_stock[i];

		/* the CPM gives whole degrees and never a negative one: a 0 is an answer with nothing in it. Over 150 nothing would answer */
		return (struct lga_thermal_sensor){ z->name, { 1000, 150000, 25000 },
			{ 0, z->trip_c[2] * 1000, z->trip_c[3] * 1000, z->trip_c[6] * 1000 }, z->trip_c[7] * 1000, LGA_THERMAL_HYST_MC };
	}
	if (i == LGA_THERMAL_SOC) {
		return (struct lga_thermal_sensor){ ntc[LGA_THERMAL_NTC_SOC], { -25000, 130000, 15000 },
			{ 0, 65000, 70000, 75000 }, 80000, LGA_THERMAL_HYST_MC };
	}
	if (i < LGA_THERMAL_BATTERY) {
		return (struct lga_thermal_sensor){ ntc[i - CPM_THERMAL_ZONES], { -25000, 130000, 15000 }, { 0 }, 0, 0 };
	}
	if (i == LGA_THERMAL_BATTERY) {
		return (struct lga_thermal_sensor){ "battery", { -20000, 90000, 15000 }, { 0, 46000, 48000, 55000 }, 60000,
			LGA_THERMAL_SLOW_HYST_MC };
	}
	return (struct lga_thermal_sensor){ "skin", { -25000, 130000, 15000 }, { 0, 43000, 45000, 52000 }, 55000, LGA_THERMAL_SLOW_HYST_MC };
}

struct lga_thermal {
	struct thermal_ladder ladder;
	struct {
		struct thermal_reading reading;
		uint32_t stay;                  /* the level its last believed reading still justifies */
		uint32_t at_stop;               /* believed readings in a row at its shutdown point */
		uint32_t at_cut;                /* and at the point where nothing waits any longer */
	} s[LGA_THERMAL_SENSORS];
};

/* what one round of readings says; the sensors are numbers for lga_thermal_sensor(), LGA_THERMAL_NOBODY for none */
struct lga_thermal_verdict {
	bool changed;
	uint32_t cause;                 /* the sensor that holds the level up; nobody while it only runs out its time */
	uint32_t hottest;               /* the hottest zone of the chip whose last reading is believed */
	uint32_t lost;                  /* a sensor that is lost (the first) */
	uint32_t stop;                  /* the sensor that says: shut down, in good order */
	uint32_t cut;                   /* the one that says: off, at once */
	uint32_t odd;                   /* one at its shutdown point that nothing else agrees with */
};

/* is another zone of the chip than `but` at `warm_mc`, or none to be read that could say otherwise? */
static inline bool
lga_thermal_agreed(const struct lga_thermal *t, uint32_t but, int32_t warm_mc)
{
	bool any = false;

	for (uint32_t i = 0; i < CPM_THERMAL_ZONES; i++) {
		if (i != but && t->s[i].reading.seen && t->s[i].reading.missed == 0) {
			any = true;
			if (t->s[i].reading.last_mc >= warm_mc) {
				return true;
			}
		}
	}
	return !any;
}

/* sensor i is at its shutdown point, stop_mc: does the rest of the phone look like it? */
static inline bool
lga_thermal_sure(const struct lga_thermal *t, uint32_t i, int32_t stop_mc)
{
	int32_t ntc_mc[LGA_THERMAL_NTCS], warm_mc = LGA_THERMAL_WARM_MC;

	if (i == LGA_THERMAL_SOC && t->s[i].reading.last_mc - LGA_THERMAL_SOC_OVER_MC > warm_mc) {
		warm_mc = t->s[i].reading.last_mc - LGA_THERMAL_SOC_OVER_MC;
	}
	if (i == LGA_THERMAL_SKIN) {
		for (uint32_t n = 0; n < LGA_THERMAL_NTCS; n++) {
			const struct thermal_reading *r = &t->s[CPM_THERMAL_ZONES + n].reading;

			ntc_mc[n] = r->seen && r->missed == 0 ? r->last_mc : THERMAL_NOT_READ_MC;
		}
		if (lga_skin_sure_mc(ntc_mc) < stop_mc) {
			return false;
		}
	}
	return lga_thermal_agreed(t, i, warm_mc);
}

/* does its silence mean anything: a core's zone from the start, the skin once a thermistor was read, another sensor once it was */
static inline bool
lga_thermal_expected(const struct lga_thermal *t, uint32_t i)
{
	bool expected = t->s[i].reading.seen || i < LGA_THERMAL_CORE_ZONES;

	for (uint32_t n = CPM_THERMAL_ZONES; i == LGA_THERMAL_SKIN && n < LGA_THERMAL_BATTERY; n++) {
		expected = expected || t->s[n].reading.seen;
	}
	return expected;
}

/* where the sensor has the phone shut down (0: nowhere): stop_mc, if there is one, lowers it */
static inline int32_t
lga_thermal_stop_at(const struct lga_thermal_sensor *sensor, int32_t stop_mc)
{
	return stop_mc != 0 && stop_mc < sensor->stop_mc ? stop_mc : sensor->stop_mc;
}

/* how long to wait for the next round */
static inline uint32_t
lga_thermal_pause_ms(const struct lga_thermal *t)
{
	bool fast = t->ladder.level != 0;

	for (uint32_t i = 0; i < LGA_THERMAL_FAST_ZONES; i++) {
		const struct thermal_reading *r = &t->s[i].reading;

		fast = fast || (r->seen && r->last_mc >= LGA_THERMAL_FAST_MC) || (r->missed != 0 && lga_thermal_expected(t, i));
	}
	return fast ? LGA_THERMAL_FAST_MS : LGA_THERMAL_SLOW_MS;
}

/*
 * One round: mc[i] is sensor i's temperature, THERMAL_NOT_READ_MC, LGA_THERMAL_OFF_MC or LGA_THERMAL_NOT_ASKED_MC. stop_mc lowers
 * every shutdown point to it and cut_mc the one where the phone is switched off at once; neither raises one, and 0 leaves them.
 */
static inline struct lga_thermal_verdict
lga_thermal_step(struct lga_thermal *t, const int32_t mc[LGA_THERMAL_SENSORS], int32_t stop_mc, int32_t cut_mc)
{
	struct lga_thermal_verdict v = { false, LGA_THERMAL_NOBODY, LGA_THERMAL_NOBODY, LGA_THERMAL_NOBODY, LGA_THERMAL_NOBODY,
		LGA_THERMAL_NOBODY, LGA_THERMAL_NOBODY };
	const int32_t cut = cut_mc != 0 && cut_mc < LGA_THERMAL_CUT_MC ? cut_mc : LGA_THERMAL_CUT_MC;
	uint32_t want = 0, stay = 0;

	for (uint32_t i = 0; i < LGA_THERMAL_SENSORS; i++) {
		const struct lga_thermal_sensor sensor = lga_thermal_sensor(i);
		struct thermal_reading *r = &t->s[i].reading;

		if (mc[i] == LGA_THERMAL_OFF_MC && i >= LGA_THERMAL_CORE_ZONES) {
			t->s[i].stay = t->s[i].at_stop = t->s[i].at_cut = 0;
			*r = (struct thermal_reading){ .rejected = r->rejected };
			continue;
		}
		if (mc[i] != LGA_THERMAL_NOT_ASKED_MC &&
		    thermal_reading_take(r, &sensor.range, mc[i] == LGA_THERMAL_OFF_MC ? THERMAL_NOT_READ_MC : mc[i])) {
			uint32_t level = thermal_level_at(sensor.trip_mc, LGA_THERMAL_LEVELS, mc[i], 0);
			const int32_t stop = lga_thermal_stop_at(&sensor, stop_mc);

			want = level > want ? level : want;
			t->s[i].stay = thermal_level_at(sensor.trip_mc, LGA_THERMAL_LEVELS, mc[i], sensor.hyst_mc);
			t->s[i].at_stop = stop != 0 && mc[i] >= stop ? t->s[i].at_stop + 1 : 0;
			t->s[i].at_cut = i < CPM_THERMAL_ZONES && mc[i] >= cut ? t->s[i].at_cut + 1 : 0;
		} else if (r->missed >= LGA_THERMAL_LOST_AFTER && sensor.trip_mc[1] != 0 && lga_thermal_expected(t, i)) {
			want = want > LGA_THERMAL_LOST_LEVEL ? want : LGA_THERMAL_LOST_LEVEL;
			t->s[i].stay = t->s[i].stay > LGA_THERMAL_LOST_LEVEL ? t->s[i].stay : LGA_THERMAL_LOST_LEVEL;
			v.lost = v.lost == LGA_THERMAL_NOBODY ? i : v.lost;
		}
		if (t->s[i].stay > stay) {
			stay = t->s[i].stay;
			v.cause = i;
		}
		if (i < CPM_THERMAL_ZONES && r->seen && r->missed == 0 &&
		    (v.hottest == LGA_THERMAL_NOBODY || r->last_mc > t->s[v.hottest].reading.last_mc)) {
			v.hottest = i;
		}
	}
	for (uint32_t i = 0; i < LGA_THERMAL_SENSORS; i++) {            /* (after the loop: every zone's reading is this round's) */
		const struct lga_thermal_sensor sensor = lga_thermal_sensor(i);

		if (t->s[i].at_stop >= LGA_THERMAL_STOP_AFTER && t->s[i].reading.missed == 0) {
			if (lga_thermal_sure(t, i, lga_thermal_stop_at(&sensor, stop_mc))) {
				v.stop = v.stop == LGA_THERMAL_NOBODY ? i : v.stop;
			} else {
				v.odd = i;
			}
		}
		if (t->s[i].at_cut >= LGA_THERMAL_CUT_AFTER && t->s[i].reading.missed == 0 &&
		    lga_thermal_agreed(t, i, LGA_THERMAL_CUT_WARM_MC)) {
			v.cut = v.cut == LGA_THERMAL_NOBODY ? i : v.cut;
		}
	}
	v.changed = thermal_ladder_step(&t->ladder, want, stay, LGA_THERMAL_HOLD, LGA_THERMAL_DWELL);
	v.cause = t->ladder.level != 0 ? v.cause : LGA_THERMAL_NOBODY;
	return v;
}

#endif /* HAKIOS_LGA_THERMAL_RULES_H */
