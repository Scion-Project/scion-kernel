/* SPDX-License-Identifier: MIT-0 */
/*
 * Registers for values. Each value has one stretch of the shader, from where the first of its words is written to where
 * the last is read, and keeps its registers all the way. The values are taken by where their stretch starts, and
 * each gets the first registers that are free. A short one goes to a chain: those need no wait between arithmetic. None
 * goes to a local, which is not the instance's own.
 * Some operands can only name the first 128 registers. If those run out, all is done again with everything else kept
 * out of them as long as there is room above. If that is not enough either, values go to scratch and all is done once
 * more.
 */
#include "pvr_back.h"
#include "pvr_stretch.h"
#include "pvr_operands.h"
#include "pvr_scratch.h"

#include <stdlib.h>
#include <string.h>

#define PVR_TEMPS_NEAR          128u    /* every operand can name these */
#define PVR_CHAINS_MOST         2u      /* nobody has seen a shader with more */
#define PVR_CHAINS_FREE         1u      /* the first stays for what cannot be anywhere else */
#define PVR_SHORT               24u     /* twelve instructions */

struct pvr_registers {
	struct pvr_ir *ir;
	struct pvr_live live;
	struct pvr_stretch *stretch;            /* by value */
	uint32_t temp[PVR_TEMPS_MOST];          /* until when each is taken */
	uint32_t chain[PVR_CHAINS_MOST];
	bool crowded;                           /* the registers every operand can name are for those who need them */
	uint32_t spilled;                       /* the values from this one on are there for one in scratch */
	bool gone;                              /* some value is */
};

static int
pvr_stretch_order(const void *a, const void *b)
{
	const struct pvr_stretch *x = a, *y = b;

	if (x->from != y->from) {
		return x->from < y->from ? -1 : 1;
	}
	return x->value < y->value ? -1 : 1;
}

/* the first registers in a row that are free from `from` on, none before `least`, or `most` */
static uint32_t
pvr_registers_free(const uint32_t *taken, uint32_t least, uint32_t most, uint32_t words, uint32_t from)
{
	uint32_t row = 0;

	for (uint32_t i = least; i < most; i++) {
		row = taken[i] <= from ? row + 1 : 0;
		if (row == words) {
			return i + 1 - words;
		}
	}
	return most;
}

/* the register that would save a copy, if it is free */
static bool
pvr_registers_like(struct pvr_registers *r, struct pvr_stretch *s, uint32_t words)
{
	const struct pvr_stretch *other;
	uint32_t index;

	if (s->like == PVR_IR_NOWHERE || words != 1) {
		return false;
	}
	other = &r->stretch[pvr_ir_value_of(s->like)];
	index = other->index + pvr_ir_word_of(s->like);
	if (other->bank != PVR_BANK_TEMP || (s->banks >> PVR_BANK_TEMP & 1u) == 0 || index >= s->most || r->temp[index] > s->from) {
		return false;
	}
	s->bank = PVR_BANK_TEMP;
	s->index = index;
	return true;
}

/* room among the temporaries; s->most: there is none */
static uint32_t
pvr_registers_room(const struct pvr_registers *r, const struct pvr_stretch *s, uint32_t words)
{
	uint32_t index = s->most;

	if (r->crowded && s->most == PVR_TEMPS_MOST) {
		index = pvr_registers_free(r->temp, PVR_TEMPS_NEAR, s->most, words, s->from);
	}
	return index != s->most ? index : pvr_registers_free(r->temp, 0, s->most, words, s->from);
}

/* `s` has no room. The value that is best in scratch: it has a register `s` could have, for long, and is seldom looked
 * at. It can be `s` itself; NULL: none */
static struct pvr_stretch *
pvr_registers_worst(struct pvr_registers *r, const struct pvr_stretch *s)
{
	struct pvr_stretch *worst = NULL;
	uint64_t most = 0;

	for (uint32_t v = 0; v < r->spilled; v++) {
		struct pvr_stretch *one = &r->stretch[v];
		bool in_the_way = one->bank == PVR_BANK_TEMP && one->index < s->most && one->to > s->from;
		uint64_t good;

		if ((!in_the_way && one != s) || (r->ir->scratch.bank != PVR_BANK_NONE && v == pvr_ir_value_of(r->ir->scratch.index))) {
			continue;
		}
		good = ((uint64_t)(one->to - one->from) * r->ir->words[v] << 16) / one->cost;
		if (good > most) {
			most = good;
			worst = one;
		}
	}
	return worst;
}

/* values go to scratch until `s` has room, or is gone itself */
static bool
pvr_registers_make_room(struct pvr_registers *r, struct pvr_stretch *s, uint32_t words)
{
	while (s->index == s->most) {
		struct pvr_stretch *worst = pvr_registers_worst(r, s);

		if (worst == NULL) {
			return pvr_ir_stop(r->ir, "an instruction with more values than there are registers");
		}
		worst->gone = r->gone = true;
		if (worst == s) {
			return true;
		}
		worst->bank = PVR_BANK_NONE;
		for (uint32_t w = 0; w < r->ir->words[worst->value]; w++) {
			r->temp[worst->index + w] = s->from;
		}
		s->index = pvr_registers_room(r, s, words);
	}
	return true;
}

static bool
pvr_registers_give(struct pvr_registers *r, struct pvr_stretch *s)
{
	uint32_t words = r->ir->words[s->value];
	bool chain = (s->banks >> PVR_BANK_CHAIN & 1u) != 0 && words == 1, temp = (s->banks >> PVR_BANK_TEMP & 1u) != 0;

	if (pvr_registers_like(r, s, words)) {
		r->temp[s->index] = s->to;
		return true;
	}
	if (chain && (!temp || (s->to - s->from <= PVR_SHORT && !s->slow))) {
		s->index = temp ? PVR_CHAINS_FREE : 0;
		if (r->chain[s->index] <= s->from) {
			s->bank = PVR_BANK_CHAIN;
			r->chain[s->index] = s->to;
			return true;
		}
	}
	if (!temp) {
		return pvr_ir_stop(r->ir, "two values at once where there is one register for them");
	}
	s->index = pvr_registers_room(r, s, words);
	if (s->index == s->most && (!r->crowded || !pvr_registers_make_room(r, s, words))) {
		return false;
	}
	if (s->gone) {
		return true;
	}
	s->bank = PVR_BANK_TEMP;
	for (uint32_t w = 0; w < words; w++) {
		r->temp[s->index + w] = s->to;
	}
	r->ir->temps = s->index + words > r->ir->temps ? s->index + words : r->ir->temps;
	return true;
}

static void
pvr_registers_name(struct pvr_registers *r, struct pvr_instruction *in)
{
	struct pvr_operand op[PVR_OPERANDS_MOST];
	unsigned n = pvr_operands(in, op);

	for (unsigned i = 0; i < n; i++) {
		uint32_t *bank = &in->field[op[i].bank], *index = &in->field[op[i].bank + 1u];

		if (*bank == PVR_BANK_VALUE) {
			const struct pvr_stretch *s = &r->stretch[pvr_ir_value_of(*index)];

			*bank = s->bank;
			*index = s->index + pvr_ir_word_of(*index);
		}
	}
}

/* a register moved to itself */
static bool
pvr_registers_idle(const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;

	return in->kind == PVR_FLOAT && f[PVR_OP] == PVR_FLOAT_MOVE && f[PVR_DST_BANK] == f[PVR_S2_BANK] && f[PVR_DST] == f[PVR_S2] &&
	    f[PVR_DST_FMT] == PVR_FORMAT_FLOAT && f[PVR_S2_FMT] == PVR_FORMAT_FLOAT && f[PVR_CHAIN_BANK] == PVR_BANK_NONE &&
	    (f[PVR_S2_ABS] | f[PVR_S2_NEG] | f[PVR_S2_FLOOR] | f[PVR_SAT] | f[PVR_CMP]) == 0;
}

/* `sorted`: the values by where they start */
static bool
pvr_registers_try(struct pvr_registers *r, const struct pvr_stretch *sorted, bool crowded)
{
	bool good = true;

	memset(r->temp, 0, sizeof(r->temp));
	memset(r->chain, 0, sizeof(r->chain));
	r->ir->temps = 0;
	r->crowded = crowded;
	for (uint32_t i = 0; i < r->ir->n_values; i++) {
		r->stretch[i].bank = PVR_BANK_NONE;
	}
	for (uint32_t i = 0; i < r->ir->n_values && good; i++) {
		if (sorted[i].from != UINT32_MAX) {
			good = pvr_registers_give(r, &r->stretch[sorted[i].value]);
		}
	}
	return good;
}

/* a register for each, except for those that are gone */
static bool
pvr_registers_all(struct pvr_registers *r)
{
	struct pvr_ir *ir = r->ir;
	struct pvr_stretch *sorted = malloc((ir->n_values + 1u) * sizeof(sorted[0]));
	bool good;

	if (sorted == NULL) {
		return pvr_ir_stop(ir, "no memory");
	}
	memcpy(sorted, r->stretch, ir->n_values * sizeof(sorted[0]));
	qsort(sorted, ir->n_values, sizeof(sorted[0]), pvr_stretch_order);
	good = pvr_registers_try(r, sorted, false) || (ir->wrong == NULL && pvr_registers_try(r, sorted, true));
	free(sorted);
	return good;
}

static void
pvr_registers_name_all(struct pvr_registers *r)
{
	struct pvr_ir *ir = r->ir;

	for (uint32_t b = 0; b < ir->n_blocks; b++) {
		for (unsigned i = 0; i < ir->blocks[b].count; i++) {
			pvr_registers_name(r, &ir->blocks[b].list[i]);
			if (pvr_registers_idle(&ir->blocks[b].list[i])) {
				pvr_ir_remove(ir, b, i--);
			}
		}
	}
}

/* one go at it. Whether there is nothing left to do; otherwise values went to scratch, or something is wrong */
static bool
pvr_registers_go(struct pvr_registers *r)
{
	struct pvr_ir *ir = r->ir;
	uint32_t known = ir->n_values;
	bool good = false;

	r->gone = false;
	r->stretch = calloc(known + 1u, sizeof(r->stretch[0]));
	if (r->stretch == NULL) {
		return pvr_ir_stop(ir, "no memory");
	}
	if (pvr_live_find(ir, &r->live)) {
		pvr_stretch_find(ir, &r->live, r->stretch);
		good = pvr_registers_all(r);
	}
	pvr_live_end(&r->live);
	if (good && !r->gone) {
		pvr_registers_name_all(r);
	}
	for (uint32_t v = 0; good && r->gone && v < known; v++) {
		if (r->stretch[v].gone) {
			pvr_scratch_spill(ir, v);
		}
	}
	free(r->stretch);
	return good && !r->gone;
}

bool
pvr_back_registers(struct pvr_ir *ir)
{
	struct pvr_registers *r = calloc(1, sizeof(*r));
	bool good = false;

	if (r == NULL) {
		return pvr_ir_stop(ir, "no memory");
	}
	r->ir = ir;
	r->spilled = ir->n_values;
	while (!good && ir->wrong == NULL) {
		good = pvr_registers_go(r);
	}
	free(r);
	return good;
}
