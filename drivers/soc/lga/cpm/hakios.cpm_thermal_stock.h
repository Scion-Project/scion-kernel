/* SPDX-License-Identifier: MIT-0 */
/*
 * The Tensor G5's ten thermal zones as the Pixel 10's stock device tree has them: each zone's eight trip points and the
 * settings of its governor in the CPM. Data only, nothing is sent from here (hakios.cpm_thermal_set.h sends it, a zone at a
 * time, and nothing else; drivers/power/thermal/lga takes its own points from the same trips).
 *
 * From /thermal-zones and /tmu_thermal of the factory image CP3A.261005.005 (the same in both of its SoC trees), read for the
 * numbers. A zone's number is the CPM's own. Where the tree leaves a value out, it is the one Google's published module falls
 * back on (perf/thermal/thermal_tmu_helper.c: 60, 60, 50, 50, 2, 1; "gradual" when neither PI nor a table is asked for).
 *
 * One thing is not stock's: the BIG zone also asks for a table of temperatures and clocks, which this kernel does not have;
 * the bit for it is left out here, so that the CPM is not told to use a table nobody gave it.
 */
#ifndef _HAKIOS_CPM_THERMAL_STOCK_H_
#define _HAKIOS_CPM_THERMAL_STOCK_H_

#include <stdint.h>

#define CPM_THERMAL_ZONES               10
#define CPM_THERMAL_TRIPS               8

/* what a trip point is, in the CPM's numbers */
enum cpm_thermal_trip { CPM_TRIP_PASSIVE, CPM_TRIP_ACTIVE, CPM_TRIP_HOT, CPM_TRIP_CRITICAL };

/* the governor's parts, a bit each */
#define CPM_THERMAL_GRADUAL             0x01
#define CPM_THERMAL_PI                  0x02
#define CPM_THERMAL_HARD_LIMIT_PI       0x08
#define CPM_THERMAL_EARLY               0x10

struct cpm_thermal_stock {
	const char *name;
	uint8_t poll_ms, governor;
	uint8_t k_po, k_pu, k_i, early_k_p, irq_gain, timer_gain;       /* over, under, integral; early throttling's; two filters */
	uint8_t trip_c[CPM_THERMAL_TRIPS], hyst_c[CPM_THERMAL_TRIPS], type[CPM_THERMAL_TRIPS];  /* in the tree's order */
};

static const struct cpm_thermal_stock cpm_thermal_stock[CPM_THERMAL_ZONES] = {
#define A CPM_TRIP_ACTIVE
#define P CPM_TRIP_PASSIVE
#define H CPM_TRIP_HOT
#define PI_ALL (CPM_THERMAL_PI | CPM_THERMAL_HARD_LIMIT_PI | CPM_THERMAL_EARLY)
	{ "BIG", 5, PI_ALL, 68, 68, 50, 50, 2, 1,
	    { 20, 80, 85, 95, 97, 107, 102, 115 }, { 5, 5, 5, 5, 5, 2, 5, 3 }, { A, A, A, P, A, A, A, H } },
	{ "BIG_MID", 5, PI_ALL, 68, 68, 50, 50, 2, 1,
	    { 20, 80, 90, 100, 102, 107, 105, 115 }, { 5, 5, 5, 5, 5, 2, 5, 3 }, { A, A, A, P, A, A, A, H } },
	{ "MID", 5, PI_ALL, 36, 36, 58, 50, 2, 1,
	    { 20, 80, 90, 100, 102, 107, 105, 115 }, { 5, 5, 5, 5, 5, 2, 5, 3 }, { A, A, A, P, A, A, A, H } },
	{ "LITTLE", 5, PI_ALL, 60, 60, 20, 50, 2, 1,
	    { 20, 80, 97, 100, 102, 107, 105, 115 }, { 5, 5, 5, 5, 5, 1, 5, 3 }, { A, A, A, P, A, A, A, H } },
	{ "GPU", 25, CPM_THERMAL_PI | CPM_THERMAL_EARLY, 60, 60, 50, 50, 2, 1,
	    { 20, 80, 95, 100, 102, 107, 105, 115 }, { 5, 5, 4, 5, 5, 2, 5, 3 }, { A, A, P, P, A, A, A, H } },
	{ "TPU", 5, CPM_THERMAL_PI, 60, 60, 50, 50, 2, 1,
	    { 20, 80, 95, 100, 102, 107, 105, 115 }, { 5, 5, 4, 5, 5, 2, 5, 3 }, { A, A, P, P, A, A, A, H } },
	{ "AUR", 25, CPM_THERMAL_GRADUAL, 60, 60, 50, 50, 2, 1,
	    { 20, 80, 95, 100, 102, 107, 105, 115 }, { 5, 5, 4, 5, 5, 2, 5, 3 }, { A, A, P, P, A, A, A, H } },
	{ "ISP", 25, CPM_THERMAL_GRADUAL, 60, 60, 50, 50, 2, 1,
	    { 20, 70, 90, 95, 98, 102, 105, 115 }, { 5, 5, 5, 4, 98, 102, 105, 3 }, { A, A, P, P, A, A, A, H } },
	{ "MEM", 25, CPM_THERMAL_GRADUAL, 60, 60, 50, 50, 2, 1,
	    { 20, 70, 90, 95, 98, 102, 105, 115 }, { 5, 5, 5, 4, 98, 102, 105, 3 }, { P, P, P, P, P, P, P, H } },
	{ "AOC", 25, CPM_THERMAL_GRADUAL, 60, 60, 50, 50, 2, 1,
	    { 12, 70, 90, 95, 98, 102, 105, 115 }, { 5, 5, 5, 4, 98, 102, 105, 3 }, { A, P, P, P, P, P, P, H } },
#undef A
#undef P
#undef H
#undef PI_ALL
};

#endif /* _HAKIOS_CPM_THERMAL_STOCK_H_ */
