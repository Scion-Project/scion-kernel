/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's idle cores (Tensor G5), for hakios.idle_down.h: the first of the stock device tree's idle-states for each kind of
 * core, the one that switches off that core alone. Its PSCI is 1.0 and the numbers are in the extended format: bit 30, a power-down;
 * the lowest four bits, the core's own level. The deeper states, which take a cluster with them (0x40010033, 0x40020333), are not
 * used: docs/pixel10-idle.md, "What comes after".
 */
#ifndef HAKIOS_IDLE_LGA_H
#define HAKIOS_IDLE_LGA_H

#include "hakios.idle_down.h"

/* the chip's cores 0 and 1 are the little ones, 2 to 6 the middle ones, 7 the big one (the stock tree's /cpus). A core's number is
 * Aff1 of its MPIDR on the phone and Aff0 in QEMU, whose cores have no Aff1. */
static inline uint32_t
idle_lga_kind(uint32_t cpu, uint32_t phys_id)
{
	uint32_t core = (phys_id >> 8 & 0xff) != 0 ? phys_id >> 8 & 0xff : phys_id & 0xff;

	(void)cpu;
	return core < 2 ? 0 : core < 7 ? 1 : 2;
}

static const struct idle_down_soc idle_lga = {
	/* A phone nobody has tried this on: a core that does not come back is a hang, so each stops after 100 unless told otherwise. */
	.power_state = 0x40000003, .extended = true, .tries = 100, .nkinds = 3,
	.kinds = {
		{ "little", 132, 296, 3610 },
		{ "middle", 130, 274, 2720 },
		{ "big", 110, 413, 3950 },
	},
	.kind_of = idle_lga_kind,
};

#endif /* HAKIOS_IDLE_LGA_H */
