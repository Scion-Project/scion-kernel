/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's idle cores (Exynos 9810), for hakios.idle_down.h: the stock device tree's idle-states "bootcl-cpu-sleep" and
 * "nobootcl-cpu-sleep" (exynos9810-starlte_eur_open_26.dts, lines 4811 to 4833), both with arm,psci-suspend-param 0x10000. Its PSCI
 * is 0.1, which has the original format only. docs/ios27/CPU-IDLE.md, part (a).
 */
#ifndef HAKIOS_IDLE_EXYNOS9810_H
#define HAKIOS_IDLE_EXYNOS9810_H

#include "hakios.idle_down.h"

/* the kernel's cores 0 to 3 are the Cortex-A55s and 4 to 7 the M3s, which are cluster 0's in the MPIDR only by its MT bit */
static inline uint32_t
idle_exynos9810_kind(uint32_t cpu, uint32_t phys_id)
{
	(void)phys_id;
	return cpu < 4 ? 0 : 1;
}

static const struct idle_down_soc idle_exynos9810 = {
	.power_state = 0x10000, .extended = false, .tries = 0, .nkinds = 2,
	.kinds = {
		{ "A55", 70, 160, 2000 },
		{ "M3", 235, 220, 3500 },
	},
	.kind_of = idle_exynos9810_kind,
};

#endif /* HAKIOS_IDLE_EXYNOS9810_H */
