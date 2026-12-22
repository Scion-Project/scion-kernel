/* SPDX-License-Identifier: MIT-0 */
/*
 * The core does not look after its results: an instruction has to say which counter tells that it is through, and the
 * one that needs its result has to wait on that counter. Three units work side by side, each in the order it was
 * given: arithmetic; reciprocals and conversions; memory. So a wait for an instruction is one for everything its unit
 * was given before. Chains go from arithmetic to arithmetic without a wait; so do locals from an instance to itself, but
 * what is in one here is always another's.
 *
 * Every unit has counters of its own here: arithmetic two, because no instruction can tell the one it waits for itself,
 * memory one for stores and one for the rest. At the end of a block, and before the levels of the instances change,
 * everything is waited for.
 */
#include "pvr_back.h"
#include "pvr_operands.h"

#include <stdlib.h>
#include <string.h>

enum pvr_waits_unit { PVR_UNIT_ARITHMETIC, PVR_UNIT_SLOW, PVR_UNIT_MEMORY, PVR_UNITS };

#define PVR_WAITS_REGISTERS     (256u + 16u + 8u + 1u)
#define PVR_WAITS_CONDITION     (PVR_WAITS_REGISTERS - 1u)

struct pvr_waits_register {
	unsigned made, read;            /* the instruction that writes it, the load or store that reads it; from 1 on */
	uint8_t unit;
	bool by_float;                  /* the condition: a float makes it */
};

struct pvr_waits {
	struct pvr_ir *ir;
	struct pvr_ir_block *block;
	struct pvr_waits_register reg[PVR_WAITS_REGISTERS];
	unsigned through[PVR_UNITS];    /* everything up to this instruction is */
	unsigned needs[PVR_UNITS];      /* what the instruction looked at has to wait for */
	enum pvr_issue told;            /* the counter arithmetic told last */
};

static enum pvr_waits_unit
pvr_waits_unit_of(const struct pvr_instruction *in)
{
	switch (in->kind) {
	case PVR_MEMORY: return PVR_UNIT_MEMORY;
	case PVR_MATH:
	case PVR_CONVERT: return PVR_UNIT_SLOW;
	default: return PVR_UNIT_ARITHMETIC;
	}
}

static bool
pvr_waits_is_end(const struct pvr_instruction *in)
{
	return in->kind == PVR_FLOW || in->kind == PVR_MASK;
}

/* the counter an instruction tells that has all its own waits */
static enum pvr_issue
pvr_waits_counter(struct pvr_waits *w, const struct pvr_instruction *in)
{
	enum pvr_issue other = w->told == PVR_ISSUE_SYNC0 ? PVR_ISSUE_SYNC1 : PVR_ISSUE_SYNC0;

	switch (pvr_waits_unit_of(in)) {
	case PVR_UNIT_ARITHMETIC:
		/* never more than one: a wait for the last of two instructions is one for both */
		if (in->field[PVR_WAIT_SYNC] != 0) {
			other = in->field[PVR_WAIT_SYNC] == 1 ? PVR_ISSUE_SYNC1 : PVR_ISSUE_SYNC0;
		}
		return w->told = other;
	case PVR_UNIT_SLOW: return PVR_ISSUE_FINE1;
	default: return in->field[PVR_OP] == PVR_MEMORY_STORE ? PVR_ISSUE_FINE2 : PVR_ISSUE_FINE0;
	}
}

/* its place in pvr_waits.reg, or none: what is there from the start is never written */
static struct pvr_waits_register *
pvr_waits_register(struct pvr_waits *w, uint32_t bank, uint32_t index)
{
	switch (bank) {
	case PVR_BANK_TEMP: return &w->reg[index];
	case PVR_BANK_LOCAL: return &w->reg[256u + index];
	case PVR_BANK_CHAIN: return &w->reg[256u + 16u + index];
	default: return NULL;
	}
}

/* instruction `at` starts when number `made` is through */
static void
pvr_waits_for(struct pvr_waits *w, unsigned at, unsigned made, enum pvr_waits_unit unit)
{
	struct pvr_instruction *list = w->block->list;
	unsigned tells = made;
	enum pvr_issue counter;

	if (made <= w->through[unit]) {
		return;
	}
	/* it tells itself, unless one behind it in its unit does anyway */
	for (unsigned i = made; i <= at; i++) {
		if (!pvr_waits_is_end(&list[i - 1]) && pvr_waits_unit_of(&list[i - 1]) == unit && list[i - 1].field[PVR_ISSUE] != PVR_ISSUE_NONE) {
			tells = i;
			break;
		}
	}
	if (list[tells - 1].field[PVR_ISSUE] == PVR_ISSUE_NONE) {
		list[tells - 1].field[PVR_ISSUE] = pvr_waits_counter(w, &list[tells - 1]);
	}
	counter = (enum pvr_issue)list[tells - 1].field[PVR_ISSUE];
	if (counter >= PVR_ISSUE_FINE0) {
		/* a branch and the like has these in front of it, the others behind them */
		list[list[at].kind == PVR_FLOW ? at : at - 1].field[PVR_WAIT_FINE] |= 1u << (counter - PVR_ISSUE_FINE0);
	} else {
		list[at].field[PVR_WAIT_SYNC] |= 1u << (counter - PVR_ISSUE_SYNC0);
	}
	w->through[unit] = tells;
}

static void
pvr_waits_need(struct pvr_waits *w, unsigned made, unsigned unit)
{
	w->needs[unit] = made > w->needs[unit] ? made : w->needs[unit];
}

static void
pvr_waits_needed(struct pvr_waits *w, unsigned at)
{
	for (unsigned unit = 0; unit < PVR_UNITS; unit++) {
		pvr_waits_for(w, at, w->needs[unit], (enum pvr_waits_unit)unit);
		w->needs[unit] = 0;
	}
}

static void
pvr_waits_condition(struct pvr_waits *w, unsigned at)
{
	const struct pvr_instruction *in = &w->block->list[at];
	const struct pvr_waits_register *reg = &w->reg[PVR_WAITS_CONDITION];

	if (pvr_reads_condition(in) && !(reg->by_float && in->kind == PVR_FLOAT)) {
		pvr_waits_need(w, reg->made, PVR_UNIT_ARITHMETIC);
	}
}

static void
pvr_waits_instruction(struct pvr_waits *w, unsigned at)
{
	struct pvr_instruction *in = &w->block->list[at];
	enum pvr_waits_unit unit = pvr_waits_unit_of(in);
	struct pvr_operand op[PVR_OPERANDS_MOST];
	unsigned n = pvr_operands(in, op);

	pvr_waits_condition(w, at);
	for (unsigned i = 0; i < n; i++) {
		uint32_t bank = in->field[op[i].bank], index = in->field[op[i].bank + 1u];

		for (unsigned k = 0; k < op[i].words; k++) {
			struct pvr_waits_register *reg = pvr_waits_register(w, bank, index + k);
			bool handed_on = unit == PVR_UNIT_ARITHMETIC && bank == PVR_BANK_CHAIN;

			if (reg == NULL) {
				continue;
			}
			if (op[i].written) {
				/* two on their way to one register, or a load or store that may not have read it yet */
				if (reg->unit != unit || (op[i].kept && !handed_on)) {
					pvr_waits_need(w, reg->made, reg->unit);
				}
				if (unit != PVR_UNIT_MEMORY) {
					pvr_waits_need(w, reg->read, PVR_UNIT_MEMORY);
				}
			} else if (!(handed_on && reg->unit == PVR_UNIT_ARITHMETIC)) {
				pvr_waits_need(w, reg->made, reg->unit);
			}
		}
	}
	pvr_waits_needed(w, at);
	for (unsigned i = 0; i < n; i++) {
		for (unsigned k = 0; k < op[i].words; k++) {
			struct pvr_waits_register *reg = pvr_waits_register(w, in->field[op[i].bank], in->field[op[i].bank + 1u] + k);

			if (reg != NULL && op[i].written) {
				*reg = (struct pvr_waits_register){ .made = at + 1u, .unit = (uint8_t)unit };
			} else if (reg != NULL && unit == PVR_UNIT_MEMORY) {
				reg->read = at + 1u;
			}
		}
	}
	if (pvr_makes_condition(in)) {
		w->reg[PVR_WAITS_CONDITION] = (struct pvr_waits_register){ .made = at + 1u, .by_float = in->kind == PVR_FLOAT };
	}
}

/* the first instruction that goes somewhere or changes levels, or where one that only waits is put */
static unsigned
pvr_waits_end(struct pvr_waits *w)
{
	unsigned at = 0;

	while (at < w->block->count && !pvr_waits_is_end(&w->block->list[at])) {
		at++;
	}
	return at;
}

/* what is behind a change of levels starts with the new ones */
static void
pvr_waits_levels(struct pvr_waits *w, unsigned at)
{
	struct pvr_instruction *mask = &w->block->list[at], *next = mask + 1;
	enum pvr_issue counter;

	if (at + 1u >= w->block->count || next->kind != PVR_FLOW) {
		pvr_ir_stop(w->ir, "levels that nothing waits for");
		return;
	}
	counter = pvr_waits_counter(w, mask);
	mask->field[PVR_ISSUE] = counter;
	next->field[PVR_WAIT_SYNC] = 1u << (counter - PVR_ISSUE_SYNC0);
}

static void
pvr_waits_block(struct pvr_waits *w, uint32_t block)
{
	struct pvr_instruction *last;
	unsigned end;

	w->block = &w->ir->blocks[block];
	memset(w->reg, 0, sizeof(w->reg));
	memset(w->through, 0, sizeof(w->through));
	end = pvr_waits_end(w);
	for (unsigned i = 0; i < end; i++) {
		pvr_waits_instruction(w, i);
	}
	if (end == w->block->count) {
		pvr_ir_put_at(w->ir, block, end, pvr_make_flow(PVR_FLOW_WAIT));
	}
	if (w->ir->wrong != NULL) {
		return;
	}
	for (unsigned i = 0; i < end; i++) {
		pvr_waits_need(w, i + 1u, pvr_waits_unit_of(&w->block->list[i]));
	}
	pvr_waits_needed(w, end);
	last = &w->block->list[end];
	if (last->kind == PVR_MASK) {
		pvr_waits_levels(w, end);
	} else if (last->field[PVR_OP] == PVR_FLOW_WAIT && (last->field[PVR_WAIT_FINE] | last->field[PVR_WAIT_SYNC]) == 0) {
		pvr_ir_remove(w->ir, block, end);
	}
}

bool
pvr_back_waits(struct pvr_ir *ir)
{
	struct pvr_waits *w = calloc(1, sizeof(*w));

	if (w == NULL) {
		return pvr_ir_stop(ir, "no memory");
	}
	w->ir = ir;
	for (uint32_t b = 0; b < ir->n_blocks && ir->wrong == NULL; b++) {
		pvr_waits_block(w, b);
	}
	free(w);
	return ir->wrong == NULL;
}
