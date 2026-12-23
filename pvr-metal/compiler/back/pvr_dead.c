/* SPDX-License-Identifier: MIT-0 */
/* What makes nothing anybody reads goes away. */
#include "pvr_back.h"
#include "pvr_live.h"
#include "pvr_operands.h"

#include <stdlib.h>
#include <string.h>

/* whether anybody reads what an instruction writes, `set` being what is read behind it */
static bool
pvr_dead_is_read(const struct pvr_live *live, const uint32_t *set, const struct pvr_instruction *in)
{
	struct pvr_operand op[PVR_OPERANDS_MOST];
	unsigned n = pvr_operands(in, op);

	for (unsigned i = 0; i < n; i++) {
		if (!op[i].written) {
			continue;
		}
		if (in->field[op[i].bank] != PVR_BANK_VALUE) {
			return true;
		}
		for (unsigned w = 0; w < op[i].words; w++) {
			if (pvr_live_has(set, pvr_live_word(live, in->field[op[i].bank + 1u] + w))) {
				return true;
			}
		}
	}
	return false;
}

static bool
pvr_dead_does_more(const struct pvr_instruction *in)
{
	return in->kind == PVR_FLOW || in->kind == PVR_MASK || in->kind == PVR_RESULT || in->kind == PVR_PIXEL ||
	    (in->kind == PVR_MEMORY && in->field[PVR_OP] != PVR_MEMORY_LOAD);
}

/* how many instructions went */
static unsigned
pvr_dead_block(struct pvr_ir *ir, const struct pvr_live *live, uint32_t block, uint32_t *set)
{
	struct pvr_ir_block *b = &ir->blocks[block];
	bool condition = false;                 /* nobody looks at one another block made */
	unsigned gone = 0;

	memcpy(set, pvr_live_out(live, block), live->room * sizeof(set[0]));
	for (unsigned i = b->count; i-- > 0;) {
		struct pvr_instruction *in = &b->list[i];
		bool makes = pvr_makes_condition(in), read = pvr_dead_is_read(live, set, in);

		if (!read && !(makes && condition) && !pvr_dead_does_more(in)) {
			pvr_ir_remove(ir, block, i);
			gone++;
			continue;
		}
		if (!read && in->kind == PVR_MEMORY && in->field[PVR_OP] == PVR_MEMORY_ATOMIC) {
			in->field[PVR_DST_BANK] = PVR_BANK_NONE;
			in->field[PVR_DST] = 0;
		}
		condition = (condition && !(makes && in->field[PVR_WHEN] == PVR_ALWAYS)) || pvr_reads_condition(in);
		pvr_live_step(live, set, in);
	}
	return gone;
}

bool
pvr_back_dead(struct pvr_ir *ir)
{
	unsigned gone;

	do {
		struct pvr_live live;
		uint32_t *set;

		if (!pvr_live_find(ir, &live)) {
			return false;
		}
		set = malloc(live.room * sizeof(set[0]));
		gone = 0;
		for (uint32_t b = 0; set != NULL && b < ir->n_blocks; b++) {
			gone += pvr_dead_block(ir, &live, b, set);
		}
		pvr_live_end(&live);
		if (set == NULL) {
			return pvr_ir_stop(ir, "no memory");
		}
		free(set);
	} while (gone != 0);
	return ir->wrong == NULL;
}
