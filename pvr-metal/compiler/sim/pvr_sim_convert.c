/* SPDX-License-Identifier: MIT-0 */
/* Formats turned into one another, and the functions a table in the core answers: both by its slow unit. */
#include "pvr_sim_parts.h"

#include <math.h>

static uint32_t
pvr_sim_clamped(float f, float least, float most)
{
	double d = isnan(f) ? 0.0 : (double)f;

	d = d < (double)least ? (double)least : d > (double)most ? (double)most : d;
	return (uint32_t)(int64_t)d;
}

static uint32_t
pvr_sim_norm(float f, float least, float steps)
{
	f = isnan(f) ? 0.0f : fminf(fmaxf(f, least), 1.0f);
	return (uint32_t)(int32_t)rintf(f * steps);
}

/* one register in, one out */
static bool
pvr_sim_convert_word(struct pvr_sim *sim, uint32_t how, uint32_t word, uint32_t *out)
{
	float f = pvr_sim_as_float(word);

	switch (how) {
	case PVR_FLOAT_TO_S32:
		*out = f >= 0x1p31f ? INT32_MAX : pvr_sim_clamped(f, -0x1p31f, 0x1p31f);
		return true;
	case PVR_FLOAT_TO_U32:
		*out = f >= 0x1p32f ? UINT32_MAX : pvr_sim_clamped(f, 0.0f, 0x1p32f);
		return true;
	case PVR_S32_TO_FLOAT: *out = pvr_sim_as_bits((float)(int32_t)word); return true;
	case PVR_U32_TO_FLOAT: *out = pvr_sim_as_bits((float)word); return true;
	case PVR_S8_TO_FLOAT: *out = pvr_sim_as_bits((float)(int8_t)word); return true;
	case PVR_U8_TO_FLOAT: *out = pvr_sim_as_bits((float)(uint8_t)word); return true;
	case PVR_U16_TO_FLOAT: *out = pvr_sim_as_bits((float)(uint16_t)word); return true;
	default: return pvr_sim_stop(sim, "a conversion that is not known");
	}
}

/* what an image's texels are, in a register: four numbers into as many registers as a texel needs. The rest is not known */
static bool
pvr_sim_convert_packed(struct pvr_sim *sim, const uint32_t *f)
{
	uint32_t how, from[4], to[4], words;

	if (f[PVR_N_BANK] != PVR_BANK_NUMBER || f[PVR_N] != 4 || f[PVR_X16] != PVR_BANK_NUMBER ||
	    (f[PVR_X10] | f[PVR_X11] | f[PVR_X17] | f[PVR_X22]) != 0) {
		return pvr_sim_stop(sim, "a conversion with a field that is not known");
	}
	if (!pvr_sim_get(sim, f[PVR_FMT_BANK], f[PVR_FMT], &how)) {
		return false;
	}
	for (uint32_t i = 0; i < 4; i++) {
		if (!pvr_sim_get(sim, f[PVR_SRC_BANK], f[PVR_SRC] + i, &from[i])) {
			return false;
		}
	}
	if (!pvr_sim_pack(sim, how, from, to, &words)) {
		return false;
	}
	for (uint32_t i = 0; i < 4; i++) {
		if (!pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + i, i < words ? to[i] : 0xa5c396e1u, PVR_SIM_SLOW)) {
			return false;
		}
	}
	return true;
}

bool
pvr_sim_convert(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	uint32_t n = f[PVR_N], word, packed = 0;

	if (f[PVR_SRC_BANK] == PVR_BANK_COEFFICIENT) {
		return pvr_sim_plane(sim, in);
	}
	if (f[PVR_FMT_BANK] == PVR_BANK_SHARED) {
		return pvr_sim_convert_packed(sim, f);
	}
	if (f[PVR_FMT_BANK] != PVR_BANK_NUMBER || f[PVR_N_BANK] != PVR_BANK_NUMBER || n < 1 || n > 4 || f[PVR_X16] != PVR_BANK_NUMBER ||
	    (f[PVR_X10] | f[PVR_X11] | f[PVR_X17] | f[PVR_X22]) != 0) {
		return pvr_sim_stop(sim, "a conversion with a field that is not known");
	}
	switch (f[PVR_FMT]) {
	case PVR_FLOAT_TO_UNORM8:
	case PVR_FLOAT_TO_UNORM16:
	case PVR_FLOAT_TO_SNORM16:
		for (uint32_t i = 0; i < n; i++) {
			unsigned bits = f[PVR_FMT] == PVR_FLOAT_TO_UNORM8 ? 8 : 16;
			float from;

			if (i * bits >= 32 || !pvr_sim_get(sim, f[PVR_SRC_BANK], f[PVR_SRC] + i, &word)) {
				return pvr_sim_stop(sim, "more is packed than fits");
			}
			from = pvr_sim_as_float(word);
			word = f[PVR_FMT] == PVR_FLOAT_TO_SNORM16 ? pvr_sim_norm(from, -1.0f, 32767.0f) :
			    pvr_sim_norm(from, 0.0f, bits == 8 ? 255.0f : 65535.0f);
			packed |= (word & ((1u << bits) - 1u)) << (i * bits);
		}
		return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], packed, PVR_SIM_SLOW);
	case PVR_UNORM8_TO_FLOAT:
		if (!pvr_sim_get(sim, f[PVR_SRC_BANK], f[PVR_SRC], &packed)) {
			return false;
		}
		for (uint32_t i = 0; i < n; i++) {
			if (!pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + i,
			    pvr_sim_as_bits((float)(packed >> i * 8 & 0xffu) / 255.0f), PVR_SIM_SLOW)) {
				return false;
			}
		}
		return true;
	default:
		return n != 1 ? pvr_sim_stop(sim, "a conversion of more than one number that is not known") :
		    pvr_sim_get(sim, f[PVR_SRC_BANK], f[PVR_SRC], &word) && pvr_sim_convert_word(sim, f[PVR_FMT], word, &word) &&
		    pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], word, PVR_SIM_SLOW);
	}
}

bool
pvr_sim_math(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	uint32_t word;
	float x, r;

	if ((f[PVR_X11] | f[PVR_X12] | f[PVR_DST_FMT]) != 0) {
		return pvr_sim_stop(sim, "a function with a field that is not known");
	}
	if (!pvr_sim_get(sim, f[PVR_SRC_BANK], f[PVR_SRC], &word)) {
		return false;
	}
	x = pvr_sim_as_float(word);
	x = f[PVR_SRC_ABS] != 0 ? fabsf(x) : x;
	switch (f[PVR_FN]) {
	case PVR_MATH_RCP: r = 1.0f / x; break;
	case PVR_MATH_RSQRT: r = 1.0f / sqrtf(x); break;
	case PVR_MATH_LOG2: r = log2f(x); break;
	case PVR_MATH_EXP2: r = exp2f(x); break;
	case PVR_MATH_SIN: r = sinf(x); break;
	case PVR_MATH_COS: r = cosf(x); break;
	case PVR_MATH_ATAN: r = atanf(x); break;
	default: return pvr_sim_stop(sim, "a function that is not known");
	}
	return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], pvr_sim_as_bits(r), PVR_SIM_SLOW);
}
