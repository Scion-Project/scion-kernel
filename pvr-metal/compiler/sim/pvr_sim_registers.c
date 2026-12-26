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

bool
pvr_sim_open(struct pvr_sim *sim, const char *why)
{
	if (sim->open == NULL) {
		return pvr_sim_stop(sim, why);
	}
	++*sim->open;
	return true;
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

/* the instruction at work looks at it, now or later */
static void
pvr_sim_looks(const struct pvr_sim *sim, struct pvr_sim_register *reg)
{
	if (sim->unit >= PVR_SIM_LATE) {
		reg->read[sim->unit - PVR_SIM_LATE] = sim->count;
	}
}

/* whether everybody has, but for the unit that is about to write it, which does one after the other */
static bool
pvr_sim_looked(const struct pvr_sim *sim, const struct pvr_sim_register *reg, unsigned but)
{
	for (unsigned unit = PVR_SIM_LATE; unit < PVR_SIM_UNITS; unit++) {
		if (unit != but && reg->read[unit - PVR_SIM_LATE] > sim->through[unit]) {
			return false;
		}
	}
	return true;
}

bool
pvr_sim_get_bits(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t needed, uint32_t *out)
{
	struct pvr_sim_register *reg;

	if (bank == PVR_BANK_CONSTANT) {
		return pvr_constant(index, needed, out) || pvr_sim_stop(sim, "a constant that is not known is read");
	}
	if (bank == PVR_BANK_SPECIAL && (index == PVR_SPECIAL_X || index == PVR_SPECIAL_Y)) {
		return pvr_sim_stop(sim, "where the pixel is, in a way that is not known");
	}
	reg = bank == PVR_BANK_SPECIAL && index < PVR_SIM_SPECIALS ? &sim->special[index] : pvr_sim_register_at(sim, bank, index);
	if (reg == NULL) {
		return pvr_sim_stop(sim, "there is no such register to read");
	}
	if (!reg->there) {
		*out = 0;
		return pvr_sim_open(sim, "a register is read that nothing was written to");
	}
	/* an arithmetic instruction hands its chain and the locals this instance wrote to the next by itself */
	if (reg->made > sim->through[reg->unit] &&
	    !(reg->unit == PVR_SIM_ARITHMETIC && (bank == PVR_BANK_CHAIN || (bank == PVR_BANK_LOCAL && (sim->foreign >> index & 1u) == 0)))) {
		return pvr_sim_stop(sim, "a register is read before its result was waited for");
	}
	pvr_sim_looks(sim, reg);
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
	if (reg->there && (reg->unit != unit || unit >= PVR_SIM_TEXTURE) && reg->made > sim->through[reg->unit]) {
		return pvr_sim_stop(sim, "a register is written while another result is on its way to it");
	}
	if (!pvr_sim_looked(sim, reg, unit)) {
		return pvr_sim_stop(sim, "a register is written that a load, a store or a texture may not have read yet");
	}
	*reg = (struct pvr_sim_register){ .value = value, .made = sim->count, .unit = (uint8_t)unit, .there = true };
	return true;
}

bool
pvr_sim_set_predicate(struct pvr_sim *sim, bool value, bool by_float)
{
	const struct pvr_sim_register *was = &sim->predicate;

	if ((was->there && was->unit != sim->unit && was->made > sim->through[was->unit]) || !pvr_sim_looked(sim, was, PVR_SIM_UNITS)) {
		return pvr_sim_stop(sim, "a condition is made while another one is on its way or needed");
	}
	sim->predicate = (struct pvr_sim_register){ .value = value, .made = sim->count, .unit = sim->unit, .there = true };
	sim->predicate_of_float = by_float;
	sim->predicate_of_all = false;
	return true;
}

bool
pvr_sim_predicate(struct pvr_sim *sim, bool for_float, bool *out)
{
	if (!sim->predicate.there) {
		return pvr_sim_stop(sim, "a condition is looked at that nothing made");
	}
	if (sim->predicate.made > sim->through[sim->predicate.unit] && !(for_float && sim->predicate_of_float)) {
		return pvr_sim_stop(sim, "a condition is looked at before it was waited for");
	}
	pvr_sim_looks(sim, &sim->predicate);
	*out = sim->predicate.value != 0;
	return true;
}

void
pvr_sim_wait(struct pvr_sim *sim, uint32_t fine, uint32_t sync)
{
	for (unsigned i = 0; i < 5; i++) {
		bool wanted = i < 2 ? (sync >> i & 1u) != 0 : (fine >> (i - 2u) & 1u) != 0;
		unsigned slot = i + PVR_ISSUE_SYNC0;

		for (unsigned unit = 0; wanted && unit < PVR_SIM_UNITS; unit++) {
			if (sim->through[unit] < sim->slot[slot][unit]) {
				sim->through[unit] = sim->slot[slot][unit];
			}
		}
	}
}
