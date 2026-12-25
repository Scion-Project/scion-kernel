/* SPDX-License-Identifier: MIT-0 */
/* The instances of a task among themselves: which of them go on, branches, the registers they share. */
#include "pvr_sim_parts.h"

/* the first instance says what went wrong with any */
static bool
pvr_sim_all_stop(struct pvr_sim *sims, const char *why)
{
	return pvr_sim_stop(&sims[0], why);
}

static bool
pvr_sim_all_stored(struct pvr_sim *sims, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		if (sims[i].stored > sims[i].through[PVR_SIM_MEMORY]) {
			return false;
		}
	}
	return true;
}

static unsigned
pvr_sim_going(const struct pvr_sim *sims, unsigned n)
{
	unsigned going = 0;

	for (unsigned i = 0; i < n; i++) {
		going += sims[i].level == 0;
	}
	return going;
}

/* the condition of those that go on, or behind a loop of any: a branch is for all of them */
static bool
pvr_sim_agree(struct pvr_sim *sims, unsigned n, bool *out)
{
	bool one, any = false;

	for (unsigned i = 0; i < n; i++) {
		if (sims[i].level != 0 && !sims[i].predicate_of_all) {
			continue;
		}
		if (!pvr_sim_predicate(&sims[i], false, &one)) {
			return pvr_sim_all_stop(sims, sims[i].wrong);
		}
		if (any && one != *out) {
			return pvr_sim_all_stop(sims, "a branch some instances would take and others not");
		}
		*out = one;
		any = true;
	}
	return any || pvr_sim_all_stop(sims, "a branch by a condition when no instance goes on");
}

static bool
pvr_sim_branch(struct pvr_sim *sims, unsigned n, uint32_t when, bool *taken)
{
	switch (when) {
	case PVR_BRANCH_ALWAYS:
		*taken = true;
		return true;
	case PVR_BRANCH_IF_NONE:
		*taken = pvr_sim_going(sims, n) == 0;
		return true;
	case PVR_BRANCH_IF_CLEAR:
	case PVR_BRANCH_IF_SET:
		if (!pvr_sim_agree(sims, n, taken)) {
			return false;
		}
		*taken = *taken == (when == PVR_BRANCH_IF_SET);
		return true;
	default:
		return pvr_sim_all_stop(sims, "a branch that is not known");
	}
}

bool
pvr_sim_flow(struct pvr_sim *sims, unsigned n, const uint32_t *f, unsigned length, bool *ended)
{
	bool taken = false;

	if ((f[PVR_X7] | f[PVR_X8] | f[PVR_X11] | f[PVR_X13]) != 0) {
		return pvr_sim_all_stop(sims, "a branch with a field that is not known");
	}
	switch (f[PVR_OP]) {
	case PVR_FLOW_WAIT:
		break;
	case PVR_FLOW_END:
	case PVR_FLOW_GROUP:
		if (pvr_sim_going(sims, n) != n) {
			return pvr_sim_all_stop(sims, "the end, or the group meets, with instances that are held up elsewhere");
		}
		if (!pvr_sim_all_stored(sims, n)) {
			return pvr_sim_all_stop(sims, "the end, or the group meets, with a store nobody waited for");
		}
		for (unsigned i = 0; i < n; i++) {
			if (!pvr_sim_all_given(&sims[i])) {
				return pvr_sim_all_stop(sims, sims[i].wrong);
			}
		}
		if (f[PVR_OP] == PVR_FLOW_END) {
			*ended = true;
			return true;
		}
		for (unsigned i = 0; i < n; i++) {
			if (sims[i].stored > sims[i].drained) {
				return pvr_sim_all_stop(sims, "the group meets with a store that no fence was behind");
			}
			sims[i].fence = UINT32_MAX;
		}
		sims[0].held = true;
		break;
	case PVR_FLOW_ORDER:
		if (f[PVR_OFF] != PVR_ORDER_PIXEL && f[PVR_OFF] != PVR_ORDER_RESULT) {
			return pvr_sim_all_stop(sims, "a turn that is not known");
		}
		if (pvr_sim_going(sims, n) != n) {
			return pvr_sim_all_stop(sims, "a turn while instances are held up elsewhere");
		}
		for (unsigned i = 0; i < n; i++) {
			sims[i].ordered |= 1u << f[PVR_OFF];
		}
		break;
	case PVR_FLOW_BRANCH:
		if (!pvr_sim_branch(sims, n, f[PVR_COND], &taken)) {
			return false;
		}
		break;
	default:
		return pvr_sim_all_stop(sims, "a branch that is not known");
	}
	/* thirty bits, with a sign */
	sims[0].at += taken ? (uint32_t)((int32_t)(f[PVR_OFF] << 2) >> 2) : length;
	return true;
}

/* whether an instance that goes on may do what is asked about */
static bool
pvr_sim_may(struct pvr_sim *sim, const uint32_t *f, bool *may)
{
	*may = true;
	if (f[PVR_ASKS] == 0) {
		return f[PVR_ASKS_NOT] == 0 || pvr_sim_stop(sim, "a question to nobody");
	}
	if (!pvr_sim_predicate(sim, false, may)) {
		return false;
	}
	*may = *may != (f[PVR_ASKS_NOT] != 0);
	return true;
}

static bool
pvr_sim_level(struct pvr_sim *sim, const uint32_t *f)
{
	uint32_t n = f[PVR_LEVELS];
	bool may = true;

	if (f[PVR_FIRST] == 0 && sim->levelled == 0) {
		return pvr_sim_stop(sim, "the first change of levels does not set them");
	}
	sim->level = f[PVR_FIRST] != 0 ? 0 : sim->level;
	if (sim->level == 0 && !pvr_sim_may(sim, f, &may)) {
		return false;
	}
	switch (f[PVR_OP]) {
	case PVR_MASK_IN:
		sim->level = sim->level != 0 || !may ? sim->level + n : 0;
		return n != 0 || f[PVR_FIRST] != 0 || pvr_sim_stop(sim, "levels that do not change");
	case PVR_MASK_OUT:
		sim->level -= sim->level < n ? sim->level : n;
		return n != 0 || pvr_sim_stop(sim, "levels that do not change");
	case PVR_MASK_ELSE:
		sim->level = sim->level < 2 ? 1 - sim->level : sim->level;
		return n == 1 || pvr_sim_stop(sim, "another side of more than one level");
	case PVR_MASK_LOOP:
		/* what becomes of one at 1 nobody has seen */
		if (sim->level == 1 || n != 2) {
			return pvr_sim_stop(sim, "a loop with levels that are not known");
		}
		sim->level = may ? sim->level : n;
		return true;
	case PVR_MASK_LEAVE:
		if (n != 0 || f[PVR_LEVEL] == 0) {
			return pvr_sim_stop(sim, "an instance that leaves and stays");
		}
		sim->level = sim->level == 0 && may ? f[PVR_LEVEL] : sim->level;
		return true;
	default:
		return pvr_sim_stop(sim, "levels changed in a way that is not known");
	}
}

/* what was begun with the levels as they are is through, or they would change under it */
static bool
pvr_sim_quiet(const struct pvr_sim *sim)
{
	for (unsigned unit = 0; unit < PVR_SIM_UNITS; unit++) {
		if (sim->given[unit] > sim->through[unit]) {
			return false;
		}
	}
	return true;
}

bool
pvr_sim_mask(struct pvr_sim *sims, unsigned n, const uint32_t *f)
{
	bool over;

	if ((f[PVR_LEVEL] != 0 && f[PVR_OP] != PVR_MASK_LEAVE) || (f[PVR_FIRST] != 0 && f[PVR_OP] != PVR_MASK_IN)) {
		return pvr_sim_all_stop(sims, "levels with a field that is not known");
	}
	for (unsigned i = 0; i < n; i++) {
		if ((f[PVR_OP] == PVR_MASK_OUT || f[PVR_OP] == PVR_MASK_ELSE) && !pvr_sim_quiet(&sims[i])) {
			return pvr_sim_all_stop(sims, "instances come back before what the others did is through");
		}
		if (!pvr_sim_level(&sims[i], f)) {
			return pvr_sim_all_stop(sims, sims[i].wrong);
		}
		sims[i].levelled = sims[i].count;
		sims[i].given[PVR_SIM_ARITHMETIC] = sims[i].count;
	}
	if (f[PVR_OP] == PVR_MASK_LOOP) {
		over = pvr_sim_going(sims, n) == 0;
		for (unsigned i = 0; i < n; i++) {
			sims[i].level -= over ? f[PVR_LEVELS] : 0;
			if (!pvr_sim_set_predicate(&sims[i], !over, false)) {
				return pvr_sim_all_stop(sims, sims[i].wrong);
			}
			sims[i].predicate_of_all = true;
		}
	}
	return true;
}

/* an image and a sampler are looked up once for all of them: what the core does with two nobody has seen */
static bool
pvr_sim_one_handle(struct pvr_sim *sims, unsigned n, enum pvr_kind kind)
{
	const struct pvr_sim *first = NULL;

	for (unsigned i = 0; i < n && (kind == PVR_TEXTURE || kind == PVR_TEXEL); i++) {
		if (sims[i].level != 0) {
			continue;
		}
		first = first != NULL ? first : &sims[i];
		if (sims[i].handle[0] != first->handle[0] || (kind == PVR_TEXTURE && sims[i].handle[1] != first->handle[1])) {
			return pvr_sim_all_stop(sims, "instances of a task with an image or a sampler each");
		}
	}
	return true;
}

bool
pvr_sim_together(struct pvr_sim *sims, unsigned n, const struct pvr_instruction *in,
    const struct pvr_sim_register was[PVR_SIM_LOCALS])
{
	bool move = in->kind == PVR_FLOAT && in->field[PVR_OP] == PVR_FLOAT_MOVE;

	for (unsigned r = 0; r < PVR_SIM_LOCALS; r++) {
		struct pvr_sim_register now = was[r];
		bool written = false;

		for (unsigned i = 0; i < n; i++) {
			const struct pvr_sim_register *one = &sims[i].local[r];

			if (sims[i].level != 0) {
				continue;
			}
			if (one->there && one->made == sims[i].count && one->made != was[r].made) {
				if (written && one->value != now.value && !move) {
					return pvr_sim_all_stop(sims, "a register all instances share is given more than one value");
				}
				/* moved there by several: the first one's stays */
				now = written ? now : *one;
				written = true;
			}
			for (unsigned u = 0; u < PVR_SIM_UNITS - PVR_SIM_LATE && !written; u++) {
				now.read[u] = one->read[u] > now.read[u] ? one->read[u] : now.read[u];
			}
		}
		for (unsigned i = 0; i < n && written; i++) {
			const struct pvr_sim_register *one = &sims[i].local[r];
			bool own = sims[i].level == 0 && one->there && one->made == sims[i].count && one->value == now.value;

			sims[i].foreign = (sims[i].foreign & ~(1u << r)) | (uint32_t)!own << r;
		}
		sims[0].local[r] = now;
	}
	return pvr_sim_one_handle(sims, n, in->kind);
}
