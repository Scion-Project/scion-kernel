/* SPDX-License-Identifier: MIT-0 */
/*
 * Which of the Pixel 10's cores are left alone at a thermal level. The one thing this kernel can lower by itself on this phone:
 * nothing here sets a clock (docs/pixel10-thermal.md). A core that is left alone gets no new work and idles; it is not switched
 * off.
 *
 * The largest cores go first: core 7 is the big one, 5 and 6 the next, 2 to 4 the middle ones, 0 and 1 the little ones (the
 * stock device tree's /cpus). A level is reached within a second at full load (docs/pixel10-thermal.md, "How fast it gets hot"),
 * so the first already rests the big core, the second the two beside it as well, and at the third two cores are left. The core the
 * kernel started on is never left alone, whichever it is, and two cores always work.
 * Plain C; tools/lga_thermal_test.c.
 */
#ifndef HAKIOS_LGA_THERMAL_CORES_H
#define HAKIOS_LGA_THERMAL_CORES_H

#include <stdint.h>

struct lga_thermal_core {
	uint8_t cpu;            /* the kernel's number, the bit in the mask */
	uint8_t core;           /* the chip's: 0 to 7 */
};

/* a core's number from its MPIDR: Aff1 on the phone, Aff0 in QEMU, whose cores have no Aff1 */
static inline uint8_t
lga_thermal_core_of(uint32_t mpidr)
{
	return (uint8_t)((mpidr >> 8 & 0xff) != 0 ? mpidr >> 8 & 0xff : mpidr & 0xff);
}

/* the scheduler's mask of the cores it may use: every bit but the resting ones' */
static inline uint32_t
lga_thermal_cores(uint32_t level, const struct lga_thermal_core *c, uint32_t n, uint8_t boot_cpu)
{
	uint32_t mask = UINT32_MAX, rest = level >= 3 ? 6 : level == 2 ? 3 : level;

	rest = n < 2 ? 0 : rest < n - 2 ? rest : n - 2;
	while (rest-- > 0) {
		const struct lga_thermal_core *largest = 0;

		for (uint32_t i = 0; i < n; i++) {
			if (c[i].cpu < 32 && c[i].cpu != boot_cpu && (mask & 1u << c[i].cpu) != 0 &&
			    (largest == 0 || c[i].core > largest->core)) {
				largest = &c[i];
			}
		}
		if (largest != 0) {
			mask &= ~(1u << largest->cpu);
		}
	}
	return mask;
}

#endif /* HAKIOS_LGA_THERMAL_CORES_H */
