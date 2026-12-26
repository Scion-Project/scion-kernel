/* SPDX-License-Identifier: MIT-0 */
/*
 * What only vertices and fragments do: inputs worked out of a triangle's coefficients, slopes between the four pixels of a
 * quad, results, and colours put into the pixel's storage or blended with what is there.
 */
#include "pvr_sim_parts.h"

#include <math.h>

/* -- a fragment's inputs -- */

static bool
pvr_sim_plane_at(struct pvr_sim *sim, uint32_t coefficient, uint32_t plane, uint32_t *out)
{
	if (coefficient >= sim->coefficients || plane > PVR_PLANE_AT) {
		return pvr_sim_stop(sim, "a coefficient that nobody gave");
	}
	*out = sim->coefficient[coefficient][plane];
	return true;
}

static bool
pvr_sim_there(struct pvr_sim *sim, uint32_t coefficient, uint32_t place, float *out)
{
	const float *beside = sim->beside[place];
	uint32_t by_x, by_y, at;

	if (!pvr_sim_plane_at(sim, coefficient, PVR_PLANE_X, &by_x) || !pvr_sim_plane_at(sim, coefficient, PVR_PLANE_Y, &by_y) ||
	    !pvr_sim_plane_at(sim, coefficient, PVR_PLANE_AT, &at)) {
		return false;
	}
	*out = (pvr_sim_as_float(sim->special[PVR_SPECIAL_X].value) + beside[0]) * pvr_sim_as_float(by_x) +
	    (pvr_sim_as_float(sim->special[PVR_SPECIAL_Y].value) + beside[1]) * pvr_sim_as_float(by_y) + pvr_sim_as_float(at);
	return true;
}

bool
pvr_sim_varying(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	float w = 1.0f, is;

	if (f[PVR_HALF] != 0 || f[PVR_PLACE] > PVR_PLACE_CENTROID || f[PVR_PERSPECTIVE] > PVR_PERSPECTIVE_ONE || f[PVR_ROWS] < 1 || f[PVR_ROWS] > 4) {
		return pvr_sim_stop(sim, "an input worked out in a way that is not known");
	}
	if (f[PVR_PERSPECTIVE] == PVR_PERSPECTIVE_ONE && !pvr_sim_there(sim, f[PVR_W], f[PVR_PLACE], &w)) {
		return false;
	}
	for (uint32_t i = 0; i < f[PVR_ROWS]; i++) {
		if (!pvr_sim_there(sim, f[PVR_SRC] + i, f[PVR_PLACE], &is) ||
		    !pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + i, pvr_sim_as_bits(is / w), PVR_SIM_VARYING)) {
			return false;
		}
	}
	return true;
}

bool
pvr_sim_plane(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	uint32_t word;

	if (f[PVR_FMT_BANK] != PVR_BANK_NUMBER || f[PVR_FMT] != 0 || f[PVR_N_BANK] != PVR_BANK_NUMBER || f[PVR_N] != 1) {
		return pvr_sim_stop(sim, "a coefficient turned into something else");
	}
	return pvr_sim_plane_at(sim, f[PVR_SRC], f[PVR_X10], &word) && pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], word, PVR_SIM_SLOW);
}

bool
pvr_sim_pair(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;

	if (f[PVR_OP] != PVR_INTEGER_SELECT || f[PVR_CMP_ON] != 2 || f[PVR_CHAIN_BANK] != PVR_BANK_NEXT || f[PVR_S0_BANK] != PVR_BANK_SPECIAL ||
	    f[PVR_S0] != PVR_SPECIAL_X || f[PVR_S1_BANK] != PVR_BANK_SPECIAL || f[PVR_S1] != PVR_SPECIAL_Y) {
		return pvr_sim_stop(sim, "two registers at once that are not known");
	}
	if (!sim->special[PVR_SPECIAL_X].there || !sim->special[PVR_SPECIAL_Y].there) {
		return pvr_sim_stop(sim, "a register is read that nothing was written to");
	}
	return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], sim->special[PVR_SPECIAL_X].value, PVR_SIM_ARITHMETIC) &&
	    pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + 1u, sim->special[PVR_SPECIAL_Y].value, PVR_SIM_ARITHMETIC);
}

/* -- quads -- */

/* the registers of an instruction that looks at its neighbours', and how many. 0: it does not */
static uint32_t
pvr_sim_beside(const struct pvr_instruction *in, enum pvr_field *bank)
{
	const uint32_t *f = in->field;

	if (in->kind == PVR_FLOAT && (f[PVR_OP] == PVR_FLOAT_DDX || f[PVR_OP] == PVR_FLOAT_DDY)) {
		*bank = PVR_S0_BANK;
		return 1;
	}
	if (in->kind == PVR_TEXTURE && (f[PVR_LOD_HOW] == PVR_LOD_OWN || f[PVR_LOD_HOW] == PVR_LOD_BIAS)) {
		*bank = PVR_SRC_BANK;
		return f[PVR_AXES] + 1u;
	}
	return 0;
}

/* instances 4 n to 4 n + 3 are next to each other: x, then y */
static bool
pvr_sim_quad(struct pvr_sim *quad, enum pvr_field bank, uint32_t words, const struct pvr_instruction *in)
{
	for (uint32_t word = 0; word < words; word++) {
		uint32_t raw;
		float is[4];

		for (unsigned i = 0; i < 4; i++) {
			const bool on = quad[i].level == 0;

			if (!on && !quad[0].loose) {
				return pvr_sim_stop(&quad[0], "a slope between pixels that do not all go on");
			}
			if (!(on ? pvr_sim_get : pvr_sim_old)(&quad[i], in->field[bank], in->field[bank + 1] + word, &raw)) {
				return pvr_sim_stop(&quad[0], quad[i].wrong);
			}
			is[i] = pvr_sim_as_float(raw);
		}
		for (unsigned i = 0; i < 4; i++) {
			quad[i].slope[word][0] = is[i | 1u] - is[i & 2u];
			quad[i].slope[word][1] = is[i | 2u] - is[i & 1u];
		}
	}
	return true;
}

bool
pvr_sim_quads(struct pvr_sim *sims, unsigned n, const struct pvr_instruction *in)
{
	enum pvr_field bank = PVR_S0_BANK;
	uint32_t words = pvr_sim_beside(in, &bank);

	if (words == 0) {
		return true;
	}
	if (n % 4u != 0 || sims[0].coefficient == NULL) {
		return pvr_sim_stop(&sims[0], "a slope without the pixels around");
	}
	for (unsigned i = 0; i < n; i += 4) {
		bool goes = sims[i].level == 0 || sims[i + 1].level == 0 || sims[i + 2].level == 0 || sims[i + 3].level == 0;

		if (goes && !pvr_sim_quad(&sims[i], bank, words, in)) {
			return pvr_sim_stop(&sims[0], sims[i].wrong);
		}
	}
	return true;
}

/* -- results -- */

/* whether anything of it is seen */
static bool
pvr_sim_seen(const struct pvr_sim *sim)
{
	return sim->special[PVR_SPECIAL_SAMPLES].value != 0 && (!sim->told || sim->kept);
}

static bool
pvr_sim_result_word(struct pvr_sim *sim, const uint32_t *f)
{
	uint32_t word;

	if (f[PVR_WHEN] != PVR_ALWAYS || f[PVR_TO_BANK] != PVR_BANK_NUMBER || f[PVR_TO] != sim->results || sim->results >= PVR_SIM_RESULTS) {
		return pvr_sim_stop(sim, "a vertex's results are not given one after the other");
	}
	if (sim->last || !pvr_sim_get(sim, f[PVR_SRC_BANK], f[PVR_SRC], &word)) {
		return pvr_sim_stop(sim, "a result behind the last one");
	}
	sim->result[sim->results++] = word;
	sim->last = f[PVR_OP] == PVR_RESULT_LAST_WORD;
	return true;
}

bool
pvr_sim_result(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	bool set;

	if (f[PVR_OP] == PVR_RESULT_WORD || f[PVR_OP] == PVR_RESULT_LAST_WORD) {
		return pvr_sim_result_word(sim, f);
	}
	if ((f[PVR_OP] & ~3u) != PVR_RESULT_FRAGMENT) {
		return pvr_sim_stop(sim, "a result that is not known");
	}
	if ((sim->ordered >> PVR_ORDER_RESULT & 1u) == 0) {
		return pvr_sim_stop(sim, "a fragment's result before it is its turn");
	}
	if (sim->told || sim->colored) {
		return pvr_sim_stop(sim, "a fragment's result twice, or behind its colours");
	}
	if (!pvr_sim_predicate(sim, false, &set) ||
	    ((f[PVR_OP] & PVR_RESULT_DEPTH) != 0 && !pvr_sim_get(sim, f[PVR_SRC_BANK], f[PVR_SRC], &sim->depth)) ||
	    ((f[PVR_OP] & PVR_RESULT_SAMPLES) != 0 && !pvr_sim_get(sim, f[PVR_TO_BANK], f[PVR_TO], &sim->samples))) {
		return false;
	}
	sim->told = true;
	sim->kept = set != (f[PVR_ASKS_NOT] != 0);
	sim->gave = f[PVR_OP] & 3u;
	return true;
}

/* -- the pixel's storage -- */

static bool
pvr_sim_storage(struct pvr_sim *sim, uint32_t at, uint32_t words)
{
	if ((sim->ordered >> PVR_ORDER_PIXEL & 1u) == 0) {
		return pvr_sim_stop(sim, "a pixel's colours before it is its turn");
	}
	return at + words <= sim->pixel_words || pvr_sim_stop(sim, "a colour outside of the pixel's storage");
}

static uint32_t
pvr_sim_part(const uint32_t *words, uint32_t i, unsigned bits)
{
	return words[i * bits / 32u] >> i * bits % 32u & ((1u << bits) - 1u);
}

static void
pvr_sim_part_put(uint32_t *words, uint32_t i, unsigned bits, uint32_t part)
{
	uint32_t *word = &words[i * bits / 32u], up = i * bits % 32u;

	*word = (*word & ~(((1u << bits) - 1u) << up)) | part << up;
}

static float
pvr_sim_kept_to(float f)
{
	return f >= 0.0f ? fminf(f, 1.0f) : 0.0f;
}

/* what a colour, or with `alpha` its alpha, is multiplied with. enum pvr_blend_alpha says less with other numbers */
static bool
pvr_sim_factor(struct pvr_sim *sim, uint32_t how, unsigned i, const float s[4], const float d[4], const float c[4], float *out)
{
	static const uint8_t alphas[] = { PVR_BLEND_ZERO, PVR_BLEND_ONE, PVR_BLEND_SRC_ALPHA, PVR_BLEND_NOT_SRC_ALPHA, 0xff,
		PVR_BLEND_DST_ALPHA, PVR_BLEND_NOT_DST_ALPHA, PVR_BLEND_CONST_ALPHA, PVR_BLEND_NOT_CONST_ALPHA };

	how = i < 3 ? how : how < sizeof(alphas) ? alphas[how] : 0xff;
	switch (how) {
	case PVR_BLEND_ZERO: *out = 0.0f; return true;
	case PVR_BLEND_ONE: *out = 1.0f; return true;
	case PVR_BLEND_SRC: *out = s[i]; return true;
	case PVR_BLEND_NOT_SRC: *out = 1.0f - s[i]; return true;
	case PVR_BLEND_SRC_ALPHA: *out = s[3]; return true;
	case PVR_BLEND_NOT_SRC_ALPHA: *out = 1.0f - s[3]; return true;
	case PVR_BLEND_SRC_ALPHA_SATURATED: *out = fminf(s[3], 1.0f - d[3]); return true;
	case PVR_BLEND_DST: *out = d[i]; return true;
	case PVR_BLEND_NOT_DST: *out = 1.0f - d[i]; return true;
	case PVR_BLEND_DST_ALPHA: *out = d[3]; return true;
	case PVR_BLEND_NOT_DST_ALPHA: *out = 1.0f - d[3]; return true;
	case PVR_BLEND_CONST: *out = c[i]; return true;
	case PVR_BLEND_NOT_CONST: *out = 1.0f - c[i]; return true;
	case PVR_BLEND_CONST_ALPHA: *out = c[3]; return true;
	case PVR_BLEND_NOT_CONST_ALPHA: *out = 1.0f - c[3]; return true;
	default: return pvr_sim_stop(sim, "a way to blend that is not known");
	}
}

static bool
pvr_sim_mixed(struct pvr_sim *sim, const uint32_t *f, const float s[4], const float d[4], const float c[4], unsigned i, float *out)
{
	uint32_t op = i < 3 ? f[PVR_COLOR_OP] : f[PVR_ALPHA_OP];
	float a, b;

	if (!pvr_sim_factor(sim, i < 3 ? f[PVR_COLOR_SRC] : f[PVR_ALPHA_SRC], i, s, d, c, &a) ||
	    !pvr_sim_factor(sim, i < 3 ? f[PVR_COLOR_DST] : f[PVR_ALPHA_DST], i, s, d, c, &b)) {
		return false;
	}
	switch (op) {
	case PVR_BLEND_ADD: *out = s[i] * a + d[i] * b; return true;
	case PVR_BLEND_SUBTRACT: *out = s[i] * a - d[i] * b; return true;
	case PVR_BLEND_FROM: *out = d[i] * b - s[i] * a; return true;
	/* what factors would do to these nobody has seen */
	case PVR_BLEND_LEAST: *out = fminf(s[i], d[i]); break;
	case PVR_BLEND_MOST: *out = fmaxf(s[i], d[i]); break;
	default: return pvr_sim_stop(sim, "a way to blend that is not known");
	}
	return (a == 1.0f && b == 1.0f) || pvr_sim_stop(sim, "the least or most of two colours with factors");
}

/* `from`: four halves, and what they are blended with, four halves too */
static bool
pvr_sim_blend(struct pvr_sim *sim, const uint32_t *f, const uint32_t from[2], uint32_t *words)
{
	bool bytes = f[PVR_PIXEL_FMT] == PVR_PIXEL_UNORM8, clamped = bytes || f[PVR_SRGB] != 0;
	uint32_t parts = f[PVR_PARTS] + 1u, constant[2] = { 0 };
	float s[4], d[4] = { 0.0f, 0.0f, 0.0f, NAN }, c[4], r[4];

	if (f[PVR_CONST_BANK] != PVR_BANK_SHARED || f[PVR_CONST] > 254 || f[PVR_WIDE] == 0) {
		return pvr_sim_stop(sim, "a colour is blended without its alpha, or without a constant");
	}
	if (!pvr_sim_get(sim, f[PVR_CONST_BANK], f[PVR_CONST], &constant[0]) || !pvr_sim_get(sim, f[PVR_CONST_BANK], f[PVR_CONST] + 1u, &constant[1])) {
		return false;
	}
	for (uint32_t i = 0; i < 4; i++) {
		s[i] = pvr_sim_from_half((uint16_t)pvr_sim_part(from, i, 16));
		c[i] = pvr_sim_from_half((uint16_t)pvr_sim_part(constant, i, 16));
		s[i] = clamped ? pvr_sim_kept_to(s[i]) : s[i];
		c[i] = clamped ? pvr_sim_kept_to(c[i]) : c[i];
		if (i < parts) {
			d[i] = bytes ? (float)pvr_sim_part(words, i, 8) / 255.0f : pvr_sim_from_half((uint16_t)pvr_sim_part(words, i, 16));
		}
	}
	for (uint32_t i = 0; i < parts; i++) {
		if (!pvr_sim_mixed(sim, f, s, d, c, i, &r[i])) {
			return false;
		}
		if (isnan(r[i])) {
			return pvr_sim_stop(sim, "a colour blended with an alpha that is not there");
		}
	}
	for (uint32_t i = 0; i < parts; i++) {
		r[i] = clamped ? pvr_sim_kept_to(r[i]) : r[i];
		pvr_sim_part_put(words, i, bytes ? 8 : 16, bytes ? (uint32_t)rintf(r[i] * 255.0f) : pvr_sim_to_half(r[i]));
	}
	return true;
}

bool
pvr_sim_color(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	bool bytes = f[PVR_PIXEL_FMT] == PVR_PIXEL_UNORM8;
	uint32_t parts = f[PVR_PARTS] + 1u, bits = bytes ? 8 : 16, words = (parts * bits + 31u) / 32u, from[2] = { 0 }, now[2] = { 0 };

	if (f[PVR_WHEN] != 0 || (!bytes && f[PVR_PIXEL_FMT] != PVR_PIXEL_HALVES) || (parts > 2 && f[PVR_WIDE] == 0)) {
		return pvr_sim_stop(sim, "a colour stored in a way that is not known");
	}
	if (sim->last) {
		return pvr_sim_stop(sim, "a colour behind the last one");
	}
	if (!pvr_sim_storage(sim, f[PVR_OFF], words)) {
		return false;
	}
	for (uint32_t i = 0; i <= f[PVR_WIDE]; i++) {
		if (!pvr_sim_get(sim, f[PVR_SRC_BANK], f[PVR_SRC] + i, &from[i])) {
			return false;
		}
	}
	memcpy(now, &sim->pixel[f[PVR_OFF]], words * 4u);
	if (f[PVR_OVER] == 0) {
		if (!pvr_sim_blend(sim, f, from, now)) {
			return false;
		}
	} else {
		for (uint32_t i = 0; i < parts; i++) {
			uint32_t half = pvr_sim_part(from, i, 16);

			pvr_sim_part_put(now, i, bits, bytes ? (uint32_t)rintf(pvr_sim_kept_to(pvr_sim_from_half((uint16_t)half)) * 255.0f) : half);
		}
	}
	if (pvr_sim_seen(sim)) {
		memcpy(&sim->pixel[f[PVR_OFF]], now, words * 4u);
	}
	sim->colored = true;
	sim->last = f[PVR_LAST] != 0;
	return true;
}

bool
pvr_sim_color_load(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	uint32_t to[2] = { 0, 0xa5c396e1u };

	if (f[PVR_PIXEL_FMT] > 1 || !pvr_sim_storage(sim, f[PVR_OFF], 1)) {
		return pvr_sim_stop(sim, "a pixel read in a way that is not known");
	}
	if (f[PVR_PIXEL_FMT] != 0) {
		to[0] = sim->pixel[f[PVR_OFF]];
		to[1] = f[PVR_OFF] + 1u < sim->pixel_words ? sim->pixel[f[PVR_OFF] + 1u] : to[1];
	} else {
		for (uint32_t i = 0; i < 4; i++) {
			pvr_sim_part_put(to, i, 16, pvr_sim_to_half((float)pvr_sim_part(&sim->pixel[f[PVR_OFF]], i, 8) / 255.0f));
		}
	}
	return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], to[0], PVR_SIM_PIXEL) &&
	    pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + 1u, to[1], PVR_SIM_PIXEL);
}

/* the core waits for the word that says it was the last */
bool
pvr_sim_all_given(struct pvr_sim *sim)
{
	return sim->last || (sim->results == 0 && !sim->colored) || pvr_sim_stop(sim, "the end without a last result or colour");
}
