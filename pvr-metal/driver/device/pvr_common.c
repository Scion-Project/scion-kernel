/* SPDX-License-Identifier: MIT-0 */
#include "pvr_common.h"

#include "hakios.pvr_scratch.h"
#include "mm_log.h"
#include "pvr_bindings.h"
#include "pvr_sampler.h"

#include <string.h>

#define PVR_NOTHING_BYTES       0x10000u

static const struct {
	uint32_t bytes;
	const char *what;
} pvr_common_parts[PVR_COMMON_PARTS] = {
	[PVR_COMMON_VERTICES] = { PVR71_SCRATCH_VERTICES * PVR71_SCRATCH_CLUSTER, "pvr-scratch-vertices" },
	[PVR_COMMON_FRAGMENTS] = { PVR71_SCRATCH_FRAGMENTS * PVR71_SCRATCH_CLUSTER, "pvr-scratch-fragments" },
	[PVR_COMMON_GROUPS] = { PVR71_SCRATCH_GROUPS * PVR71_SCRATCH_CLUSTER, "pvr-scratch-groups" },
	[PVR_COMMON_NOTHING] = { PVR_NOTHING_BYTES, "pvr-nothing" },
};

void
pvr_common_begin(struct pvr_common *common, struct pvr_gpu *gpu)
{
	*common = (struct pvr_common){ .gpu = gpu };
	pthread_mutex_init(&common->lock, NULL);
}

void
pvr_common_end(struct pvr_common *common, struct pvr_slots *slots)
{
	if (common->fetch.words != NULL) {
		pvr_slot_give(slots, &common->fetch);
	}
	for (unsigned i = 0; i < PVR_COMMON_PARTS; i++) {
		if (common->part[i].gpu != 0) {
			common->gpu->gpu.ops->bo_free(common->gpu->gpu.impl, &common->part[i]);
		}
	}
	pthread_mutex_destroy(&common->lock);
}

uint64_t
pvr_common_part(struct pvr_common *common, enum pvr_common_part part)
{
	uint64_t gpu;

	pthread_mutex_lock(&common->lock);
	if (common->part[part].gpu == 0 && !common->gpu->ops->heap_new(common->gpu->gpu.impl, PVR_USER_GENERAL, pvr_common_parts[part].bytes,
	    pvr_common_parts[part].what, &common->part[part])) {
		memset(&common->part[part], 0, sizeof(common->part[part]));
		mm_set_error(MM_DRIVER ": no memory: %u bytes for %s", pvr_common_parts[part].bytes, pvr_common_parts[part].what);
	}
	gpu = common->part[part].gpu;
	pthread_mutex_unlock(&common->lock);
	return gpu;
}

uint32_t
pvr_common_fetch(struct pvr_common *common, struct pvr_slots *slots)
{
	uint32_t word[PVR_SAMPLER_WORDS], handle = 0;

	pthread_mutex_lock(&common->lock);
	if (common->fetch.words == NULL && pvr_slot_take(slots, 1, &common->fetch)) {
		pvr_sampler_state(&pvr_sampler_fetch, word);
		memcpy(common->fetch.words, word, sizeof(word));
	}
	if (common->fetch.words != NULL) {
		handle = pvr_handle(common->fetch.gpu);
	}
	pthread_mutex_unlock(&common->lock);
	return handle;
}
