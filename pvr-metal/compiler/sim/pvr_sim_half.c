/* SPDX-License-Identifier: MIT-0 */
/* Sixteen-bit floats, without what a machine may or may not have for them. */
#include "pvr_sim_parts.h"

#include <math.h>

float
pvr_sim_from_half(uint16_t half)
{
	int exponent = half >> 10 & 31, mantissa = half & 0x3ff;
	float f;

	if (exponent == 31) {
		f = mantissa != 0 ? NAN : INFINITY;
	} else {
		f = exponent == 0 ? ldexpf((float)mantissa, -24) : ldexpf((float)(mantissa + 1024), exponent - 25);
	}
	return (half & 0x8000) != 0 ? -f : f;
}

uint16_t
pvr_sim_to_half(float f)
{
	uint16_t sign = signbit(f) ? 0x8000 : 0;
	int exponent;
	float a = fabsf(f);

	if (isnan(f)) {
		return 0x7e00;
	}
	if (a >= 65520.0f) {
		return (uint16_t)(sign | 0x7c00);
	}
	if (a < 0x1p-14f) {
		return (uint16_t)(sign | (uint16_t)nearbyintf(a * 0x1p24f));
	}
	a = nearbyintf(frexpf(a, &exponent) * 2048.0f);         /* 1024 to 2048: 2048 carries into the exponent */
	return (uint16_t)(sign | (uint16_t)((exponent + 14) * 1024 + (int)a - 1024));
}
