/* SPDX-License-Identifier: MIT-0 */
/* Four numbers made into a texel, by the core's numbers for conversions (state/pvr_pixel.c has which goes with what). */
#include "pvr_sim_parts.h"

#include <math.h>

/* those that are not in enum pvr_conversion: only an image's pack word asks for them */
enum pvr_sim_pack_how {
	PVR_SIM_PACK_RAW = 0x00, PVR_SIM_PACK_RG11B10 = 0x0d, PVR_SIM_PACK_HALF = 0x0f, PVR_SIM_PACK_SNORM8 = 0x29,
	PVR_SIM_PACK_RGB10A2 = 0x37, PVR_SIM_PACK_565 = 0x3a, PVR_SIM_PACK_S16 = 0x44, PVR_SIM_PACK_S8 = 0x45,
	PVR_SIM_PACK_RGB10A2_WHOLE = 0x56, PVR_SIM_PACK_U16 = 0x57, PVR_SIM_PACK_U8 = 0x58,
};

static uint32_t
pvr_sim_pack_normal(uint32_t bits, unsigned width, bool with_sign)
{
	float f = pvr_sim_as_float(bits), least = with_sign ? -1.0f : 0.0f;

	f = isnan(f) ? 0.0f : fminf(fmaxf(f, least), 1.0f);
	return (uint32_t)(int32_t)rintf(f * (float)((1u << (width - with_sign)) - 1u)) & ((1u << width) - 1u);
}

/* whole numbers stop at the least and the most there is room for */
static uint32_t
pvr_sim_pack_whole(uint32_t bits, unsigned width, bool with_sign)
{
	int32_t most = (int32_t)(1u << (width - 1u)) - 1, number = (int32_t)bits;

	if (!with_sign) {
		return bits < 1u << width ? bits : (1u << width) - 1u;
	}
	number = number > most ? most : number < -most - 1 ? -most - 1 : number;
	return (uint32_t)number & ((1u << width) - 1u);
}

/* no sign, five bits of exponent and `mantissa` more; rounded down */
static uint32_t
pvr_sim_pack_small(uint32_t bits, unsigned mantissa)
{
	float f = pvr_sim_as_float(bits);

	if (isnan(f)) {
		return (32u << mantissa) - 1u;
	}
	if (f <= 0.0f) {
		return 0;
	}
	return (uint32_t)pvr_sim_to_half(f) >> (10u - mantissa);
}

static bool
pvr_sim_pack_one(uint32_t how, uint32_t bits, unsigned i, uint32_t *to, unsigned *width)
{
	*width = how == PVR_FLOAT_TO_UNORM8 || how == PVR_SIM_PACK_SNORM8 || how == PVR_SIM_PACK_S8 || how == PVR_SIM_PACK_U8 ? 8 : 16;
	switch (how) {
	case PVR_SIM_PACK_RAW: *width = 32; *to = bits; return true;
	case PVR_SIM_PACK_HALF: *to = pvr_sim_to_half(pvr_sim_as_float(bits)); return true;
	case PVR_FLOAT_TO_UNORM8:
	case PVR_FLOAT_TO_UNORM16: *to = pvr_sim_pack_normal(bits, *width, false); return true;
	case PVR_SIM_PACK_SNORM8:
	case PVR_FLOAT_TO_SNORM16: *to = pvr_sim_pack_normal(bits, *width, true); return true;
	case PVR_SIM_PACK_S8:
	case PVR_SIM_PACK_S16: *to = pvr_sim_pack_whole(bits, *width, true); return true;
	case PVR_SIM_PACK_U8:
	case PVR_SIM_PACK_U16: *to = pvr_sim_pack_whole(bits, *width, false); return true;
	case PVR_SIM_PACK_RGB10A2:
	case PVR_SIM_PACK_RGB10A2_WHOLE:
		*width = i < 3 ? 10 : 2;
		*to = how == PVR_SIM_PACK_RGB10A2 ? pvr_sim_pack_normal(bits, *width, false) : pvr_sim_pack_whole(bits, *width, false);
		return true;
	case PVR_SIM_PACK_565:
		*width = i == 3 ? 0 : i == 1 ? 6 : 5;
		*to = i == 3 ? 0 : pvr_sim_pack_normal(bits, *width, false);
		return true;
	case PVR_SIM_PACK_RG11B10:
		*width = i == 3 ? 0 : i == 2 ? 10 : 11;
		*to = i == 3 ? 0 : pvr_sim_pack_small(bits, *width - 5u);
		return true;
	default: return false;
	}
}

bool
pvr_sim_pack(struct pvr_sim *sim, uint32_t how, const uint32_t from[4], uint32_t to[4], uint32_t *words)
{
	unsigned at = 0;

	if ((how >> 9 & 0x7fu) != 0) {
		return pvr_sim_stop(sim, "a pack word with bits that are not known");
	}
	memset(to, 0, 4 * sizeof(to[0]));
	for (unsigned i = 0; i < 4; i++) {
		uint32_t which = how >> (16u + 4u * i) & 15u, bits;
		unsigned width;

		if (which > 3 || !pvr_sim_pack_one(how & 0x1ffu, from[which], i, &bits, &width)) {
			return pvr_sim_stop(sim, "a pack word that is not known");
		}
		if (width != 0) {
			to[at / 32u] |= bits << at % 32u;
		}
		at += width;
	}
	*words = (at + 31u) / 32u;
	return true;
}
