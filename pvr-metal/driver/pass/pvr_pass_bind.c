/* SPDX-License-Identifier: MIT-0 */
#include "pvr_pass_bind.h"

#include "mm_log.h"
#include "pvr_image_object.h"
#include "pvr_sampler_object.h"

#include <string.h>

#define PVR_BYTES_ALIGN 16u     /* a vector of floats at a constant offset is loaded in one go */

/* -- buffers -- */

/* Data that comes with the draw is copied into the pass; 0: no memory. The same as last time is where it was */
static uint64_t
pvr_pass_copy(struct mm_pass *pass, struct pvr_copy *last, const struct mm_buffer_binding *from)
{
	uint64_t gpu;
	void *to;

	if (last->bytes == from->size && memcmp(last->data, from->cpu, from->size) == 0) {
		return last->gpu;
	}
	if ((to = pvr_blocks_take(&pass->device->blocks, &pass->own, PVR_ROOM_GENERAL, from->size, PVR_BYTES_ALIGN, &gpu)) == NULL) {
		mm_set_error(MM_DRIVER ": no room in a pass for %u bytes that come with a draw", from->size);
		return 0;
	}
	memcpy(to, from->cpu, from->size);
	pass->drawn.ubo_copies++;
	pass->drawn.ubo_copy_bytes += from->size;
	last->bytes = 0;
	if (from->size <= sizeof(last->data)) {
		last->bytes = from->size;
		last->gpu = gpu;
		memcpy(last->data, from->cpu, from->size);
	}
	return gpu;
}

bool
pvr_pass_buffer(struct mm_pass *pass, const struct pvr_bound *to, unsigned index, const struct mm_buffer_binding *from, bool *changed)
{
	uint32_t bytes = from->size;
	uint64_t gpu = bytes != 0 ? from->gpu : 0;

	if (gpu == 0 && bytes != 0 && from->cpu != NULL) {
		gpu = pvr_pass_copy(pass, &pass->copy[to->stage][index], from);
	} else if (gpu == 0) {
		gpu = pvr_common_part(&pass->device->common, PVR_COMMON_NOTHING);
		bytes = 0;
	}
	if (to->bindings->buffer[index] != gpu || to->bindings->buffer_bytes[index] != bytes) {
		to->bindings->buffer[index] = gpu;
		to->bindings->buffer_bytes[index] = bytes;
		*changed = true;
	}
	return gpu != 0;
}

static bool
pvr_pass_buffers(struct mm_pass *pass, const struct pvr_bound *to, const struct pvr_wants *wants, const struct pvr_given *given, bool all, bool *changed)
{
	static const struct mm_buffer_binding none = { 0 };

	for (uint32_t left = wants->buffers & ~wants->slots; left != 0; left &= left - 1) {
		const unsigned i = (unsigned)__builtin_ctz(left);
		const struct mm_buffer_binding *from = i < MM_MAX_BUFFERS && (given->buffer_mask >> i & 1) != 0 ? &given->buffers[i] : &none;
		const uint32_t most = wants->constant_bytes[i];
		const bool written = (wants->written_buffers >> i & 1) != 0;
		bool other = false;

		if (!pvr_pass_buffer(pass, to, i, from, &other)) {
			return false;
		}
		if ((all || other) && from->gpu != 0) {
			mm_uses_add(to->uses, from->gpu, !written && most != 0 && most < from->size ? most : from->size, written,
			    written ? to->device : to->constant, i);
		}
		*changed = *changed || other;
	}
	return true;
}

/* -- textures and samplers -- */

static bool
pvr_pass_textures(const struct pvr_bound *to, const struct pvr_wants *wants, const struct pvr_given *given, bool all, bool *changed)
{
	for (uint32_t left = wants->textures; left != 0; left &= left - 1) {
		const unsigned i = (unsigned)__builtin_ctz(left);
		const struct mm_image *image = i < given->n_textures ? given->textures[i] : NULL;
		struct pvr_texture_words *words = &to->bindings->texture[i];
		bool other;

		if (image == NULL || image->state == NULL) {
			mm_set_error(MM_DRIVER ": not supported: texture %u is %s", i, image == NULL ? "not there" : "memoryless, and has nothing to read");
			return false;
		}
		if ((other = memcmp(words, &image->words, sizeof(*words)) != 0)) {
			*words = image->words;
			*changed = true;
		}
		if (all || other) {
			const struct pvr_extent extent = pvr_image_extent(image);

			mm_uses_add(to->uses, extent.gpu, extent.bytes, (wants->written_textures & given->written) >> i & 1, MM_USE_TEXTURE, i);
		}
	}
	return true;
}

static bool
pvr_pass_samplers(const struct pvr_bound *to, const struct pvr_wants *wants, const struct pvr_given *given, bool *changed)
{
	for (uint32_t left = wants->samplers; left != 0; left &= left - 1) {
		const unsigned i = (unsigned)__builtin_ctz(left);
		const struct mm_sampler *sampler = i < given->n_samplers ? given->samplers[i] : NULL;

		if (sampler == NULL) {
			mm_set_error(MM_DRIVER ": not supported: sampler %u is not there", i);
			return false;
		}
		if (to->bindings->sampler[i] != sampler->handle) {
			to->bindings->sampler[i] = sampler->handle;
			*changed = true;
		}
	}
	return true;
}

/* -- all of it -- */

static bool
pvr_pass_scratch(struct mm_pass *pass, const struct pvr_bound *to, bool *changed)
{
	const enum pvr_common_part part = pass->compute ? PVR_COMMON_GROUPS : to->stage == 0 ? PVR_COMMON_VERTICES : PVR_COMMON_FRAGMENTS;

	if (to->bindings->scratch == 0) {
		to->bindings->scratch = pvr_common_part(&pass->device->common, part);
		*changed = true;
	}
	return to->bindings->scratch != 0;
}

bool
pvr_pass_bind(struct mm_pass *pass, const struct pvr_bound *to, const struct pvr_wants *wants, const struct pvr_given *given, bool all, bool *changed)
{
	return pvr_pass_buffers(pass, to, wants, given, all, changed) && pvr_pass_textures(to, wants, given, all, changed) &&
	    pvr_pass_samplers(to, wants, given, changed) && (!wants->scratch || pvr_pass_scratch(pass, to, changed));
}
