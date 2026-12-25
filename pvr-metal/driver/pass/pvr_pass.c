/* SPDX-License-Identifier: MIT-0 */
/* A pass begins, ends and goes. */
#include "pvr_pass_object.h"

#include "mm_log.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* -- memory -- */

uint64_t
pvr_pass_lend(struct mm_pass *pass, uint64_t bytes)
{
	struct mm_device *dev = pass->device;
	struct mm_gpu *gpu = &dev->gpu->gpu;
	struct mm_bo *bo = &pass->lent[pass->n_lent];

	if (pass->n_lent == PVR_PASS_LENT) {
		mm_set_error(MM_DRIVER ": a pass that needs more memory of its own than there is a place for");
		return 0;
	}
	if (!mm_bo_cache_take(&dev->memory, bytes, false, bo)) {
		if (!gpu->ops->bo_new(gpu->impl, bytes, false, "pvr-pass", bo)) {
			mm_set_error(MM_DRIVER ": no memory: %llu bytes for a pass", (unsigned long long)bytes);
			return 0;
		}
		mm_bo_cache_own_new(&dev->memory, bo);
		pthread_mutex_lock(&dev->memory.lock);
		dev->memory.creates++;
		pthread_mutex_unlock(&dev->memory.lock);
	}
	pass->n_lent++;
	return bo->gpu;
}

static void
pvr_pass_give_back(struct mm_pass *pass, bool over)
{
	struct mm_device *dev = pass->device;
	struct mm_gpu *gpu = &dev->gpu->gpu;

	for (unsigned i = 0; i < pass->n_lent; i++) {
		mm_bo_cache_disown(&dev->memory, pass->lent[i].gpu);
		if (over) {
			mm_bo_cache_put(&dev->memory, &pass->lent[i]);
		} else {
			gpu->ops->bo_free(gpu->impl, &pass->lent[i]);
		}
	}
	pass->n_lent = 0;
	pvr_blocks_back(&dev->blocks, &pass->own, over);
}

bool
pvr_pass_again(struct mm_pass *pass, enum pvr_result *result, struct pvr_say *say, const char *what)
{
	if (pvr_blocks_again(&pass->device->blocks, &pass->own, result, say)) {
		return true;
	}
	if (*result != PVR_OK) {
		mm_set_error(MM_DRIVER ": not supported: %s: %s", what, say->why);
	}
	return false;
}

/* -- the pass -- */

static struct mm_pass *
pvr_pass_new(struct mm_device *dev, bool compute)
{
	struct mm_pass *pass;

	pthread_mutex_lock(&dev->counts);
	if ((pass = dev->passes) != NULL) {
		dev->passes = pass->next;
	}
	pthread_mutex_unlock(&dev->counts);
	if (pass == NULL && (pass = malloc(sizeof(*pass))) != NULL) {
		memset(&pass->uses, 0, sizeof(pass->uses));
		memset(&pass->early, 0, sizeof(pass->early));
		memset(&pass->parts, 0, sizeof(pass->parts));
	}
	if (pass == NULL) {
		mm_set_error(MM_DRIVER ": out of memory");
		return NULL;
	}
	memset((uint8_t *)pass + offsetof(struct mm_pass, turn), 0, sizeof(*pass) - offsetof(struct mm_pass, turn));
	pass->uses.nr = pass->early.nr = pass->parts.n = 0;
	pass->uses.all = pass->early.all = pass->uses.dirty = pass->early.dirty = false;
	pass->device = dev;
	pass->next = NULL;
	pass->compute = compute;
	pass->turn = pvr_turn_enter(&dev->turns);
	return pass;
}

static bool
pvr_pass_fetch(struct mm_pass *pass, struct pvr_bindings *a, struct pvr_bindings *b)
{
	const uint32_t handle = pvr_common_fetch(&pass->device->common, &pass->device->states);

	a->sampler_fetch = b->sampler_fetch = handle;
	return handle != 0;
}

struct mm_pass *
mm_pass_begin(struct mm_device *dev, const struct mm_pass_desc *desc)
{
	struct mm_pass *pass = pvr_pass_new(dev, false);

	if (pass == NULL) {
		return NULL;
	}
	if (!pvr_pass_targets(pass, desc) || !pvr_pass_fetch(pass, &pass->encoder.vertex, &pass->encoder.fragment)) {
		mm_pass_destroy(pass);
		return NULL;
	}
	pass->encoder.changed = PVR_CHANGED_ALL;
	return pass;
}

struct mm_pass *
mm_compute_begin(struct mm_device *dev)
{
	struct mm_pass *pass = pvr_pass_new(dev, true);

	if (pass == NULL) {
		return NULL;
	}
	if (!pvr_pass_fetch(pass, &pass->bindings, &pass->bindings)) {
		mm_pass_destroy(pass);
		return NULL;
	}
	pvr_grid_begin(&pass->grid, &pass->own.rooms, &dev->parts);
	return pass;
}

void
mm_pass_destroy_done(struct mm_pass *pass, bool over)
{
	struct mm_device *dev;

	if (pass == NULL) {
		return;
	}
	dev = pass->device;
	pvr_pass_give_back(pass, over);
	pvr_turn_leave(&dev->turns, pass->turn);
	pthread_mutex_lock(&dev->counts);
	pass->next = dev->passes;
	dev->passes = pass;
	pthread_mutex_unlock(&dev->counts);
}

/* one that has not ended was never the GPU's */
void
mm_pass_destroy(struct mm_pass *pass)
{
	mm_pass_destroy_done(pass, pass != NULL && !pass->ended);
}

/* -- its end -- */

/* a picture that nothing is drawn in, and that leaves its targets as they are */
static bool
pvr_pass_is_nothing(const struct mm_pass *pass)
{
	return pass->compute ? pass->drawn.draws == 0 : pass->picture.list.draws == 0 && !pass->picture.pass.everywhere;
}

static struct pvr_ranges
pvr_pass_ranges(struct mm_uses *uses)
{
	mm_uses_merge(uses);
	return (struct pvr_ranges){ uses->ranges, uses->nr, uses->all };
}

static void
pvr_pass_told(struct mm_pass *pass)
{
	/* what the vertices use, the pass does */
	for (unsigned i = 0; i < pass->early.nr; i++) {
		const struct mm_range *r = &pass->early.ranges[i];

		mm_uses_add(&pass->uses, r->gpu, r->size, r->written, r->kind, r->slot);
	}
	pass->uses.all = pass->uses.all || pass->early.all;
	pass->work.early = pvr_pass_ranges(&pass->early);
	pass->work.uses = pvr_pass_ranges(&pass->uses);
	pass->work.before = pass->parts.job;
	pass->work.n_before = pass->parts.n;
	pass->drawn.passes = 1;
	pass->drawn.pass_bytes = pvr_blocks_written(&pass->own);
}

static void
pvr_pass_count(struct mm_device *dev, const struct mm_draw_stats *drawn)
{
	pthread_mutex_lock(&dev->counts);
	dev->drawn.passes += drawn->passes;
	dev->drawn.draws += drawn->draws;
	dev->drawn.pass_bytes += drawn->pass_bytes;
	dev->drawn.ubo_copies += drawn->ubo_copies;
	dev->drawn.ubo_copy_bytes += drawn->ubo_copy_bytes;
	pthread_mutex_unlock(&dev->counts);
}

/* the job is one address for both halves of a picture (gpu/pvr_hazards.h) */
bool
mm_pass_end(struct mm_pass *pass, uint64_t *job, uint64_t *none)
{
	enum pvr_result result;
	struct pvr_say say = { 0 };
	const bool nothing = pvr_pass_is_nothing(pass);

	*job = *none = 0;
	if (pass->ended) {
		mm_set_error(MM_DRIVER ": a pass that has ended ends again");
		return false;
	}
	do {
		result = nothing ? PVR_OK : pass->compute ? pvr_grid_end(&pass->grid, &pass->work.job, &say) :
		    pvr_picture_end(&pass->picture, &pass->work.job, &say);
	} while (pvr_pass_again(pass, &result, &say, "the end of a pass"));
	if (result != PVR_OK) {
		return false;
	}
	pvr_pass_told(pass);
	pvr_pass_count(pass->device, &pass->drawn);
	pass->ended = true;
	*job = nothing ? 0 : (uint64_t)(uintptr_t)&pass->work;
	return true;
}
