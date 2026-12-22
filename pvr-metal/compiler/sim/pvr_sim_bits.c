/* SPDX-License-Identifier: MIT-0 */
/*
 * The logic instruction. Up to four words go in: a mask or an operand, an operand that may be shifted left or turned
 * end for end, and two more. PVR_LUT holds the answer for each combination of their bits, and what comes out can be
 * shifted right. A field that names a number to shift by, or a mask's width or place, names a byte of an operand.
 */
#include "pvr_sim_parts.h"

struct pvr_sim_bits_operands {
	uint32_t bank[4], index[4];
};

static bool
pvr_sim_bits_operand(struct pvr_sim *sim, const struct pvr_sim_bits_operands *s, unsigned n, uint32_t *out)
{
	return pvr_sim_get(sim, s->bank[n], s->index[n], out);
}

/* five bits out of a byte: which operand is in the upper two bits of `which`, which byte in the lower two */
static bool
pvr_sim_bits_number(struct pvr_sim *sim, const struct pvr_sim_bits_operands *s, uint32_t which, uint32_t *out)
{
	unsigned n = which >> 2 & 3u, shift = (which & 3u) * 8u;
	uint32_t word;

	if (n == PVR_BITS_NOTHING >> 2) {
		*out = 0;
		return true;
	}
	if (!pvr_sim_get_bits(sim, s->bank[n], s->index[n], 31u << shift, &word)) {
		return false;
	}
	*out = word >> shift & 31u;
	return true;
}

static uint32_t
pvr_sim_reversed(uint32_t v)
{
	uint32_t r = 0;

	for (unsigned i = 0; i < 32; i++) {
		r |= (v >> i & 1u) << (31u - i);
	}
	return r;
}

/* enum pvr_count */
static bool
pvr_sim_bits_count(struct pvr_sim *sim, uint32_t how, uint32_t v, uint32_t *out)
{
	uint32_t n = 0;

	switch (how) {
	case PVR_COUNT_SET:
		for (; v != 0; v &= v - 1u) {
			n++;
		}
		break;
	case PVR_COUNT_TOP:
	case PVR_COUNT_ABOVE:
		while (n < 32 && (v >> (31u - n) & 1u) == 0) {
			n++;
		}
		n = n == 32 ? UINT32_MAX : how == PVR_COUNT_ABOVE ? n : 31u - n;
		break;
	default:
		return pvr_sim_stop(sim, "a count that is not known");
	}
	*out = n;
	return true;
}

static bool
pvr_sim_bits_shifted(struct pvr_sim *sim, uint32_t how, uint32_t v, uint32_t by, uint32_t width, uint32_t *out)
{
	unsigned top;

	switch (how) {
	case PVR_SHIFT_NONE: *out = v; return true;
	case PVR_SHIFT_RIGHT: *out = v >> by; return true;
	case PVR_SHIFT_RIGHT_SIGNED: top = 31; break;
	case PVR_SHIFT_RIGHT_SIGNED_HALF: top = 15; break;
	case PVR_SHIFT_RIGHT_SIGNED_FIELD: top = (by + width) & 31u; break;
	default: return pvr_sim_stop(sim, "a shift that is not known");
	}
	v <<= 31u - top;
	*out = by + (31u - top) > 31u ? (uint32_t)((int32_t)v >> 31) : (uint32_t)((int32_t)v >> (by + (31u - top)));
	return true;
}

/* whether the answers say anything different when this input does */
static bool
pvr_sim_bits_matters(uint32_t lut, unsigned lane)
{
	static const uint32_t set[4] = { 0xaaaa, 0xcccc, 0xf0f0, 0xff00 };

	return ((lut & set[lane]) >> (1u << lane)) != (lut & ~set[lane] & 0xffffu);
}

static bool
pvr_sim_bits_first(struct pvr_sim *sim, const struct pvr_sim_bits_operands *s, const uint32_t *f, uint32_t *out)
{
	uint32_t width, place;

	if (f[PVR_NO_MASK] != 0) {
		return (f[PVR_MASK_PLACE] & 3u) != 0 ? pvr_sim_stop(sim, "a logic instruction with a field that is not known") :
		    pvr_sim_bits_operand(sim, s, f[PVR_MASK_PLACE] >> 2, out);
	}
	if (!pvr_sim_bits_number(sim, s, f[PVR_MASK_WIDTH], &width) || !pvr_sim_bits_number(sim, s, f[PVR_MASK_PLACE], &place)) {
		return false;
	}
	*out = ((1u << width) - 1u) << place;
	return true;
}

static bool
pvr_sim_bits_second(struct pvr_sim *sim, const struct pvr_sim_bits_operands *s, const uint32_t *f, uint32_t *out)
{
	uint32_t by;

	if ((f[PVR_LANE1] & 1u) != 0 || f[PVR_LANE1] > PVR_LANE1_S3) {
		return pvr_sim_stop(sim, "a logic instruction with a field that is not known");
	}
	if (!pvr_sim_bits_operand(sim, s, f[PVR_LANE1] >> 1, out)) {
		return false;
	}
	switch (f[PVR_LANE1_HOW]) {
	case PVR_LANE1_REVERSED:
		*out = pvr_sim_reversed(*out);
		return true;
	case PVR_LANE1_LEFT:
		if (!pvr_sim_bits_number(sim, s, f[PVR_LEFT_BY], &by)) {
			return false;
		}
		*out <<= by;
		return true;
	case PVR_LANE1_PLAIN:
		return true;
	default:
		return pvr_sim_stop(sim, "a logic instruction with a field that is not known");
	}
}

bool
pvr_sim_bits(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	const struct pvr_sim_bits_operands s = {
		{ f[PVR_S0_BANK], f[PVR_S1_BANK], f[PVR_S2_BANK], f[PVR_S3_BANK] }, { f[PVR_S0], f[PVR_S1], f[PVR_S2], f[PVR_S3] }
	};
	uint32_t lane[4] = { 0 }, width = 0, by, r = 0, n;

	if (f[PVR_X27] != 0 || f[PVR_X31] != 0 || f[PVR_X32] != 0 || f[PVR_X30] != f[PVR_PRED]) {
		return pvr_sim_stop(sim, "a logic instruction with a field that is not known");
	}
	if ((pvr_sim_bits_matters(f[PVR_LUT], 0) && !pvr_sim_bits_first(sim, &s, f, &lane[0])) ||
	    (pvr_sim_bits_matters(f[PVR_LUT], 1) && !pvr_sim_bits_second(sim, &s, f, &lane[1])) ||
	    (pvr_sim_bits_matters(f[PVR_LUT], 2) && !pvr_sim_bits_operand(sim, &s, f[PVR_LANE2_S3] != 0 ? 3 : 2, &lane[2])) ||
	    (pvr_sim_bits_matters(f[PVR_LUT], 3) && !pvr_sim_bits_operand(sim, &s, 0, &lane[3]))) {
		return false;
	}
	for (unsigned i = 0; i < 32; i++) {
		unsigned which = (lane[0] >> i & 1u) | (lane[1] >> i & 1u) << 1 | (lane[2] >> i & 1u) << 2 | (lane[3] >> i & 1u) << 3;

		r |= (f[PVR_LUT] >> which & 1u) << i;
	}
	if (f[PVR_SHIFT] != PVR_SHIFT_NONE && (!pvr_sim_bits_number(sim, &s, PVR_BITS_S0, &by) ||
	    (f[PVR_SHIFT] == PVR_SHIFT_RIGHT_SIGNED_FIELD && !pvr_sim_bits_number(sim, &s, f[PVR_MASK_WIDTH], &width)))) {
		return false;
	}
	width -= f[PVR_SHIFT] == PVR_SHIFT_RIGHT_SIGNED_FIELD && f[PVR_NO_MASK] == 0;   /* a width; else the bit itself */
	if (!pvr_sim_bits_shifted(sim, f[PVR_SHIFT], r, f[PVR_SHIFT] != PVR_SHIFT_NONE ? by : 0, width, &r)) {
		return false;
	}
	if (f[PVR_PRED] != 0 && !pvr_sim_set_predicate(sim, r == 0, false)) {
		return false;
	}
	if (f[PVR_CHAIN_BANK] != PVR_BANK_NONE) {
		if (!pvr_sim_bits_operand(sim, &s, 0, &n)) {
			return false;
		}
		n = f[PVR_LANE1_HOW] == PVR_LANE1_REVERSED ? pvr_sim_reversed(n) : n;
		if (!pvr_sim_bits_count(sim, f[PVR_COUNT], n, &n) ||
		    !pvr_sim_put(sim, f[PVR_CHAIN_BANK], f[PVR_CHAIN], n, PVR_SIM_ARITHMETIC)) {
			return false;
		}
	}
	return f[PVR_DST_BANK] == PVR_BANK_NONE || pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], r, PVR_SIM_ARITHMETIC);
}
