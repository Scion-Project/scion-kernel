/* SPDX-License-Identifier: MIT-0 */
#include "pvr_device.h"

#include "mm_log.h"
#include "pvr_pass_object.h"

#include "compiler/glsl_types.h"

#include <stdlib.h>

struct mm_device *
mm_device_new(struct mm_gpu *gpu)
{
	struct mm_device *dev = calloc(1, sizeof(*dev));

	if (dev == NULL) {
		mm_set_error(MM_DRIVER ": out of memory");
		return NULL;
	}
	glsl_type_singleton_init_or_ref();
	dev->gpu = pvr_gpu(gpu);
	pthread_mutex_init(&dev->counts, NULL);
	pvr_turns_begin(&dev->turns);
	pvr_blocks_begin(&dev->blocks, dev->gpu);
	mm_bo_cache_init(&dev->memory, gpu);
	pvr_common_begin(&dev->common, dev->gpu);
	pvr_slots_begin(&dev->states, dev->gpu, &dev->turns);
	pvr_shelf_begin(&dev->shelf, dev->gpu, &dev->turns);
	pvr_starts_begin(&dev->starts);
	return dev;
}

void
mm_device_destroy(struct mm_device *dev)
{
	if (dev == NULL) {
		return;
	}
	while (dev->passes != NULL) {
		struct mm_pass *pass = dev->passes;

		dev->passes = pass->next;
		free(pass->uses.ranges);
		free(pass->early.ranges);
		free(pass->parts.job);
		free(pass);
	}
	pvr_starts_end(dev);
	pvr_shelf_drop(&dev->shelf, &dev->parts_use);
	pvr_shelf_end(&dev->shelf);
	pvr_common_end(&dev->common, &dev->states);
	pvr_slots_end(&dev->states);
	mm_bo_cache_finish(&dev->memory);
	pvr_blocks_end(&dev->blocks);
	pvr_turns_end(&dev->turns);
	pthread_mutex_destroy(&dev->counts);
	glsl_type_singleton_decref();
	free(dev);
}

struct mm_gpu *
mm_device_gpu(struct mm_device *dev)
{
	return &dev->gpu->gpu;
}

struct mm_bo_cache *
mm_device_bo_cache(struct mm_device *dev)
{
	return &dev->memory;
}

/* -- what it says of itself -- */

void
mm_device_shader_stats(const struct mm_device *dev, unsigned *compiles, unsigned *hits, unsigned *stores)
{
	*compiles = __atomic_load_n(&dev->compiles, __ATOMIC_RELAXED);
	*hits = dev->cache.hits;
	*stores = dev->cache.stores;
}

void
mm_device_draw_stats(struct mm_device *dev, struct mm_draw_stats *out)
{
	pthread_mutex_lock(&dev->counts);
	*out = dev->drawn;
	pthread_mutex_unlock(&dev->counts);
}

/* the states of textures and samplers, and the shelf, which has all of a pipeline and not only its code */
void
mm_device_pool_stats(struct mm_device *dev, unsigned *state_bos, uint64_t *state_bytes, unsigned *code_bos, uint64_t *code_bytes)
{
	pthread_mutex_lock(&dev->states.lock);
	*state_bos = dev->states.n_blocks;
	*state_bytes = (uint64_t)dev->states.n_blocks * PVR_SLOT_BLOCK;
	pthread_mutex_unlock(&dev->states.lock);
	pthread_mutex_lock(&dev->shelf.lock);
	*code_bos = dev->shelf.blocks;
	*code_bytes = dev->shelf.bytes;
	pthread_mutex_unlock(&dev->shelf.lock);
}

/* a texture's state is a slot like all others: none is kept for the next texture */
void
mm_device_payload_stats(struct mm_device *dev, unsigned *free_count, uint64_t *reuses)
{
	(void)dev;
	*free_count = 0;
	*reuses = 0;
}

/* -- the memory triangles are sorted in: the kernel's here, for all programs together (drivers/gpu/pvr/job) -- */

void
mm_device_heap_stats(struct mm_device *dev, struct mm_heap_stats *out)
{
	(void)dev;
	*out = (struct mm_heap_stats){ 0 };
}

bool
mm_device_heap_line(struct mm_device *dev, char *out, size_t size)
{
	(void)dev;
	(void)out;
	(void)size;
	return false;
}

uint64_t
mm_device_heap_release(struct mm_device *dev)
{
	(void)dev;
	return 0;
}
