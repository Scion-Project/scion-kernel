/* SPDX-License-Identifier: MIT-0 */
/* Where the values of NIR are. */
#include "pvr_nir_select.h"

unsigned
pvr_nir_words(const nir_def *def)
{
	return def->bit_size == 64 ? 2 : 1;
}

unsigned
pvr_nir_all_words(const nir_def *def)
{
	return pvr_nir_words(def) * def->num_components;
}

void
pvr_nir_move(struct pvr_nir *c, struct pvr_register to, struct pvr_register from)
{
	if (to.bank != from.bank || to.index != from.index) {
		pvr_ir_put(&c->ir, pvr_make_move(to, from));
	}
}

static struct pvr_register *
pvr_nir_new(struct pvr_nir *c, const nir_def *def)
{
	return c->at[def->index] = ralloc_array(c->at, struct pvr_register, pvr_nir_all_words(def));
}

struct pvr_register
pvr_nir_make(struct pvr_nir *c, nir_def *def)
{
	const nir_intrinsic_instr *store = nir_store_reg_for_def(def);
	struct pvr_register *words = pvr_nir_new(c, def), first;

	if (store != NULL && store->intrinsic == nir_intrinsic_store_reg && nir_intrinsic_write_mask(store) == nir_component_mask(def->num_components)) {
		first = c->at[store->src[1].ssa->index][0];
	} else {
		first = pvr_ir_value(&c->ir, pvr_nir_all_words(def));
	}
	for (unsigned i = 0; i < pvr_nir_all_words(def); i++) {
		words[i] = pvr_ir_word(first, i);
	}
	return first;
}

void
pvr_nir_same(struct pvr_nir *c, nir_def *def, const struct pvr_register *words)
{
	memcpy(pvr_nir_new(c, def), words, pvr_nir_all_words(def) * sizeof(words[0]));
}

struct pvr_register
pvr_nir_word(struct pvr_nir *c, const nir_def *def, unsigned word)
{
	if (c->at[def->index] == NULL) {
		pvr_ir_stop(&c->ir, "a value is read that nothing made");
		return PVR_ZERO;
	}
	return c->at[def->index][word];
}

struct pvr_register
pvr_nir_alu_src(struct pvr_nir *c, const nir_alu_instr *alu, unsigned n)
{
	return pvr_nir_word(c, alu->src[n].src.ssa, alu->src[n].swizzle[0] * pvr_nir_words(alu->src[n].src.ssa));
}

bool
pvr_nir_can_change(const nir_def *def)
{
	return nir_load_reg_for_def(def) != NULL;
}

struct pvr_register
pvr_nir_row(struct pvr_nir *c, const nir_def *def, unsigned first, unsigned words)
{
	struct pvr_register start = pvr_nir_word(c, def, first), row;
	bool good = start.bank == PVR_BANK_VALUE || start.bank == PVR_BANK_SHARED || start.bank == PVR_BANK_INPUT;

	for (unsigned i = 1; i < words && good; i++) {
		struct pvr_register r = pvr_nir_word(c, def, first + i);

		good = r.bank == start.bank && r.index == start.index + i;
	}
	if (good || words == 1) {
		return start;
	}
	row = pvr_ir_value(&c->ir, words);
	for (unsigned i = 0; i < words; i++) {
		pvr_nir_move(c, pvr_ir_word(row, i), pvr_nir_word(c, def, first + i));
	}
	return row;
}
