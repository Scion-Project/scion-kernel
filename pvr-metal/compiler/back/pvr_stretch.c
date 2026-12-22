/* SPDX-License-Identifier: MIT-0 */
#include "pvr_stretch.h"
#include "pvr_operands.h"

struct pvr_stretches {
	const struct pvr_ir *ir;
	const struct pvr_live *live;
	struct pvr_stretch *stretch;
};

static void
pvr_stretch_reach(struct pvr_stretch *s, uint32_t from, uint32_t to)
{
	s->from = from < s->from ? from : s->from;
	s->to = to > s->to ? to : s->to;
}

/* everything that is read behind a block edge */
static void
pvr_stretch_edge(struct pvr_stretches *r, const uint32_t *set, uint32_t at)
{
	for (uint32_t v = 0; v < r->ir->n_values; v++) {
		for (unsigned w = 0; w < r->ir->words[v]; w++) {
			if (pvr_live_has(set, r->live->first[v] + w)) {
				pvr_stretch_reach(&r->stretch[v], at, at + 1u);
			}
		}
	}
}

static void
pvr_stretch_uses(struct pvr_stretches *r, const struct pvr_instruction *in, uint32_t at, uint32_t cost)
{
	struct pvr_operand op[PVR_OPERANDS_MOST];
	unsigned n = pvr_operands(in, op);
	bool copy = in->kind == PVR_FLOAT && in->field[PVR_OP] == PVR_FLOAT_MOVE;

	for (unsigned i = 0; i < n; i++) {
		struct pvr_stretch *s;
		uint32_t room;

		if (in->field[op[i].bank] != PVR_BANK_VALUE) {
			continue;
		}
		s = &r->stretch[pvr_ir_value_of(in->field[op[i].bank + 1u])];
		pvr_stretch_reach(s, at + op[i].written, at + (op[i].written ? 2u : 0u));
		s->cost += cost;
		s->banks &= pvr_operand_banks(in->kind, (enum pvr_field)op[i].bank);
		room = pvr_operand_room(in->kind, (enum pvr_field)op[i].bank, PVR_BANK_TEMP);
		s->most = room != 0 && room < s->most ? room : s->most;
		s->slow |= op[i].written && (in->kind == PVR_MEMORY || in->kind == PVR_MATH || in->kind == PVR_CONVERT);
	}
	if (copy && in->field[PVR_DST_BANK] == PVR_BANK_VALUE && in->field[PVR_S2_BANK] == PVR_BANK_VALUE) {
		uint32_t to = pvr_ir_value_of(in->field[PVR_DST]), from = pvr_ir_value_of(in->field[PVR_S2]);

		r->stretch[to].like = in->field[PVR_S2];
		r->stretch[from].like = in->field[PVR_DST];
	}
}

/* what an instruction of a block counts: eight times as much in each loop around it */
static uint32_t
pvr_stretch_cost(const struct pvr_ir *ir, uint32_t block)
{
	uint32_t cost = 1;

	for (uint32_t b = block; b < ir->n_blocks && cost < 4096u; b++) {
		for (unsigned k = 0; k < 2; k++) {
			cost *= ir->blocks[b].next[k] <= block && ir->blocks[b].next[k] <= b ? 8u : 1u;
		}
	}
	return cost;
}

void
pvr_stretch_find(const struct pvr_ir *ir, const struct pvr_live *live, struct pvr_stretch *stretch)
{
	struct pvr_stretches all = { ir, live, stretch }, *r = &all;
	uint32_t at = 2;

	for (uint32_t v = 0; v < r->ir->n_values; v++) {
		r->stretch[v] = (struct pvr_stretch){ .value = v, .from = UINT32_MAX, .banks = UINT32_MAX,
			.most = PVR_TEMPS_MOST, .like = PVR_IR_NOWHERE };
	}
	for (uint32_t b = 0; b < r->ir->n_blocks; b++) {
		uint32_t cost = pvr_stretch_cost(r->ir, b);

		pvr_stretch_edge(r, pvr_live_in(r->live, b), at);
		at += 2;
		for (unsigned i = 0; i < r->ir->blocks[b].count; i++, at += 2) {
			pvr_stretch_uses(r, &r->ir->blocks[b].list[i], at, cost);
		}
		pvr_stretch_edge(r, pvr_live_out(r->live, b), at);
		at += 2;
	}
}
