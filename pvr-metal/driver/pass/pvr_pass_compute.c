/* SPDX-License-Identifier: MIT-0 */
/* Dispatches: Metal's are one behind the other unless told otherwise, so there is a barrier between any two. */
#include "pvr_pass_bind.h"

#include "hakios.pvr_cdm.h"
#include "mm_log.h"

/* The memory a kernel's groups have for themselves: as much for each as the shader wants, and what the dispatch brings
 * behind that. The barrier lets the next dispatch use the same */
static bool
pvr_dispatch_group(struct mm_pass *pass, const struct mm_dispatch *d, struct pvr_dispatch_state *state)
{
	const uint64_t own = d->kernel->compiled.program.group_bytes, brought = d->kernel->compiled.facts.threadgroup_arg != 0 ? d->threadgroup_length : 0;
	const uint64_t each = (own + brought + 15) & ~15ull;

	if (own == 0) {
		return true;
	}
	if (own + brought > MM_THREADGROUP_MEMORY + PVR_GROUP_OWN) {
		mm_set_error(MM_DRIVER ": not supported: %llu bytes of threadgroup memory", (unsigned long long)(own + brought));
		return false;
	}
	if (each * PVR_CDM_GROUPS > pass->group.bytes) {
		pass->group = (struct pvr_extent){ pvr_pass_lend(pass, each * PVR_CDM_GROUPS), each * PVR_CDM_GROUPS };
	}
	state->group_memory = pass->group.gpu;
	state->group_bytes = (uint32_t)each;
	return pass->group.gpu != 0;
}

static bool
pvr_dispatch_barrier(struct mm_pass *pass)
{
	struct pvr_say say = { 0 };
	enum pvr_result result;

	do {
		result = pass->drawn.draws != 0 ? pvr_grid_barrier(&pass->grid, &say) : PVR_OK;
	} while (pvr_pass_again(pass, &result, &say, "a barrier between dispatches"));
	return result == PVR_OK;
}

static uint32_t
pvr_dispatch_mask(const struct mm_dispatch *d)
{
	uint32_t mask = 0;

	for (unsigned i = 0; i < MM_MAX_BUFFERS; i++) {
		mask |= d->buffers[i].size != 0 ? 1u << i : 0;
	}
	return mask;
}

bool
mm_pass_dispatch(struct mm_pass *pass, const struct mm_dispatch *d)
{
	const struct pvr_bound to = { &pass->bindings, &pass->uses, 0, MM_USE_COMPUTE, MM_USE_COMPUTE };
	const struct pvr_given given = { d->buffers, pvr_dispatch_mask(d), d->textures, d->samplers, d->texture_count, d->sampler_count, d->written };
	struct pvr_dispatch_state state = { .kernel = &d->kernel->kernel, .bindings = &pass->bindings,
		.groups = { d->groups[0], d->groups[1], d->groups[2] }, .size = { d->group_size[0], d->group_size[1], d->group_size[2] } };
	struct pvr_say say = { 0 };
	enum pvr_result result;
	bool changed = false;

	if (pass->ended || !pass->compute) {
		mm_set_error(MM_DRIVER ": a dispatch in a %s", pass->compute ? "pass that has ended" : "render pass");
		return false;
	}
	if (d->groups[0] == 0 || d->groups[1] == 0 || d->groups[2] == 0) {
		return true;
	}
	if (!pvr_pass_bind(pass, &to, &d->kernel->wants, &given, true, &changed) || !pvr_dispatch_group(pass, d, &state) || !pvr_dispatch_barrier(pass)) {
		return false;
	}
	do {
		result = pvr_grid_dispatch(&pass->grid, &state, &say);
	} while (pvr_pass_again(pass, &result, &say, "a dispatch"));
	pass->drawn.draws += result == PVR_OK;
	return result == PVR_OK;
}
