/* SPDX-License-Identifier: MIT-0 */
/*
 * The Exynos DECON driver's scan-out calls (hakios.exynos_dpu.c; stand-ins in drivers/core/hakios.stubs.c) that the
 * display core's Exynos table is made of (hakios.exynos_disp.c). The display service's own declarations of these and of
 * the rest of that driver's calls are in its sources.
 */
#ifndef HAKIOS_SCANOUT_H
#define HAKIOS_SCANOUT_H

#include <stdint.h>

int hakios_scanout_show(uint64_t phys, uint32_t rowbytes);     /* 0, or -1 and the picture as it was */
int hakios_scanout_latched(void);                               /* 1: the DECON reads what was last asked for */
uint32_t hakios_scanout_refreshes(void);                        /* the DECON's frame count; 0 until it has been probed */

#endif /* HAKIOS_SCANOUT_H */
