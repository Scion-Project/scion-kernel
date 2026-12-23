/* SPDX-License-Identifier: MIT-0 */
/*
 * What the phones' temperature drivers say, in the same words: a temperature as "41.2", and when one is worth a line in the
 * log. Out of the Galaxy S9's driver (drivers/power/exynos/thermal/hakios.exynos_tmu.c), for the Pixel 10's as well. Plain C but
 * for snprintf(), which the includer brings (<libkern/libkern.h> in the kernel, <stdio.h> on a computer).
 */
#ifndef HAKIOS_THERMAL_SAY_H
#define HAKIOS_THERMAL_SAY_H

#include <stddef.h>
#include <stdint.h>

/* millidegrees as degrees with one decimal */
static inline void
thermal_text(char *out, size_t size, int32_t mc)
{
	int32_t tenth = mc / 100, whole = tenth / 10, frac = tenth % 10;

	snprintf(out, size, "%s%d.%d", (tenth < 0 && whole == 0) ? "-" : "", (int)whole, (int)(frac < 0 ? -frac : frac));
}

/* a step each 5 degrees from 60 up, 0 under that: a higher one than before is worth a line */
static inline int
thermal_log_step(int32_t mc)
{
	return mc >= 60000 ? mc / 5000 : 0;
}

#endif /* HAKIOS_THERMAL_SAY_H */
