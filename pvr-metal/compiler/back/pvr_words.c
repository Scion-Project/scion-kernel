/* SPDX-License-Identifier: MIT-0 */
/* The instructions as words, one block behind the other, and the distance of every branch. */
#include "pvr_back.h"

#include <stdlib.h>

/* a branch to the block that comes next anyway */
static void
pvr_words_fall(struct pvr_ir *ir)
{
	for (uint32_t b = 0; b < ir->n_blocks; b++) {
		struct pvr_ir_block *block = &ir->blocks[b];
		struct pvr_instruction *last = block->count != 0 ? &block->list[block->count - 1] : NULL;

		if (last == NULL || last->kind != PVR_FLOW || last->field[PVR_OP] != PVR_FLOW_BRANCH ||
		    last->field[PVR_COND] != PVR_BRANCH_ALWAYS || last->field[PVR_OFF] != b + 1) {
			continue;
		}
		if ((last->field[PVR_WAIT_FINE] | last->field[PVR_WAIT_SYNC]) == 0) {
			pvr_ir_remove(ir, b, block->count - 1);
		} else {
			last->field[PVR_OP] = PVR_FLOW_WAIT;
			last->field[PVR_OFF] = 0;
		}
	}
}

struct pvr_words {
	struct pvr_ir *ir;
	uint32_t *starts;               /* of each block */
	uint8_t *branch;                /* how many words each branch has, in the order they come */
	uint32_t *words;                /* where they go, or NULL: only counted */
	unsigned count, branches;
	bool grew;
};

static bool
pvr_words_is_branch(const struct pvr_instruction *in)
{
	return in->kind == PVR_FLOW && in->field[PVR_OP] == PVR_FLOW_BRANCH;
}

/* a branch over a longer way can need another word. None ever loses one again, or this would not end */
static unsigned
pvr_words_branch(struct pvr_words *w, struct pvr_instruction one, uint32_t words[2 * PVR_ISA_WORDS])
{
	struct pvr_instruction filler = pvr_make_flow(PVR_FLOW_END);
	uint8_t *length = &w->branch[w->branches++];
	unsigned n;

	one.field[PVR_OFF] = (w->starts[one.field[PVR_OFF]] - w->count) & 0x3fffffffu;
	n = pvr_isa_encode(&one, words);
	if (n > *length) {
		w->grew = true;
		*length = (uint8_t)n;
	}
	/* only one that is always taken can be short: nothing gets to the word behind it */
	while (n != 0 && n < *length) {
		n += pvr_isa_encode(&filler, words + n);
	}
	return n;
}

static bool
pvr_words_put(struct pvr_words *w, const struct pvr_instruction *in)
{
	uint32_t words[2 * PVR_ISA_WORDS];
	unsigned n = pvr_words_is_branch(in) ? pvr_words_branch(w, *in, words) : pvr_isa_encode(in, words);

	if (n == 0) {
		return pvr_ir_stop(w->ir, "an instruction there are no words for");
	}
	for (unsigned i = 0; w->words != NULL && i < n; i++) {
		w->words[w->count + i] = words[i];
	}
	w->count += n;
	return true;
}

static bool
pvr_words_pass(struct pvr_words *w)
{
	w->count = w->branches = 0;
	w->grew = false;
	for (uint32_t b = 0; b < w->ir->n_blocks; b++) {
		w->grew |= w->starts[b] != w->count;
		w->starts[b] = w->count;
		for (unsigned i = 0; i < w->ir->blocks[b].count; i++) {
			if (!pvr_words_put(w, &w->ir->blocks[b].list[i])) {
				return false;
			}
		}
	}
	return true;
}

static unsigned
pvr_words_branches(const struct pvr_ir *ir)
{
	unsigned n = 0;

	for (uint32_t b = 0; b < ir->n_blocks; b++) {
		for (unsigned i = 0; i < ir->blocks[b].count; i++) {
			n += pvr_words_is_branch(&ir->blocks[b].list[i]);
		}
	}
	return n;
}

bool
pvr_back_words(struct pvr_ir *ir, uint32_t **words, unsigned *count)
{
	struct pvr_words w = { .ir = ir };
	bool good = true;

	*words = NULL;
	*count = 0;
	pvr_words_fall(ir);
	w.starts = calloc(ir->n_blocks + 1u, sizeof(w.starts[0]));
	w.branch = calloc(pvr_words_branches(ir) + 1u, sizeof(w.branch[0]));
	if (w.starts == NULL || w.branch == NULL) {
		good = pvr_ir_stop(ir, "no memory");
	}
	do {
		good = good && pvr_words_pass(&w);
	} while (good && w.grew);
	if (good) {
		w.words = calloc(w.count + 1u, sizeof(w.words[0]));
		good = w.words != NULL ? pvr_words_pass(&w) : pvr_ir_stop(ir, "no memory");
	}
	free(w.starts);
	free(w.branch);
	if (!good) {
		free(w.words);
		return false;
	}
	*words = w.words;
	*count = w.count;
	return true;
}

bool
pvr_back(struct pvr_ir *ir, uint32_t **words, unsigned *count)
{
	*words = NULL;
	*count = 0;
	return ir->wrong == NULL && pvr_back_dead(ir) && pvr_back_places(ir) && pvr_back_registers(ir) && pvr_back_waits(ir) &&
	    pvr_back_words(ir, words, count);
}
