/* SPDX-License-Identifier: MIT-0 */
/* Dispatches: Metal's are one behind the other unless told otherwise, so there is a barrier between any two, or a job ends
 * between them (pvr_pass_parts.h). */
#include "pvr_pass_bind.h"

#include "hakios.pvr_cdm.h"
#include "mm_log.h"

#include <string.h>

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

/* -- what it reaches -- */

/* thing number i of a dispatch: its textures, and then its buffers. False: the kernel does not use it */
static bool
pvr_dispatch_reach(const struct mm_dispatch *d, unsigned i, struct pvr_reach *reach)
{
	const struct pvr_wants *wants = &d->kernel->wants;
	struct pvr_extent extent;

	if (i < MM_MAX_TEXTURES) {
		if ((wants->textures >> i & 1) == 0) {
			return false;
		}
		extent = pvr_image_extent(d->textures[i]);
		*reach = (struct pvr_reach){ extent.gpu, extent.bytes, true, (wants->written_textures & d->written) >> i & 1 };
		return true;
	}
	i -= MM_MAX_TEXTURES;
	*reach = (struct pvr_reach){ d->buffers[i].gpu, d->buffers[i].gpu != 0 ? d->buffers[i].size : 0, false, wants->written_buffers >> i & 1 };
	return wants->buffers >> i & 1;
}

static bool
pvr_dispatch_is_stale(const struct pvr_wrote *wrote, const struct mm_dispatch *d)
{
	struct pvr_reach reach;

	for (unsigned i = 0; i < MM_MAX_TEXTURES + MM_MAX_BUFFERS; i++) {
		if (pvr_dispatch_reach(d, i, &reach) && pvr_wrote_stale(wrote, &reach)) {
			return true;
		}
	}
	return false;
}

static void
pvr_dispatch_wrote(struct pvr_wrote *wrote, const struct mm_dispatch *d)
{
	struct pvr_reach reach;

	for (unsigned i = 0; i < MM_MAX_TEXTURES + MM_MAX_BUFFERS; i++) {
		if (pvr_dispatch_reach(d, i, &reach)) {
			pvr_wrote_add(wrote, &reach);
		}
	}
}

/* the job ends here, and the next one begins */
static bool
pvr_dispatch_part(struct mm_pass *pass)
{
	struct pvr_user_job job;
	struct pvr_say say = { 0 };
	enum pvr_result result;

	do {
		result = pvr_grid_end(&pass->grid, &job, &say);
	} while (pvr_pass_again(pass, &result, &say, "the end of a job between dispatches"));
	if (result != PVR_OK || !pvr_parts_add(&pass->parts, &job)) {
		return false;
	}
	pvr_grid_begin(&pass->grid, &pass->own.rooms, &pass->device->parts);
	pass->wrote = (struct pvr_wrote){ 0 };
	return true;
}

/* -- the dispatch -- */

bool
mm_dispatch_takes_pieces(void)
{
	return true;
}

static const struct pvr_part *
pvr_dispatch_piece(struct pvr_part *part, const struct mm_grid_piece *piece)
{
	if (piece == NULL) {
		return NULL;
	}
	memcpy(part->groups, piece->all_groups, sizeof(part->groups));
	memcpy(part->instances, piece->all_threads, sizeof(part->instances));
	memcpy(part->first_group, piece->first_group, sizeof(part->first_group));
	memcpy(part->first_instance, piece->first_thread, sizeof(part->first_instance));
	return part;
}

static bool
pvr_dispatch_behind(struct mm_pass *pass, const struct mm_dispatch *d)
{
	/* threadgroups of one grid may run in any order, and what one stores the others are not promised to see. Those of two parts
	 * that run at the same time do not share threadgroup memory: which piece of it is theirs, the core's number for a running
	 * group says (compiler/nir, the group's slot), and not the group's place in its part. pvr-ask asks for that: `uneven` */
	if (d->piece != NULL && d->piece->follows) {
		return true;
	}
	return pvr_dispatch_is_stale(&pass->wrote, d) ? pvr_dispatch_part(pass) : pvr_dispatch_barrier(pass);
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
	struct pvr_part part;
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
	if (!pvr_pass_bind(pass, &to, &d->kernel->wants, &given, true, &changed) || !pvr_dispatch_group(pass, d, &state) || !pvr_dispatch_behind(pass, d)) {
		return false;
	}
	state.part = pvr_dispatch_piece(&part, d->piece);
	do {
		result = pvr_grid_dispatch(&pass->grid, &state, &say);
	} while (pvr_pass_again(pass, &result, &say, "a dispatch"));
	if (result == PVR_OK) {
		pvr_dispatch_wrote(&pass->wrote, d);
		pass->drawn.draws++;
	}
	return result == PVR_OK;
}
