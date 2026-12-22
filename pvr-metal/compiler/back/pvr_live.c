/* SPDX-License-Identifier: MIT-0 */
#include "pvr_live.h"
#include "pvr_operands.h"

#include <stdlib.h>
#include <string.h>

void
pvr_live_step(const struct pvr_live *live, uint32_t *set, const struct pvr_instruction *in)
{
	struct pvr_operand op[PVR_OPERANDS_MOST];
	unsigned n = pvr_operands(in, op);

	for (unsigned pass = 0; pass < 2; pass++) {
		for (unsigned i = 0; i < n; i++) {
			if (in->field[op[i].bank] != PVR_BANK_VALUE || op[i].written != (pass == 0) || (op[i].written && op[i].kept)) {
				continue;
			}
			for (unsigned w = 0; w < op[i].words; w++) {
				uint32_t word = pvr_live_word(live, in->field[op[i].bank + 1u] + w);

				if (op[i].written) {
					pvr_live_drop(set, word);
				} else {
					pvr_live_add(set, word);
				}
			}
		}
	}
}

/* one block again; whether its start changed */
static bool
pvr_live_block(const struct pvr_ir *ir, struct pvr_live *live, uint32_t block, uint32_t *set)
{
	const struct pvr_ir_block *b = &ir->blocks[block];
	uint32_t *out = pvr_live_out(live, block), *in = pvr_live_in(live, block);

	for (unsigned k = 0; k < 2; k++) {
		for (unsigned i = 0; b->next[k] != PVR_IR_NOWHERE && i < live->room; i++) {
			out[i] |= pvr_live_in(live, b->next[k])[i];
		}
	}
	memcpy(set, out, live->room * sizeof(set[0]));
	for (unsigned i = b->count; i-- > 0;) {
		pvr_live_step(live, set, &b->list[i]);
	}
	if (memcmp(set, in, live->room * sizeof(set[0])) == 0) {
		return false;
	}
	memcpy(in, set, live->room * sizeof(set[0]));
	return true;
}

bool
pvr_live_find(struct pvr_ir *ir, struct pvr_live *live)
{
	uint32_t *set;
	bool changed = true;

	memset(live, 0, sizeof(*live));
	live->first = calloc(ir->n_values + 1u, sizeof(live->first[0]));
	if (live->first == NULL) {
		return pvr_ir_stop(ir, "no memory");
	}
	for (unsigned i = 0; i < ir->n_values; i++) {
		live->first[i] = live->words;
		live->words += ir->words[i];
	}
	live->room = live->words / 32 + 1;
	live->in = calloc((size_t)live->room * ir->n_blocks, sizeof(live->in[0]));
	live->out = calloc((size_t)live->room * ir->n_blocks, sizeof(live->out[0]));
	set = calloc(live->room, sizeof(set[0]));
	if (live->in == NULL || live->out == NULL || set == NULL) {
		free(set);
		pvr_live_end(live);
		return pvr_ir_stop(ir, "no memory");
	}
	while (changed) {
		changed = false;
		for (uint32_t b = ir->n_blocks; b-- > 0;) {
			changed |= pvr_live_block(ir, live, b, set);
		}
	}
	free(set);
	return true;
}

void
pvr_live_end(struct pvr_live *live)
{
	free(live->first);
	free(live->in);
	free(live->out);
	memset(live, 0, sizeof(*live));
}
