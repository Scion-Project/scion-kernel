/* SPDX-License-Identifier: MIT-0 */
/* The simulated shader instance from its first instruction to its end: conditions, waits, branches. */
#include "pvr_sim_parts.h"

#define PVR_SIM_MOST    1000000u

void
pvr_sim_reset(struct pvr_sim *sim)
{
	struct pvr_sim_memory memory = sim->memory;
	uint32_t most = sim->most, temps = sim->temps;

	memset(sim, 0, sizeof(*sim));
	sim->memory = memory;
	sim->most = most;
	sim->temps = temps;
}

static bool
pvr_sim_flow(struct pvr_sim *sim, const uint32_t *f, unsigned length, bool *ended)
{
	bool condition;

	if ((f[PVR_X7] | f[PVR_X8] | f[PVR_X11] | f[PVR_X13]) != 0) {
		return pvr_sim_stop(sim, "a branch with a field that is not known");
	}
	switch (f[PVR_OP]) {
	case PVR_FLOW_WAIT:
		sim->at += length;
		return true;
	case PVR_FLOW_END:
		*ended = true;
		return sim->stored <= sim->through[PVR_SIM_MEMORY] || pvr_sim_stop(sim, "the end, with a store nobody waited for");
	case PVR_FLOW_GROUP:
		sim->at += length;
		sim->held = true;
		return sim->stored <= sim->through[PVR_SIM_MEMORY] || pvr_sim_stop(sim, "the group meets, with a store nobody waited for");
	case PVR_FLOW_BRANCH:
		break;
	default:
		return pvr_sim_stop(sim, "a branch that is not known");
	}
	switch (f[PVR_COND]) {
	case PVR_BRANCH_ALWAYS:
		condition = true;
		break;
	case PVR_BRANCH_IF_CLEAR:
	case PVR_BRANCH_IF_SET:
		if (!pvr_sim_predicate(sim, false, &condition)) {
			return false;
		}
		condition = condition == (f[PVR_COND] == PVR_BRANCH_IF_SET);
		break;
	default:
		return pvr_sim_stop(sim, "a branch that is not known");
	}
	/* thirty bits, with a sign */
	sim->at += condition ? (uint32_t)((int32_t)(f[PVR_OFF] << 2) >> 2) : length;
	return true;
}

static bool
pvr_sim_one(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	sim->reads_late = in->kind == PVR_MEMORY;
	switch (in->kind) {
	case PVR_FLOAT: return pvr_sim_float(sim, in);
	case PVR_INTEGER: return pvr_sim_integer(sim, in);
	case PVR_BITS: return pvr_sim_bits(sim, in);
	case PVR_CONVERT: return pvr_sim_convert(sim, in);
	case PVR_MATH: return pvr_sim_math(sim, in);
	case PVR_MEMORY: return pvr_sim_memory(sim, in);
	default: return pvr_sim_stop(sim, "an instruction that is not known");
	}
}

/* everything but a branch: whether it runs, what it does, who is told */
static bool
pvr_sim_step(struct pvr_sim *sim, const struct pvr_instruction *in, unsigned length)
{
	const uint32_t *f = in->field;
	enum pvr_sim_unit unit = in->kind == PVR_MEMORY ? PVR_SIM_MEMORY :
	    in->kind == PVR_MATH || in->kind == PVR_CONVERT ? PVR_SIM_SLOW : PVR_SIM_ARITHMETIC;
	bool runs = true;

	if (f[PVR_WHEN] != PVR_ALWAYS) {
		if (f[PVR_WHEN] != PVR_IF_CLEAR && f[PVR_WHEN] != PVR_IF_SET) {
			return pvr_sim_stop(sim, "an instruction with a condition that is not known");
		}
		if (!pvr_sim_predicate(sim, in->kind == PVR_FLOAT, &runs)) {
			return false;
		}
		runs = runs == (f[PVR_WHEN] == PVR_IF_SET);
	}
	if (runs && !pvr_sim_one(sim, in)) {
		return false;
	}
	if (f[PVR_ISSUE] != PVR_ISSUE_NONE) {
		if ((unit == PVR_SIM_ARITHMETIC) && f[PVR_ISSUE] > PVR_ISSUE_SYNC1) {
			return pvr_sim_stop(sim, "an arithmetic instruction tells a counter that is not for it");
		}
		if (unit == PVR_SIM_SLOW && f[PVR_ISSUE] < PVR_ISSUE_FINE0) {
			return pvr_sim_stop(sim, "a slow instruction tells a counter that is not for it");
		}
		sim->slot[f[PVR_ISSUE]].made = sim->count;
		sim->slot[f[PVR_ISSUE]].unit = (uint8_t)unit;
	}
	sim->at += length;
	return true;
}

bool
pvr_sim_go_on(struct pvr_sim *sim, const uint32_t *words, unsigned n)
{
	uint32_t most = sim->most != 0 ? sim->most : PVR_SIM_MOST;
	bool ended = false;

	sim->held = false;
	while (!ended && !sim->held) {
		struct pvr_instruction in;
		unsigned length;

		if (sim->at >= n) {
			return pvr_sim_stop(sim, "the shader goes on behind its last word");
		}
		length = pvr_isa_decode(words + sim->at, n - sim->at, &in);
		if (length == 0) {
			return pvr_sim_stop(sim, "words that are no instruction");
		}
		if (++sim->count > most) {
			return pvr_sim_stop(sim, "the shader does not end");
		}
		pvr_sim_wait(sim, 0, in.field[PVR_WAIT_SYNC]);
		if (in.kind == PVR_FLOW) {
			pvr_sim_wait(sim, in.field[PVR_WAIT_FINE], 0);
			if (!pvr_sim_flow(sim, in.field, length, &ended)) {
				return false;
			}
			continue;
		}
		if (!pvr_sim_step(sim, &in, length)) {
			return false;
		}
		pvr_sim_wait(sim, in.field[PVR_WAIT_FINE], 0);
	}
	return true;
}

bool
pvr_sim_run(struct pvr_sim *sim, const uint32_t *words, unsigned n)
{
	sim->at = 0;
	sim->wrong = NULL;
	return pvr_sim_go_on(sim, words, n);
}
