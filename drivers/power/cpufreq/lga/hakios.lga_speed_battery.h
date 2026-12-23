/* SPDX-License-Identifier: MIT-0 */
/*
 * Whether the battery can carry the Pixel 10's fastest CPU speeds, Android's own limits (lga_cpufreq=4). Until it says so step 4
 * goes no faster than step 3, the stock device tree's soft limits. A cell that is nearly empty, old or cold gives way under a
 * sudden load, and the phone goes out.
 *
 *   to get them    a gauge that answers, 50% or more, 3.8 V or more, 10 C or more, and less than 5.2 A drawn, for a minute on end
 *   to lose them   with the first report of under 40%, under 3.6 V, under 5 C or 5.2 A drawn, or without an answer
 *
 * One of these numbers is a fact: 5.2 A is the lower of the two battery currents at which stock begins to slow the phone down
 * (batoilo_trig_lvl of the stock device tree's google-mitigation, 5200; that the unit is mA is read off its size). All the others
 * are our choice, meant to be careful, and measured by nobody.
 *
 * What this cannot do: stock has a circuit that sees a peak of microseconds. The gauge is read every five seconds, and
 * hakios_battery_latest() gives its last report for two minutes, so a gauge that falls silent keeps the fast speeds that long. This
 * keeps a weak battery from being asked at all; it does not catch a peak out of a good one.
 *
 * Plain C; tools/lga_cpufreq_test.c.
 */
#ifndef HAKIOS_LGA_SPEED_BATTERY_H
#define HAKIOS_LGA_SPEED_BATTERY_H

#include <stdbool.h>
#include <stdint.h>

#define LGA_SPEED_GET_PERCENT           50
#define LGA_SPEED_KEEP_PERCENT          40
#define LGA_SPEED_GET_MV                3800
#define LGA_SPEED_KEEP_MV               3600
#define LGA_SPEED_GET_CENTI             1000    /* hundredths of a degree */
#define LGA_SPEED_KEEP_CENTI            500
#define LGA_SPEED_DRAWN_MA              5200    /* stock's */
#define LGA_SPEED_GOOD_MS               60000

/* what the gauge says */
struct lga_speed_charge {
	bool known;
	uint32_t percent, mv;
	int32_t ma;                             /* less than 0 while the battery gives */
	int32_t centi;
};

enum lga_speed_battery_why {
	LGA_SPEED_NO_GAUGE, LGA_SPEED_LOW, LGA_SPEED_SAGS, LGA_SPEED_COLD, LGA_SPEED_DRAWN, LGA_SPEED_NOT_YET, LGA_SPEED_ENOUGH
};

/* all zero: nothing known, not enough */
struct lga_speed_battery {
	enum lga_speed_battery_why why;
	uint32_t good_ms;
};

/* with what the gauge says now, ms after the last time */
static inline void
lga_speed_battery_look(struct lga_speed_battery *b, const struct lga_speed_charge *is, uint32_t ms)
{
	const bool has = b->why == LGA_SPEED_ENOUGH;

	if (!is->known) {
		b->why = LGA_SPEED_NO_GAUGE;
	} else if (is->percent < (has ? LGA_SPEED_KEEP_PERCENT : LGA_SPEED_GET_PERCENT)) {
		b->why = LGA_SPEED_LOW;
	} else if (is->mv < (has ? LGA_SPEED_KEEP_MV : LGA_SPEED_GET_MV)) {
		b->why = LGA_SPEED_SAGS;
	} else if (is->centi < (has ? LGA_SPEED_KEEP_CENTI : LGA_SPEED_GET_CENTI)) {
		b->why = LGA_SPEED_COLD;
	} else if (is->ma <= -LGA_SPEED_DRAWN_MA) {
		b->why = LGA_SPEED_DRAWN;
	} else if (!has) {
		b->good_ms += ms;
		b->why = b->good_ms >= LGA_SPEED_GOOD_MS ? LGA_SPEED_ENOUGH : LGA_SPEED_NOT_YET;
		return;
	}
	b->good_ms = 0;
}

#endif /* HAKIOS_LGA_SPEED_BATTERY_H */
