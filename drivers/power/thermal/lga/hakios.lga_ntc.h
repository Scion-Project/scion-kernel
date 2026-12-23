/* SPDX-License-Identifier: MIT-0 */
/*
 * A thermistor of the Pixel 10's board, from the register the CPM hands out to degrees. The register is a share of 65536: how
 * much of the supply is left over the thermistor, with a fixed resistor in series. It falls as the thermistor warms up.
 *
 *   share / 65536 = R / (R + 49.9 kOhm)        R = 100 kOhm * exp(4250 * (1 / T - 1 / 298.15 K))
 *
 * The three constants are a fit, not a data sheet: a common 100 kOhm part with a common series resistor, checked against eight
 * pairs of register and temperature in Google's GPL-2.0 module (perf/thermal, facts), all met to within a degree
 * (tools/lga_thermal_test.c, which also makes the table below again). No table was copied. Not checked on a phone.
 */
#ifndef HAKIOS_LGA_NTC_H
#define HAKIOS_LGA_NTC_H

#include <stdint.h>
#include "hakios.thermal_reading.h"

#define LGA_NTC_FIRST_C         (-25)
#define LGA_NTC_STEP_C          5
#define LGA_NTC_POINTS          33

/* the formula at -25 C, -20 C ... 135 C */
static const uint16_t lga_ntc_share[LGA_NTC_POINTS] = {
	63737, 63040, 62131, 60967, 59509, 57723, 55584, 53087, 50247, 47104, 43720, 40175, 36561, 32970, 29487, 26180, 23102,
	20284, 17741, 15473, 13470, 11714, 10184, 8856, 7708, 6717, 5862, 5124, 4489, 3940, 3467, 3057, 2702,
};

/* millidegrees; THERMAL_NOT_READ_MC for a share off either end: nothing connected, or a short, is not a temperature */
static inline int32_t
lga_ntc_mc(uint16_t share)
{
	for (uint32_t i = 1; i < LGA_NTC_POINTS; i++) {
		int32_t cold = lga_ntc_share[i - 1], warm = lga_ntc_share[i];

		if (share <= cold && share >= warm) {
			return (LGA_NTC_FIRST_C + LGA_NTC_STEP_C * (int32_t)(i - 1)) * 1000 +
			       (cold - share) * LGA_NTC_STEP_C * 1000 / (cold - warm);
		}
	}
	return THERMAL_NOT_READ_MC;
}

#endif /* HAKIOS_LGA_NTC_H */
