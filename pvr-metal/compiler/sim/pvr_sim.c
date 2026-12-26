/* SPDX-License-Identifier: MIT-0 */
/* The simulated task from its first instruction to its end: whose turn it is, conditions, waits. */
#include "pvr_sim_parts.h"

#define PVR_SIM_MOST    1000000u

void
pvr_sim_reset(struct pvr_sim *sim)
{
	struct pvr_sim_memory memory = sim->memory;
	uint32_t most = sim->most, temps = sim->temps, *open = sim->open;

	memset(sim, 0, sizeof(*sim));
	sim->memory = memory;
	sim->open = open;
	sim->most = most;
	sim->temps = temps;
}

static bool
pvr_sim_one(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	switch (in->kind) {
	case PVR_FLOAT: return pvr_sim_float(sim, in);
	case PVR_INTEGER: return pvr_sim_integer(sim, in);
	case PVR_BITS: return pvr_sim_bits(sim, in);
	case PVR_CONVERT: return pvr_sim_convert(sim, in);
	case PVR_MATH: return pvr_sim_math(sim, in);
	case PVR_MEMORY: return pvr_sim_memory(sim, in);
	case PVR_TEXTURE: return pvr_sim_texture(sim, in);
	case PVR_TEXEL: return pvr_sim_texel(sim, in);
	case PVR_VARYING: return pvr_sim_varying(sim, in);
	case PVR_RESULT: return pvr_sim_result(sim, in);
	case PVR_PIXEL: return pvr_sim_color(sim, in);
	case PVR_PIXEL_LOAD: return pvr_sim_color_load(sim, in);
	default: return pvr_sim_stop(sim, "an instruction that is not known");
	}
}

static enum pvr_sim_unit
pvr_sim_unit_of(enum pvr_kind kind)
{
	switch (kind) {
	case PVR_MEMORY: return PVR_SIM_MEMORY;
	case PVR_MATH:
	case PVR_CONVERT: return PVR_SIM_SLOW;
	case PVR_TEXTURE: return PVR_SIM_TEXTURE;
	case PVR_TEXEL: return PVR_SIM_TEXEL;
	case PVR_VARYING: return PVR_SIM_VARYING;
	case PVR_RESULT: return PVR_SIM_RESULT;
	case PVR_PIXEL:
	case PVR_PIXEL_LOAD: return PVR_SIM_PIXEL;
	default: return PVR_SIM_ARITHMETIC;
	}
}

/* who is told when an instruction is through. That is so whether this instance has any part in it or not */
static bool
pvr_sim_tell(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	enum pvr_sim_unit unit = pvr_sim_unit_of(in->kind);
	uint32_t issue = in->field[PVR_ISSUE];

	sim->given[unit] = sim->count;
	if (issue == PVR_ISSUE_NONE) {
		return unit < PVR_SIM_TEXTURE || pvr_sim_stop(sim, "an instruction that has to tell somebody and does not");
	}
	if (unit == PVR_SIM_ARITHMETIC && issue > PVR_ISSUE_SYNC1) {
		return pvr_sim_stop(sim, "an arithmetic instruction tells a counter that is not for it");
	}
	if ((unit == PVR_SIM_SLOW || unit >= PVR_SIM_TEXTURE) && issue < PVR_ISSUE_FINE0) {
		return pvr_sim_stop(sim, "a slow instruction tells a counter that is not for it");
	}
	if (issue <= PVR_ISSUE_SYNC1 && (in->field[PVR_WAIT_SYNC] >> (issue - PVR_ISSUE_SYNC0) & 1u) != 0) {
		return pvr_sim_stop(sim, "an instruction tells the counter it waits for");
	}
	if (in->kind == PVR_RESULT && in->field[PVR_OP] != PVR_RESULT_WORD && in->field[PVR_OP] != PVR_RESULT_LAST_WORD &&
	    (in->field[PVR_WAIT_FINE] >> (issue - PVR_ISSUE_FINE0) & 1u) == 0) {
		return pvr_sim_stop(sim, "a fragment's result that does not wait for itself");
	}
	sim->slot[issue][unit] = sim->count;
	return true;
}

/* everything but branches and levels: whether it runs, what it does */
static bool
pvr_sim_step(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	bool runs = true;

	/* a fragment's result and its colours have no condition; the first asks for one itself */
	if (f[PVR_WHEN] == 0 && (in->kind == PVR_RESULT || in->kind == PVR_PIXEL)) {
		return pvr_sim_one(sim, in);
	}
	if (f[PVR_WHEN] != PVR_ALWAYS) {
		if (f[PVR_WHEN] != PVR_IF_CLEAR && f[PVR_WHEN] != PVR_IF_SET) {
			return pvr_sim_stop(sim, "an instruction with a condition that is not known");
		}
		if (!pvr_sim_predicate(sim, in->kind == PVR_FLOAT, &runs)) {
			return false;
		}
		runs = runs == (f[PVR_WHEN] == PVR_IF_SET);
	}
	return !runs || pvr_sim_one(sim, in);
}

/* one instruction of every instance that goes on: all read before any of them writes what they share */
static bool
pvr_sim_steps(struct pvr_sim *sims, unsigned n, const struct pvr_instruction *in)
{
	struct pvr_sim_register was[PVR_SIM_LOCALS];

	if (!pvr_sim_quads(sims, n, in)) {
		return false;
	}
	memcpy(was, sims[0].local, sizeof(was));
	for (unsigned i = 0; i < n; i++) {
		memcpy(sims[i].local, was, sizeof(was));
		if ((sims[i].level == 0 && !pvr_sim_step(&sims[i], in)) || !pvr_sim_tell(&sims[i], in)) {
			return pvr_sim_stop(&sims[0], sims[i].wrong);
		}
	}
	return pvr_sim_together(sims, n, in, was);
}

/* the instruction at sims[0].at */
static bool
pvr_sim_next(struct pvr_sim *sims, unsigned n, const struct pvr_instruction *in, unsigned length, bool *ended)
{
	bool flow = in->kind == PVR_FLOW, alone = !flow && in->kind != PVR_MASK && pvr_sim_unit_of(in->kind) >= PVR_SIM_LATE, good;
	uint32_t before[PVR_SIM_TASK][PVR_SIM_UNITS];

	for (unsigned i = 0; i < n; i++) {
		memcpy(before[i], sims[i].through, sizeof(before[i]));
		sims[i].count++;
		sims[i].unit = (uint8_t)pvr_sim_unit_of(in->kind);
		pvr_sim_wait(&sims[i], flow ? in->field[PVR_WAIT_FINE] : 0, in->field[PVR_WAIT_SYNC]);
	}
	if (sims[0].levelled > sims[0].through[PVR_SIM_ARITHMETIC]) {
		return pvr_sim_stop(&sims[0], "an instruction before the levels were waited for");
	}
	if (flow) {
		return pvr_sim_flow(sims, n, in->field, length, ended);
	}
	good = in->kind == PVR_MASK ? pvr_sim_mask(sims, n, in->field) : pvr_sim_steps(sims, n, in);
	for (unsigned i = 0; good && i < n; i++) {
		if (in->kind == PVR_MASK && !pvr_sim_tell(&sims[i], in)) {
			return pvr_sim_stop(&sims[0], sims[i].wrong);
		}
		/* a load, a store, a texture and their like wait in their own unit: what is behind them goes on */
		if (alone) {
			memcpy(sims[i].through, before[i], sizeof(before[i]));
		}
		pvr_sim_wait(&sims[i], in->field[PVR_WAIT_FINE], 0);
	}
	sims[0].at += good ? length : 0;
	return good;
}

bool
pvr_sim_go_on(struct pvr_sim *sims, unsigned n, const uint32_t *words, unsigned count)
{
	uint32_t most = sims[0].most != 0 ? sims[0].most : PVR_SIM_MOST;
	bool ended = false;

	sims[0].held = false;
	while (!ended && !sims[0].held) {
		struct pvr_instruction in;
		unsigned length;

		if (sims[0].at >= count) {
			return pvr_sim_stop(&sims[0], "the shader goes on behind its last word");
		}
		length = pvr_isa_decode(words + sims[0].at, count - sims[0].at, &in);
		if (length == 0) {
			return pvr_sim_stop(&sims[0], "words that are no instruction");
		}
		if (sims[0].count >= most) {
			return pvr_sim_stop(&sims[0], "the shader does not end");
		}
		if (!pvr_sim_next(sims, n, &in, length, &ended)) {
			return false;
		}
	}
	return true;
}

bool
pvr_sim_run_task(struct pvr_sim *sims, unsigned n, const uint32_t *words, unsigned count)
{
	sims[0].at = 0;
	sims[0].wrong = NULL;
	if (n == 0 || n > PVR_SIM_TASK) {
		return pvr_sim_stop(&sims[0], "a task has 1 to 128 instances");
	}
	return pvr_sim_go_on(sims, n, words, count);
}

bool
pvr_sim_run(struct pvr_sim *sim, const uint32_t *words, unsigned count)
{
	return pvr_sim_run_task(sim, 1, words, count);
}
