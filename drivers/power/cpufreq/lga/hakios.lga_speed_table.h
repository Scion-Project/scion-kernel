/* SPDX-License-Identifier: MIT-0 */
/*
 * The four clock domains of the Pixel 10's CPU (Tensor G5) and their speeds. The speeds come from the chip (the CPM's tables,
 * drivers/soc/lga/cpm/hakios.cpm_speed.h), never from here, because two revisions of it differ; here is what a table has to look
 * like to be believed, and the limits it is used within.
 *
 *   domain  the CPM's name  cores  what they are
 *   0       cpu0            0, 1   little (Cortex-A520)
 *   1       cpu1g0          2-4    mid (Cortex-A725)
 *   2       cpu1g1          5, 6   mid (Cortex-A725)
 *   3       cpu2            7      big (Cortex-X4)
 *
 * Sources: the phone's stock device tree (CP3A.261005.005): the cores' cpufreq-clk-domain and dvfs-helper-domain-name; floor and
 * normal are its vote_manager's soft_min_freq and soft_max_freq. most is the highest speed Android itself allows in normal use
 * (the stock vendor image's powerhint.json, read by p10-reader), and safe is our choice: docs/pixel10-cpu-speed.md, "The ceiling".
 *
 * Plain C; tools/lga_cpufreq_test.c.
 */
#ifndef HAKIOS_LGA_SPEED_TABLE_H
#define HAKIOS_LGA_SPEED_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.cpm_speed.h"

#define LGA_SPEED_CLUSTERS      4
#define LGA_SPEED_LEAST_MHZ     100             /* a CPU's step outside these two is no step */
#define LGA_SPEED_MOST_MHZ      4500

struct lga_speed_cluster {
	const char *name;                       /* the CPM's */
	uint8_t first, cores;                   /* the chip's numbers of its cores */
	uint32_t floor_khz, safe_khz, normal_khz, most_khz;
};

static const struct lga_speed_cluster lga_speed_cluster[LGA_SPEED_CLUSTERS] = {
	{ "cpu0",   0, 2, 422000, 1200000, 1632000, 2246000 },
	{ "cpu1g0", 2, 3, 499000, 1200000, 1785000, 3052000 },
	{ "cpu1g1", 5, 2, 499000, 1200000, 1785000, 3052000 },
	{ "cpu2",   7, 1, 614000, 1200000, 2073000, 3782000 },
};

/* the usable steps alone, fastest first, each with the level the hardware knows it by */
struct lga_speeds {
	uint32_t n;
	uint32_t khz[CPM_SPEED_STEPS];
	uint8_t level[CPM_SPEED_STEPS];
};

/* the cluster a core belongs to; LGA_SPEED_CLUSTERS: none */
static inline uint32_t
lga_speed_cluster_of(uint32_t core)
{
	uint32_t c = 0;

	while (c < LGA_SPEED_CLUSTERS && (core < lga_speed_cluster[c].first || core >= lga_speed_cluster[c].first + lga_speed_cluster[c].cores)) {
		c++;
	}
	return c;
}

/* NULL, or why the table is not believed: nothing may then be written for its cluster */
static inline const char *
lga_speeds_from(const struct cpm_speed_table *t, struct lga_speeds *s)
{
	s->n = 0;
	if (!t->found) {
		return "the CPM has no clock domain of that name";
	}
	for (uint32_t i = 0; i < t->steps && i < CPM_SPEED_STEPS; i++) {
		const uint32_t mhz = t->step[i].mhz;

		if (!t->step[i].usable) {
			continue;
		}
		if (mhz < LGA_SPEED_LEAST_MHZ || mhz > LGA_SPEED_MOST_MHZ) {
			return "a step of it is no CPU's speed";
		}
		if (s->n != 0 && mhz * 1000 >= s->khz[s->n - 1]) {
			return "its steps are not in order, the fastest first";
		}
		s->khz[s->n] = mhz * 1000;
		s->level[s->n++] = (uint8_t)i;
	}
	return s->n >= 2 ? NULL : "it has no two usable steps";
}

/* the place of the fastest speed that is not over khz; the slowest when every one is */
static inline uint32_t
lga_speeds_at_most(const struct lga_speeds *s, uint32_t khz)
{
	uint32_t i = 0;

	while (i + 1 < s->n && s->khz[i] > khz) {
		i++;
	}
	return i;
}

/* the place of the slowest speed that is not under khz; the fastest when every one is */
static inline uint32_t
lga_speeds_at_least(const struct lga_speeds *s, uint32_t khz)
{
	uint32_t i = s->n - 1;

	while (i > 0 && s->khz[i] < khz) {
		i--;
	}
	return i;
}

/* the place of what a domain's register holds; s->n: no usable step of the table */
static inline uint32_t
lga_speeds_place(const struct lga_speeds *s, uint32_t reg)
{
	uint32_t i = 0;

	while (i < s->n && s->level[i] != reg) {
		i++;
	}
	return i;
}

#endif /* HAKIOS_LGA_SPEED_TABLE_H */
