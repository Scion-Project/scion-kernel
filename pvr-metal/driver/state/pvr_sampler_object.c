/* SPDX-License-Identifier: MIT-0 */
/* Samplers in memory, where shaders name them by a handle. */
#include "pvr_sampler_object.h"

#include <stdlib.h>
#include <string.h>

#include "mm_image.h"
#include "mm_log.h"
#include "mm_state.h"

#include "pvr_bindings.h"
#include "pvr_device.h"
#include "pvr_sampler.h"

struct mm_sampler *
mm_sampler_new_packed(struct mm_device *device, const uint32_t words[8])
{
	struct mm_sampler *sampler = calloc(1, sizeof(*sampler));

	if (sampler == NULL) {
		mm_set_error(MM_DRIVER ": out of memory for a sampler");
		return NULL;
	}
	sampler->device = device;
	memcpy(sampler->words, words, sizeof(sampler->words));
	if (!pvr_slot_take(&device->states, 1, &sampler->state)) {
		free(sampler);
		return NULL;
	}
	memcpy(sampler->state.words, words, PVR_SAMPLER_WORDS * sizeof(words[0]));
	sampler->handle = pvr_handle(sampler->state.gpu);
	return sampler;
}

struct mm_sampler *
mm_sampler_new(struct mm_device *device, uint32_t min_filter, uint32_t mag_filter, uint32_t s_address, uint32_t t_address)
{
	const struct mm_own_sampler plain = { .min_filter = min_filter, .mag_filter = mag_filter, .address = { s_address, t_address, 0 },
		.max_anisotropy = 1, .normalized = true };
	uint32_t words[8];

	if (!mm_sampler_pack(&plain, words)) {
		mm_set_error(MM_DRIVER ": not supported: a sampler with filters %u and %u, addresses %u and %u", min_filter, mag_filter, s_address,
		    t_address);
		return NULL;
	}
	return mm_sampler_new_packed(device, words);
}

const uint32_t *
mm_sampler_words(const struct mm_sampler *sampler)
{
	return sampler->words;
}

void
mm_sampler_destroy(struct mm_sampler *sampler)
{
	if (sampler != NULL) {
		pvr_slot_give(&sampler->device->states, &sampler->state);
	}
	free(sampler);
}
