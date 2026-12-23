/* SPDX-License-Identifier: MIT-0 */
/*
 * How warm the Pixel 10 is in the hand, from the eight thermistors on its board. No sensor sits on the surface: Android works
 * it out, and it is that temperature and not the chip's that stock keeps down (docs/pixel10-thermal.md).
 *
 * The largest of five sums counts, each a share of every thermistor and a little more. The numbers are Android's own settings
 * for this phone, a plain text file of its vendor partition (the thermal service's "_charge" settings, read by a separate
 * reader). Android mixes a small neural network's estimate in; when that fails, and always from 55 C up, these sums decide
 * alone.
 *
 * What a broken thermistor does to it is this file's own. One has up to 53 hundredths of a sum, so it could hide a hot phone or
 * make a cool one look hot by itself. They sit on one board, so LGA_SKIN_APART_MC is the most that one is taken to be from the
 * seven others: a colder or a missing one counts as that much under the coldest of them (lga_skin_mc), and a hotter one, for
 * the shutdown alone, as that much over the hottest of them (lga_skin_sure_mc). Plain C; tools/lga_thermal_test.c.
 */
#ifndef HAKIOS_LGA_SKIN_H
#define HAKIOS_LGA_SKIN_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.thermal_reading.h"

#define LGA_SKIN_SUMS           5
#define LGA_SKIN_THERMISTORS    8
#define LGA_SKIN_APART_MC       10000

/* ntc_mc, here and below: the thermistors' millidegrees in the order of their channels, or THERMAL_NOT_READ_MC */
static inline bool
lga_skin_whole(const int32_t ntc_mc[LGA_SKIN_THERMISTORS])
{
	for (uint32_t i = 0; i < LGA_SKIN_THERMISTORS; i++) {
		if (ntc_mc[i] == THERMAL_NOT_READ_MC) {
			return false;
		}
	}
	return true;
}

/*
 * The surface. With one thermistor missing the sums only say how hot it is at the least: that is an answer from hot_mc up, and
 * under it there is none, as it would read as a cool phone. With two missing there is never one.
 */
static inline int32_t
lga_skin_mc(const int32_t ntc_mc[LGA_SKIN_THERMISTORS], int32_t hot_mc)
{
	static const struct { int16_t share[LGA_SKIN_THERMISTORS], more_mc; } sum[LGA_SKIN_SUMS] = {    /* thousandths; millidegrees */
		{ {  32, 193, 205,  93, 158, 276,  11,  31 }, 154 },
		{ {  21,   3, 122,  32, 160, 213, 443,   5 }, 147 },
		{ {  42, 202,  41, 445,  81,  10, 117,  62 }, 173 },
		{ { 120,  68,  35, 302, 107, 186, 109,  81 }, 155 },
		{ {   4,  42,  53, 153, 533, 106,  17,  91 }, 350 },
	};
	int32_t coldest = INT32_MAX, second = INT32_MAX, most = THERMAL_NOT_READ_MC;

	for (uint32_t i = 0; i < LGA_SKIN_THERMISTORS; i++) {   /* (a missing one is the coldest: THERMAL_NOT_READ_MC is) */
		if (ntc_mc[i] < coldest) {
			second = coldest;
			coldest = ntc_mc[i];
		} else if (ntc_mc[i] < second) {
			second = ntc_mc[i];
		}
	}
	if (second == THERMAL_NOT_READ_MC) {
		return THERMAL_NOT_READ_MC;
	}
	for (uint32_t s = 0; s < LGA_SKIN_SUMS; s++) {
		int64_t mc = 0;

		for (uint32_t i = 0; i < LGA_SKIN_THERMISTORS; i++) {
			const int32_t least = second - LGA_SKIN_APART_MC;

			mc += (int64_t)(ntc_mc[i] > least ? ntc_mc[i] : least) * sum[s].share[i];
		}
		mc = mc / 1000 + sum[s].more_mc;
		most = mc > most ? (int32_t)mc : most;
	}
	return coldest != THERMAL_NOT_READ_MC || most >= hot_mc ? most : THERMAL_NOT_READ_MC;
}

/*
 * The surface as at least two thermistors have it: what a shutdown may stand on. The last one, soc_therm, is no witness for the
 * others: beside the chip it is far hotter than they are as a matter of course. Its own share is small.
 */
static inline int32_t
lga_skin_sure_mc(const int32_t ntc_mc[LGA_SKIN_THERMISTORS])
{
	int32_t sure[LGA_SKIN_THERMISTORS], hottest = THERMAL_NOT_READ_MC, second = THERMAL_NOT_READ_MC;

	for (uint32_t i = 0; i < LGA_SKIN_THERMISTORS - 1; i++) {
		if (ntc_mc[i] > hottest) {
			second = hottest;
			hottest = ntc_mc[i];
		} else if (ntc_mc[i] > second) {
			second = ntc_mc[i];
		}
	}
	for (uint32_t i = 0; i < LGA_SKIN_THERMISTORS; i++) {
		sure[i] = ntc_mc[i] < second + LGA_SKIN_APART_MC ? ntc_mc[i] : second + LGA_SKIN_APART_MC;
	}
	return lga_skin_mc(sure, INT32_MIN);
}

#endif /* HAKIOS_LGA_SKIN_H */
