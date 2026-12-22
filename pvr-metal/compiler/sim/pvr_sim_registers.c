/* SPDX-License-Identifier: MIT-0 */
/* The registers of a simulated shader instance, and whether what is in one is there yet. */
#include "pvr_sim_parts.h"
#include "pvr_constants.h"

bool
pvr_sim_stop(struct pvr_sim *sim, const char *why)
{
	if (sim->wrong == NULL) {
		sim->wrong = why;
	}
	return false;
}

void
pvr_sim_give(struct pvr_sim_register *reg, uint32_t value)
{
	*reg = (struct pvr_sim_register){ .value = value, .there = true };
}

static struct pvr_sim_register *
pvr_sim_register_at(struct pvr_sim *sim, uint32_t bank, uint32_t index)
{
	switch (bank) {
	case PVR_BANK_CHAIN:
		return index < PVR_SIM_CHAINS ? &sim->chain[index] : NULL;
	case PVR_BANK_LOCAL:
		return index < PVR_SIM_LOCALS ? &sim->local[index] : NULL;
	case PVR_BANK_TEMP:
		return index < (sim->temps != 0 ? sim->temps : PVR_SIM_TEMPS) ? &sim->temp[index] : NULL;
	case PVR_BANK_INPUT:
		return index < PVR_SIM_INPUTS ? &sim->input[index] : NULL;
	case PVR_BANK_SHARED:
		return index < PVR_SIM_SHAREDS ? &sim->shared[index] : NULL;
	default:
		return NULL;
	}
}

bool
pvr_sim_get_bits(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t needed, uint32_t *out)
{
	struct pvr_sim_register *reg;

	if (bank == PVR_BANK_CONSTANT) {
		return pvr_constant(index, needed, out) || pvr_sim_stop(sim, "a constant that is not known is read");
	}
	reg = bank == PVR_BANK_SPECIAL && index < PVR_SIM_SPECIALS ? &sim->special[index] : pvr_sim_register_at(sim, bank, index);
	if (reg == NULL) {
		return pvr_sim_stop(sim, "there is no such register to read");
	}
	if (!reg->there) {
		return pvr_sim_stop(sim, "a register is read that nothing was written to");
	}
	/* an arithmetic instruction hands its chain and the locals this instance wrote to the next by itself */
	if (reg->made > sim->through[reg->unit] &&
	    !(reg->unit == PVR_SIM_ARITHMETIC && (bank == PVR_BANK_CHAIN || (bank == PVR_BANK_LOCAL && (sim->foreign >> index & 1u) == 0)))) {
		return pvr_sim_stop(sim, "a register is read before its result was waited for");
	}
	if (sim->reads_late) {
		reg->read = sim->count;
	}
	*out = reg->value;
	return true;
}

bool
pvr_sim_get(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t *out)
{
	return pvr_sim_get_bits(sim, bank, index, UINT32_MAX, out);
}

bool
pvr_sim_old(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t *out)
{
	const struct pvr_sim_register *reg = pvr_sim_register_at(sim, bank, index);

	*out = reg != NULL && reg->there ? reg->value : 0;
	return reg != NULL || pvr_sim_stop(sim, "there is no such register to write");
}

bool
pvr_sim_get_pair(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint64_t *out)
{
	uint32_t low, high;

	if (!pvr_sim_get(sim, bank, index, &low) || !pvr_sim_get(sim, bank, index + 1u, &high)) {
		return false;
	}
	*out = (uint64_t)high << 32 | low;
	return true;
}

bool
pvr_sim_put(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t value, enum pvr_sim_unit unit)
{
	struct pvr_sim_register *reg = pvr_sim_register_at(sim, bank, index);

	if (reg == NULL) {
		return pvr_sim_stop(sim, "there is no such register to write");
	}
	if (reg->there && reg->unit != unit && reg->made > sim->through[reg->unit]) {
		return pvr_sim_stop(sim, "a register is written while another result is on its way to it");
	}
	if (unit != PVR_SIM_MEMORY && reg->read > sim->through[PVR_SIM_MEMORY]) {
		return pvr_sim_stop(sim, "a register is written that a load or store may not have read yet");
	}
	*reg = (struct pvr_sim_register){ .value = value, .made = sim->count, .unit = (uint8_t)unit, .there = true };
	return true;
}

void
pvr_sim_set_predicate(struct pvr_sim *sim, bool value, bool by_float)
{
	sim->predicate = (struct pvr_sim_register){ .value = value, .made = sim->count, .unit = PVR_SIM_ARITHMETIC, .there = true };
	sim->predicate_of_float = by_float;
	sim->predicate_of_all = false;
}

bool
pvr_sim_predicate(struct pvr_sim *sim, bool for_float, bool *out)
{
	if (!sim->predicate.there) {
		return pvr_sim_stop(sim, "a condition is looked at that nothing made");
	}
	if (sim->predicate.made > sim->through[PVR_SIM_ARITHMETIC] && !(for_float && sim->predicate_of_float)) {
		return pvr_sim_stop(sim, "a condition is looked at before it was waited for");
	}
	*out = sim->predicate.value != 0;
	return true;
}

void
pvr_sim_wait(struct pvr_sim *sim, uint32_t fine, uint32_t sync)
{
	for (unsigned i = 0; i < 5; i++) {
		bool wanted = i < 2 ? (sync >> i & 1u) != 0 : (fine >> (i - 2u) & 1u) != 0;
		unsigned slot = i + PVR_ISSUE_SYNC0;

		if (wanted && sim->through[sim->slot[slot].unit] < sim->slot[slot].made) {
			sim->through[sim->slot[slot].unit] = sim->slot[slot].made;
		}
	}
}
