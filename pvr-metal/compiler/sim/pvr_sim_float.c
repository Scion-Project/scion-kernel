/* SPDX-License-Identifier: MIT-0 */
/* The floating-point instruction: s0 * s1 + s2 and what is left of it. */
#include "pvr_sim_parts.h"

#include <math.h>

/* the operand as it lies in the register, and as the sum sees it */
static bool
pvr_sim_float_operand(struct pvr_sim *sim, const uint32_t *f, enum pvr_field bank, uint32_t format, uint32_t *raw, float *out)
{
	if (!pvr_sim_get(sim, f[bank], f[bank + 1], raw)) {
		return false;
	}
	switch (format) {
	case PVR_FORMAT_HALF:
		*out = pvr_sim_from_half((uint16_t)*raw);
		return true;
	case PVR_FORMAT_HIGH_HALF:
		*out = pvr_sim_from_half((uint16_t)(*raw >> 16));
		return true;
	case PVR_FORMAT_FLOAT:
		*out = pvr_sim_as_float(*raw);
		return true;
	default:
		return pvr_sim_stop(sim, "a float format that is not known");
	}
}

static float
pvr_sim_modified(float f, uint32_t positive, uint32_t negated, uint32_t down)
{
	f = positive != 0 ? fabsf(f) : f;
	f = negated != 0 ? -f : f;
	return down != 0 ? floorf(f) : f;
}

static bool
pvr_sim_float_compare(struct pvr_sim *sim, uint32_t how, float a, float b, bool *out)
{
	switch (how) {
	case PVR_FLOAT_NE: *out = a != b; return true;
	case PVR_FLOAT_EQ: *out = a == b; return true;
	case PVR_FLOAT_NAN: *out = isnan(a) || isnan(b); return true;
	case PVR_FLOAT_INF: *out = isinf(a) || isinf(b); return true;
	case PVR_FLOAT_GT: *out = a > b; return true;
	case PVR_FLOAT_GE: *out = a >= b; return true;
	case PVR_FLOAT_LE: *out = a <= b; return true;
	case PVR_FLOAT_LT: *out = a < b; return true;
	default: return pvr_sim_stop(sim, "a float comparison that is not known");
	}
}

static bool
pvr_sim_float_put(struct pvr_sim *sim, const uint32_t *f, float r)
{
	uint32_t bits = pvr_sim_as_bits(r), old;

	if (f[PVR_DST_FMT] != PVR_FORMAT_FLOAT) {
		if (f[PVR_DST_FMT] > PVR_FORMAT_HIGH_HALF) {
			return pvr_sim_stop(sim, "a float format that is not known");
		}
		if (!pvr_sim_old(sim, f[PVR_DST_BANK], f[PVR_DST], &old)) {
			return false;
		}
		bits = pvr_sim_to_half(r);
		bits = f[PVR_DST_FMT] == PVR_FORMAT_HALF ? (old & 0xffff0000u) | bits : (old & 0xffffu) | bits << 16;
	}
	return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], bits, PVR_SIM_ARITHMETIC);
}

bool
pvr_sim_float(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	bool compared = false, writes = f[PVR_DST_BANK] != PVR_BANK_NONE, looks = f[PVR_CMP] != 0;
	uint32_t raw[3];
	float s[3], r = 0.0f;

	/* all three are read whatever the instruction does with them, and first */
	if (!pvr_sim_float_operand(sim, f, PVR_S0_BANK, f[PVR_S0_FMT], &raw[0], &s[0]) ||
	    !pvr_sim_float_operand(sim, f, PVR_S1_BANK, f[PVR_S1_FMT], &raw[1], &s[1]) ||
	    !pvr_sim_float_operand(sim, f, PVR_S2_BANK, f[PVR_S2_FMT], &raw[2], &s[2])) {
		return false;
	}
	s[0] = pvr_sim_modified(s[0], f[PVR_S0_ABS], f[PVR_S0_NEG], f[PVR_S0_FLOOR]);
	s[1] = pvr_sim_modified(s[1], f[PVR_S1_ABS], 0, 0);
	s[2] = pvr_sim_modified(s[2], f[PVR_S2_ABS], f[PVR_S2_NEG], f[PVR_S2_FLOOR]);

	switch (f[PVR_OP]) {
	case PVR_FLOAT_MAD: r = fmaf(s[0], s[1], s[2]); break;
	case PVR_FLOAT_MUL: r = s[0] * s[1]; break;
	case PVR_FLOAT_ADD: r = s[0] + s[2]; break;
	case PVR_FLOAT_MOVE: r = s[2]; break;
	case PVR_FLOAT_DDX:
	case PVR_FLOAT_DDY:
		if (f[PVR_S0_FMT] != PVR_FORMAT_FLOAT || (f[PVR_S0_ABS] | f[PVR_S0_NEG] | f[PVR_S0_FLOOR]) != 0) {
			return pvr_sim_stop(sim, "a slope of something that is not known");
		}
		r = sim->slope[0][f[PVR_OP] == PVR_FLOAT_DDY];
		break;
	case PVR_FLOAT_FRACT: r = s[0] - floorf(s[0]); break;
	case PVR_FLOAT_COMPARE: looks = true; r = s[0]; break;
	case PVR_FLOAT_SELECT:
		if (!pvr_sim_predicate(sim, true, &compared)) {
			return false;
		}
		r = compared ? s[2] : s[0];
		break;
	case PVR_FLOAT_MINMAX:
		if (f[PVR_CMP] == 2 && f[PVR_CMP_TO] == 1) {
			r = fminf(s[0], s[2]);
		} else if (f[PVR_CMP] == 3 && f[PVR_CMP_TO] == 1) {
			r = fmaxf(s[0], s[2]);
		} else if (f[PVR_CMP] == 7 && f[PVR_CMP_TO] == 3) {
			r = s[0] >= s[2] ? 1.0f : 0.0f;
		} else {
			return pvr_sim_stop(sim, "a float comparison that is not known");
		}
		looks = false;
		break;
	default:
		return pvr_sim_stop(sim, "a float operation that is not known");
	}
	if (f[PVR_SAT] != 0) {
		r = r >= 0.0f ? fminf(r, 1.0f) : 0.0f;          /* what is not a number becomes 0 */
	}
	if (looks && f[PVR_OP] != PVR_FLOAT_MINMAX) {
		/* a comparison of its own, or one of what this instruction made */
		if (!pvr_sim_float_compare(sim, f[PVR_CMP], f[PVR_OP] == PVR_FLOAT_COMPARE ? s[0] : r,
		    f[PVR_OP] == PVR_FLOAT_COMPARE ? s[2] : 0.0f, &compared) || !pvr_sim_set_predicate(sim, compared, true)) {
			return false;
		}
	}
	/* the chain gets an operand as it was in its register */
	if (f[PVR_CHAIN_BANK] != PVR_BANK_NONE &&
	    (f[PVR_CHAIN_OP] > 2 ? !pvr_sim_stop(sim, "a chain that is not known") :
	    !pvr_sim_put(sim, f[PVR_CHAIN_BANK], f[PVR_CHAIN], raw[f[PVR_CHAIN_OP]], PVR_SIM_ARITHMETIC))) {
		return false;
	}
	/* a move leaves the bits alone, which matters for numbers that are none */
	if (writes && f[PVR_DST_FMT] == PVR_FORMAT_FLOAT && f[PVR_SAT] == 0) {
		if (f[PVR_OP] == PVR_FLOAT_MOVE && f[PVR_S2_FMT] == PVR_FORMAT_FLOAT && (f[PVR_S2_ABS] | f[PVR_S2_NEG] | f[PVR_S2_FLOOR]) == 0) {
			return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], raw[2], PVR_SIM_ARITHMETIC);
		}
		if (f[PVR_OP] == PVR_FLOAT_SELECT && (f[PVR_S0_FMT] & f[PVR_S2_FMT]) == PVR_FORMAT_FLOAT &&
		    (f[PVR_S0_ABS] | f[PVR_S0_NEG] | f[PVR_S0_FLOOR] | f[PVR_S2_ABS] | f[PVR_S2_NEG] | f[PVR_S2_FLOOR]) == 0) {
			return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], compared ? raw[2] : raw[0], PVR_SIM_ARITHMETIC);
		}
	}
	return !writes || pvr_sim_float_put(sim, f, r);
}
