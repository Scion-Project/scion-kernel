/* SPDX-License-Identifier: MIT-0 */
/*
 * How fast the Pixel 10's CPU may go right now. Under full load the chip has gone from 40 to 103 C in two seconds
 * (docs/pixel10-thermal.md), so the ceiling follows the temperature long before the thermal driver's first level at 85 C:
 *
 *   under 60 C              the limit of the step asked for (hakios.lga_cpufreq.c)
 *   60 to 80 C              in a straight line down to the floor, the lowest useful speed
 *   from 80 C               the floor
 *   thermal pressure 1      the safe speed at most; 2 and 3: the floor. Whatever the temperature
 *   no temperature to go by the safe speed at most: no driver, a reading that is none, or none newer than half a second
 *
 * It falls at once and rises one step at a time, only with a new reading that allows it. So a sensor that stops answering while
 * the chip is hot never raises it. The CPM lowers the clocks by itself too: for a second after it said so nothing rises, and a
 * register found at a slower level than the one written there is the new ceiling, not something to write over.
 *
 * The temperatures and the pressure are the thermal driver's (drivers/power/thermal/lga), which also rests cores and shuts the
 * phone down; this never does either.
 *
 * Plain C; tools/lga_cpufreq_test.c.
 */
#ifndef HAKIOS_LGA_SPEED_CEILING_H
#define HAKIOS_LGA_SPEED_CEILING_H

#include "hakios.lga_speed_table.h"

#define LGA_SPEED_WARM_MC       60000
#define LGA_SPEED_HOT_MC        80000
#define LGA_SPEED_COLDEST_MC    0               /* the CPM gives whole degrees from 0 up: less is no temperature */
#define LGA_SPEED_OLD_MS        500
#define LGA_SPEED_HOLD_MS       1000

/* what the thermal driver says, and the CPM's own count of its interventions */
struct lga_speed_heat {
	bool known;                             /* there is a driver that gives both */
	int32_t max_mc, pressure;
	int32_t reads;                          /* moves with each new reading */
	uint32_t caps;                          /* moves when the CPM lowers a clock by itself */
};

enum lga_speed_why { LGA_SPEED_BLIND, LGA_SPEED_COOL, LGA_SPEED_WARM, LGA_SPEED_PRESSED, LGA_SPEED_HOT };

struct lga_speed_ceiling {
	bool began;
	int32_t reads;
	uint32_t caps, old_ms, hold_ms;
	enum lga_speed_why why;
	bool may_rise;                          /* in this window */
	uint32_t place[LGA_SPEED_CLUSTERS];     /* of the ceiling in each cluster's speeds */
};

/* once a window, before lga_speed_ceiling_of(): what the ceiling is made of now */
static inline void
lga_speed_ceiling_look(struct lga_speed_ceiling *c, const struct lga_speed_heat *h, uint32_t window_ms)
{
	const bool fresh = c->began && h->known && h->reads != c->reads;

	if (!c->began) {
		c->old_ms = LGA_SPEED_OLD_MS;   /* the first reading may be an old one: the next that comes counts */
		c->caps = h->caps;
	}
	c->began = true;
	c->reads = h->reads;
	c->old_ms = fresh ? 0 : c->old_ms < LGA_SPEED_OLD_MS ? c->old_ms + window_ms : c->old_ms;
	c->hold_ms = h->caps != c->caps ? LGA_SPEED_HOLD_MS : c->hold_ms > window_ms ? c->hold_ms - window_ms : 0;
	c->caps = h->caps;
	if (h->known && (h->pressure >= 2 || h->max_mc >= LGA_SPEED_HOT_MC)) {
		c->why = LGA_SPEED_HOT;         /* even when it is old: nothing newer says otherwise */
	} else if (!h->known || h->max_mc < LGA_SPEED_COLDEST_MC || c->old_ms >= LGA_SPEED_OLD_MS) {
		c->why = LGA_SPEED_BLIND;
	} else if (h->pressure != 0) {
		c->why = LGA_SPEED_PRESSED;
	} else {
		c->why = h->max_mc > LGA_SPEED_WARM_MC ? LGA_SPEED_WARM : LGA_SPEED_COOL;
	}
	c->may_rise = fresh && c->hold_ms == 0 && c->why != LGA_SPEED_BLIND;
}

/* a cluster's highest speed for this temperature, in kHz: between its floor and limit, which is no less than the floor */
static inline uint32_t
lga_speed_for_heat(const struct lga_speed_cluster *cl, uint32_t limit, enum lga_speed_why why, int32_t max_mc)
{
	uint32_t khz = limit;

	if (why == LGA_SPEED_HOT) {
		return cl->floor_khz;
	}
	if (why != LGA_SPEED_BLIND && max_mc > LGA_SPEED_WARM_MC) {
		khz = cl->floor_khz + (uint32_t)((uint64_t)(limit - cl->floor_khz) * (uint32_t)(LGA_SPEED_HOT_MC - max_mc) /
		    (LGA_SPEED_HOT_MC - LGA_SPEED_WARM_MC));
	}
	return (why == LGA_SPEED_BLIND || why == LGA_SPEED_PRESSED) && khz > cl->safe_khz ? cl->safe_khz : khz;
}

/* where a cluster's ceiling begins, before anything is known */
static inline void
lga_speed_ceiling_begin(struct lga_speed_ceiling *c, uint32_t cluster, const struct lga_speeds *s, uint32_t limit)
{
	c->place[cluster] = lga_speeds_at_most(s, lga_speed_for_heat(&lga_speed_cluster[cluster], limit, LGA_SPEED_BLIND, 0));
}

/* the place of a cluster's ceiling in this window, once a window */
static inline uint32_t
lga_speed_ceiling_of(struct lga_speed_ceiling *c, uint32_t cluster, const struct lga_speeds *s, uint32_t limit, int32_t max_mc)
{
	const uint32_t to = lga_speeds_at_most(s, lga_speed_for_heat(&lga_speed_cluster[cluster], limit, c->why, max_mc));

	if (to >= c->place[cluster]) {
		c->place[cluster] = to;
	} else if (c->may_rise) {
		c->place[cluster]--;
	}
	return c->place[cluster];
}

/* a cluster's register held a slower level than the one last written there: whoever did that has the last word */
static inline void
lga_speed_ceiling_lowered(struct lga_speed_ceiling *c, uint32_t cluster, uint32_t place)
{
	if (place > c->place[cluster]) {
		c->place[cluster] = place;
	}
	c->hold_ms = LGA_SPEED_HOLD_MS;
	c->may_rise = false;
}

#endif /* HAKIOS_LGA_SPEED_CEILING_H */
