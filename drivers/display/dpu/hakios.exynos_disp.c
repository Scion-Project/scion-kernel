/* SPDX-License-Identifier: MIT-0 */
/*
 * The Exynos DECON (the Galaxy S9's and S8's display controller, hakios.exynos_dpu.c) as the display core's controller
 * (hakios.disp_core.h): the table that says how this SoC does what the core asks. The DECON sends frames by itself at the
 * panel's refresh, so there is nothing to start: a buffer shown is latched at the next refresh, and its frame count is
 * the refresh count. The driver itself is unchanged and is still what the display service sets up (probe, memory,
 * attach); this only puts its three per-frame calls behind the interface the Pixel 10's controller is behind too.
 *
 * Registered on a SoC with a DECON (its table has DECON_PA), and nowhere else.
 */

#include <stdint.h>
#include <kern/startup.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include "hakios.disp_core.h"
#include "hakios.scanout.h"

#define EXYNOS_PANEL_HZ         60u

static uint32_t
exynos_frames(void *ctx __unused)
{
	return hakios_scanout_refreshes();
}

static int
exynos_show(void *ctx __unused, uint64_t phys, uint32_t rowbytes)
{
	return hakios_scanout_show(phys, rowbytes);
}

static int
exynos_latched(void *ctx __unused)
{
	return hakios_scanout_latched();
}

static const struct hakios_disp_ops exynos_ops = {
	.name = "exynos-decon",
	.frames = exynos_frames,
	.show = exynos_show,
	.latched = exynos_latched,
};

__startup_func
static void
exynos_disp_init(void)
{
	if (HAKIOS_SOC_HAS(DECON_PA)) {
		(void)hakios_disp_register(&exynos_ops, NULL, EXYNOS_PANEL_HZ, 0);
	}
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, exynos_disp_init);
