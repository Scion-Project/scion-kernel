/* SPDX-License-Identifier: MIT-0 */
/* The whole-number instruction: s0 + s1, s0 * s2 + s1, comparisons and choices, sums and products up to 64 bits. */
#include "pvr_sim_parts.h"

static bool
pvr_sim_is_signed(uint32_t type)
{
	return (type & 1u) != 0;
}

/* an operand as a number: narrow types take the byte or the half `part` says; of a wide one this is the lower word */
static bool
pvr_sim_integer_operand(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t type, uint32_t part, uint64_t *out)
{
	unsigned bits = type >= PVR_TYPE_U64 ? 32u : 8u << (type >> 1), shift = bits < 32 ? part * bits : 0;
	uint32_t word;

	if (shift >= 32) {
		return pvr_sim_stop(sim, "a part of a word that it does not have");
	}
	if (!pvr_sim_get_bits(sim, bank, index, (bits == 32 ? UINT32_MAX : (1u << bits) - 1u) << shift, &word)) {
		return false;
	}
	word = word >> shift;
	if (bits < 32) {
		word &= (1u << bits) - 1u;
		if (pvr_sim_is_signed(type) && (word >> (bits - 1u) & 1u) != 0) {
			word |= ~((1u << bits) - 1u);
		}
	}
	*out = pvr_sim_is_signed(type) && type < PVR_TYPE_U64 ? (uint64_t)(int64_t)(int32_t)word : word;
	return true;
}

static uint64_t
pvr_sim_integer_modified(uint64_t v, uint32_t positive, uint32_t negated)
{
	v = positive != 0 && (int64_t)v < 0 ? 0u - v : v;
	return negated != 0 ? 0u - v : v;
}

static bool
pvr_sim_integer_compare(struct pvr_sim *sim, uint32_t how, bool with_sign, uint64_t a, uint64_t b, bool *out)
{
	bool less = with_sign ? (int64_t)a < (int64_t)b : a < b;

	switch (how) {
	case PVR_COMPARE_ZERO: *out = a == 0; return true;
	case PVR_COMPARE_GT_ZERO: *out = with_sign ? (int64_t)a > 0 : a != 0; return true;
	case PVR_COMPARE_GE_ZERO: *out = !with_sign || (int64_t)a >= 0; return true;
	case PVR_COMPARE_EQ: *out = a == b; return true;
	case PVR_COMPARE_GT: *out = !less && a != b; return true;
	case PVR_COMPARE_GE: *out = !less; return true;
	case PVR_COMPARE_NE: *out = a != b; return true;
	case PVR_COMPARE_LT: *out = less; return true;
	case PVR_COMPARE_LE: *out = less || a == b; return true;
	default: return pvr_sim_stop(sim, "a comparison that is not known");
	}
}

/* a number as wide as its type, the rest its sign: what a comparison of a result sees */
static uint64_t
pvr_sim_integer_cut(uint64_t v, uint32_t type)
{
	unsigned gone = 64u - (8u << (type >> 1));

	return pvr_sim_is_signed(type) ? (uint64_t)((int64_t)(v << gone) >> gone) : v << gone >> gone;
}

/* s0 to s3 as the sum and the comparison see them. One that has no part in either is not looked at */
static bool
pvr_sim_integer_operands(struct pvr_sim *sim, const uint32_t *f, uint64_t s[4])
{
	bool wide0 = f[PVR_S0_TYPE] >= PVR_TYPE_U64, wide1 = f[PVR_S1_TYPE] >= PVR_TYPE_U64, choice = f[PVR_OP] == PVR_INTEGER_SELECT;
	bool compares = (f[PVR_PRED] | f[PVR_CMP_ON]) != 0;
	uint64_t high;

	s[0] = s[1] = s[2] = s[3] = 0;
	if (!pvr_sim_integer_operand(sim, f[PVR_S0_BANK], f[PVR_S0], f[PVR_S0_TYPE], f[PVR_S0_PART], &s[0])) {
		return false;
	}
	if (wide0) {
		if (f[PVR_OP] != PVR_INTEGER_ADD || f[PVR_CMP_ON] != 0) {
			return pvr_sim_stop(sim, "a wide operand where there is no room for its upper word");
		}
		if (!pvr_sim_integer_operand(sim, f[PVR_S2_BANK], f[PVR_S2], PVR_TYPE_U32, 0, &high)) {
			return false;
		}
		s[0] |= high << 32;
	}
	if (((!choice && f[PVR_OP] != PVR_INTEGER_MUL) || (choice && compares && f[PVR_S3_ON] == 0 && f[PVR_CMP] > PVR_COMPARE_GE_ZERO)) &&
	    !pvr_sim_integer_operand(sim, f[PVR_S1_BANK], f[PVR_S1], f[PVR_S1_TYPE], f[PVR_S1_PART], &s[1])) {
		return false;
	}
	if (wide1) {
		if (compares || choice) {
			return pvr_sim_stop(sim, "a wide operand where there is no room for its upper word");
		}
		if (!pvr_sim_integer_operand(sim, f[PVR_S3_BANK], f[PVR_S3], PVR_TYPE_U32, 0, &high)) {
			return false;
		}
		s[1] |= high << 32;
	}
	if ((f[PVR_OP] == PVR_INTEGER_MUL || f[PVR_OP] == PVR_INTEGER_MAD) &&
	    !pvr_sim_integer_operand(sim, f[PVR_S2_BANK], f[PVR_S2], f[PVR_S2_TYPE], f[PVR_S2_PART], &s[2])) {
		return false;
	}
	if (f[PVR_S3_ON] != 0 && !pvr_sim_integer_operand(sim, f[PVR_S3_BANK], f[PVR_S3], f[PVR_S3_TYPE], 0, &s[3])) {
		return false;
	}
	s[0] = pvr_sim_integer_modified(s[0], f[PVR_S0_ABS], f[PVR_S0_NEG]);
	s[1] = pvr_sim_integer_modified(s[1], f[PVR_S1_ABS], f[PVR_S1_NEG]);
	s[2] = pvr_sim_integer_modified(s[2], f[PVR_S2_ABS], f[PVR_S2_NEG]);
	return true;
}

/* an operand as the result of a choice: the word as it lies in its register, whatever its type */
static bool
pvr_sim_integer_chosen(struct pvr_sim *sim, const uint32_t *f, uint32_t which, uint64_t first, uint64_t *out)
{
	static const enum pvr_field bank[4] = { PVR_S0_BANK, PVR_S1_BANK, PVR_S2_BANK, PVR_S3_BANK };
	uint32_t word;

	if (which == 0) {
		*out = first;
		return f[PVR_OP] == PVR_INTEGER_SELECT || pvr_sim_stop(sim, "a choice of the sum, which nobody has seen");
	}
	if (!pvr_sim_get(sim, f[bank[which]], f[bank[which] + 1], &word)) {
		return false;
	}
	*out = word;
	return true;
}

bool
pvr_sim_integer(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	uint32_t type = f[PVR_OP] == PVR_INTEGER_SELECT ? f[PVR_S0_TYPE] : f[PVR_DST_TYPE];
	uint64_t s[4], r, if_set, if_clear;
	bool compared;

	if (f[PVR_CMP] == PVR_COMPARE_PAIR) {
		return pvr_sim_pair(sim, in);
	}
	if ((f[PVR_X30] | f[PVR_X32] | f[PVR_X34]) != 0 || f[PVR_CMP_ON] > 1) {
		return pvr_sim_stop(sim, "a whole-number instruction with a field that is not known");
	}
	if (!pvr_sim_integer_operands(sim, f, s)) {
		return false;
	}
	switch (f[PVR_OP]) {
	case PVR_INTEGER_ADD: r = s[0] + s[1]; break;
	case PVR_INTEGER_MUL: r = s[0] * s[2]; break;
	case PVR_INTEGER_MAD: r = s[0] * s[2] + s[1]; break;
	case PVR_INTEGER_SELECT: r = s[0]; break;
	default: return pvr_sim_stop(sim, "a whole-number operation that is not known");
	}
	if ((f[PVR_PRED] | f[PVR_CMP_ON]) != 0) {
		if (f[PVR_S3_ON] == 0 && f[PVR_OP] != PVR_INTEGER_SELECT && f[PVR_CMP] > PVR_COMPARE_GE_ZERO) {
			return pvr_sim_stop(sim, "a sum is compared with nothing");
		}
		if (!pvr_sim_integer_compare(sim, f[PVR_CMP], pvr_sim_is_signed(type), pvr_sim_integer_cut(r, type),
		    f[PVR_S3_ON] != 0 ? s[3] : s[1], &compared)) {
			return false;
		}
		if (f[PVR_PRED] != 0 && !pvr_sim_set_predicate(sim, compared, false)) {
			return false;
		}
		if (f[PVR_CMP_ON] != 0) {
			if (!pvr_sim_integer_chosen(sim, f, f[PVR_IF_TRUE], r, &if_set) ||
			    !pvr_sim_integer_chosen(sim, f, f[PVR_IF_FALSE], r, &if_clear)) {
				return false;
			}
			r = compared ? if_set : if_clear;
		}
	}
	if (f[PVR_WRITES] == 0) {
		return (f[PVR_DST_BANK] | f[PVR_CHAIN_BANK]) == PVR_BANK_NONE ||
		    pvr_sim_stop(sim, "a result is not kept, and yet there is a register for it");
	}
	if (f[PVR_CHAIN_BANK] != PVR_BANK_NONE && f[PVR_DST_TYPE] < PVR_TYPE_U64) {
		return pvr_sim_stop(sim, "the upper word of a result that has none");
	}
	/* the lower word, then the upper one of a wide result to its place */
	if (f[PVR_DST_BANK] != PVR_BANK_NONE && !pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], (uint32_t)r, PVR_SIM_ARITHMETIC)) {
		return false;
	}
	switch (f[PVR_CHAIN_BANK]) {
	case PVR_BANK_NONE:
		return true;
	case PVR_BANK_NEXT:
		return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + 1u, (uint32_t)(r >> 32), PVR_SIM_ARITHMETIC);
	default:
		return pvr_sim_put(sim, f[PVR_CHAIN_BANK], f[PVR_CHAIN], (uint32_t)(r >> 32), PVR_SIM_ARITHMETIC);
	}
}
