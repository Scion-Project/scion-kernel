/* SPDX-License-Identifier: MIT-0 */
/* What a picture is drawn to, and the shaders its tiles start with. */
#include "pvr_pass_object.h"

#include "mm_log.h"
#include "mm_texels.h"

#include "util/format/u_format.h"

#include <string.h>

/* rows of a target that has no memory but what this pass gives it */
#define PVR_LENT_ROW    64u             /* pixels: a multiple of it */

static bool
pvr_target_no(const char *what, unsigned i, const char *why)
{
	mm_set_error(MM_DRIVER ": not supported: the %s attachment %u of a pass: %s", what, i, why);
	return false;
}

/* what is wrong with the shape of an image a pass writes; NULL: nothing */
static const char *
pvr_target_shape_refusal(const struct mm_pass_desc *desc, const struct mm_image *image)
{
	uint32_t width, height;

	mm_image_level(image, 0, &width, &height, NULL, NULL);
	if (width < desc->width || height < desc->height) {
		return "it is smaller than the pass";
	}
	if (image->seen.type == PVR_IMAGE_1D || image->seen.type == PVR_IMAGE_3D || image->layers != 1) {
		return "it is not one layer of a 2D texture";
	}
	return NULL;
}

/* what is wrong with an attachment of any kind; NULL: nothing */
static const char *
pvr_target_refusal(const struct mm_pass_desc *desc, const struct mm_image *image, uint32_t load, uint32_t store)
{
	const bool many = desc->sample_count > 1;
	const char *why = pvr_target_shape_refusal(desc, image);

	if (why != NULL) {
		return why;
	}
	if (store == MM_STORE_RESOLVE && !many) {
		return "samples made one, of a pass with one sample a pixel";
	}
	/* a texture of several samples is as one without memory, always (mm_image_new_msaa) */
	if (image->base != 0 && many) {
		return "a texture of one sample, in a pass of several a pixel";
	}
	if (image->base == 0 && (load == MM_LOAD_LOAD || store == MM_STORE_STORE)) {
		return many ? "samples loaded or stored, which are in tiles only" : "a memoryless texture that is loaded or stored";
	}
	return NULL;
}

static enum pvr_start
pvr_target_starts(uint32_t load)
{
	return load == MM_LOAD_LOAD ? PVR_START_IMAGE : load == MM_LOAD_CLEAR ? PVR_START_CLEAR : PVR_START_WHATEVER;
}

/* How far apart the bits of x and y are in the core's order depends on the powers of two level 0 was made. That is not always
 * the next one for the level's own sides: level 1 of 129 pixels is 64, in rows of 128 */
static void
pvr_target_order(const struct mm_image *image, uint32_t *width, uint32_t *height)
{
	const uint32_t level = image->seen.first_level;
	const struct pvr_size *log2 = &image->layout.log2;

	*width = log2->width > level ? 1u << (log2->width - level) : 1;
	*height = log2->height > level ? 1u << (log2->height - level) : 1;
}

/* -- colours -- */

static struct pvr_target_place
pvr_target_in_memory(const struct mm_image *image, uint64_t gpu)
{
	struct pvr_target_place place = { .address = gpu, .stride = image->row / pvr_pixel_info(image->seen.pixel)->bytes };

	if (place.stride == 0) {
		pvr_target_order(image, &place.width, &place.height);
	}
	return place;
}

/* Memory for the samples of a target, in an order only the core knows: the texture's, or some of the pass's. They are in it
 * where the triangles are more than the core can sort at once, and no longer than the pass */
static uint64_t
pvr_target_samples(struct mm_pass *pass, const struct mm_image *image, unsigned slot, uint64_t *bytes)
{
	*bytes = pvr_layout_samples_bytes(image->seen.pixel, pass->width, pass->height, pass->samples_log2);
	if (image->samples == 0) {
		return pvr_pass_lend(pass, *bytes);
	}
	mm_uses_add(&pass->uses, image->samples, *bytes, true, MM_USE_TARGET, slot);
	return image->samples;
}

/* where a target is; one that lives in tiles only gets memory too, for when the triangles are more than the core can sort at
 * once (struct pvr_picture_state.again) */
static bool
pvr_target_place(struct mm_pass *pass, struct pvr_pass_target *t, unsigned slot, struct pvr_target_place *place)
{
	const uint32_t bytes = pvr_pixel_info(t->image->seen.pixel)->bytes;
	uint64_t all;

	if (pass->samples_log2 != 0) {
		*place = (struct pvr_target_place){ .address = pvr_target_samples(pass, t->image, slot, &all) };
		return place->address != 0;
	}
	if (t->memoryless) {
		const uint32_t row = (pass->width + PVR_LENT_ROW - 1) & ~(PVR_LENT_ROW - 1);

		*place = (struct pvr_target_place){ .address = pvr_pass_lend(pass, (uint64_t)row * pass->height * bytes), .stride = row };
		return place->address != 0;
	}
	*place = pvr_target_in_memory(t->image, t->extent.gpu);
	return true;
}

/* A target as a texture of a start shader: what is in its memory, whatever swizzle it is sampled with */
static bool
pvr_target_texture(struct mm_pass *pass, const struct pvr_pass_target *t, const struct pvr_target_place *place, struct pvr_texture_words *words)
{
	struct pvr_image seen = t->image->seen;
	uint32_t word[PVR_IMAGE_WORDS];
	uint64_t gpu;
	void *cpu;

	pvr_view_components((enum pvr_format_view)t->image->format->view, seen.swizzle);
	if (t->memoryless || place->stride != 0) {
		seen = (struct pvr_image){ .type = pass->samples_log2 != 0 ? PVR_IMAGE_2D : PVR_IMAGE_LINEAR, .pixel = seen.pixel,
			.width = pass->width, .height = pass->height, .depth = 1, .layers = 1, .levels = 1, .level_count = 1,
			.stride = place->stride, .samples_log2 = pass->samples_log2, .address = place->address,
			.swizzle = { seen.swizzle[0], seen.swizzle[1], seen.swizzle[2], seen.swizzle[3] } };
	}
	if (!pvr_image_state(&seen, word)) {
		mm_set_error(MM_DRIVER ": not supported: a target of %ux%u pixels, level %u, rows of %u at 0x%llx", seen.width, seen.height,
		    seen.first_level, seen.stride, (unsigned long long)seen.address);
		return false;
	}
	if ((cpu = pvr_blocks_take(&pass->device->blocks, &pass->own, PVR_ROOM_STATES, sizeof(word), sizeof(word), &gpu)) == NULL) {
		mm_set_error(MM_DRIVER ": out of memory for a pass");
		return false;
	}
	memcpy(cpu, word, sizeof(word));
	*words = pvr_image_words(&seen, gpu);
	return true;
}

/* the colour as the start shader reads it */
static void
pvr_target_clear(uint32_t word[4], const float clear[4], enum pipe_format format)
{
	for (unsigned i = 0; i < 4; i++) {
		if (util_format_is_pure_uint(format)) {
			word[i] = clear[i] > 0 ? (uint32_t)MIN2((double)clear[i], 4294967295.0) : 0;
		} else if (util_format_is_pure_sint(format)) {
			word[i] = (uint32_t)(int32_t)CLAMP((double)clear[i], -2147483648.0, 2147483647.0);
		} else {
			memcpy(&word[i], &clear[i], sizeof(word[i]));
		}
	}
}

/* the image that gets the average of each pixel's samples when the tile ends */
static bool
pvr_pass_resolve(struct mm_pass *pass, const struct mm_pass_desc *desc, unsigned i, struct pvr_target_place *place)
{
	const struct mm_image *to = desc->colors[i].resolve;
	const struct mm_image *from = desc->colors[i].image;
	const char *why = to == NULL ? "samples made one, and no texture for it" : pvr_target_shape_refusal(desc, to);
	struct pvr_extent extent;

	if (why == NULL && to->base == 0) {
		why = "samples made one in a memoryless texture";
	} else if (why == NULL && to->format->mtl != from->format->mtl) {
		why = "samples made one in a texture of another format";
	} else if (why == NULL && util_format_is_pure_integer(mm_pipe_format(from->format->mtl))) {
		why = "whole numbers have no average";
	}
	if (why != NULL) {
		return pvr_target_no("colour", i, why);
	}
	extent = pvr_image_level_extent(to, 0);
	*place = pvr_target_in_memory(to, extent.gpu);
	mm_uses_add(&pass->uses, extent.gpu, extent.bytes, true, MM_USE_TARGET, i);
	return true;
}

static bool
pvr_pass_color(struct mm_pass *pass, const struct mm_pass_desc *desc, unsigned i, struct pvr_picture_target *target)
{
	const struct mm_pass_color *c = &desc->colors[i];
	struct pvr_pass_target *t = &pass->target[i];
	const char *why = pvr_target_refusal(desc, c->image, c->load, c->store);

	if (why != NULL || !pvr_format_is_target(c->image->format)) {
		return pvr_target_no("colour", i, why != NULL ? why : MM_NOT_A_TARGET);
	}
	*t = (struct pvr_pass_target){ .image = c->image, .extent = pvr_image_level_extent(c->image, 0), .format = c->image->format->mtl,
		.load = (uint8_t)c->load, .store = (uint8_t)c->store, .memoryless = c->image->base == 0 };
	target->pixel = c->image->seen.pixel;
	target->starts = pvr_target_starts(c->load);
	target->stores = c->store == MM_STORE_STORE;
	if (!pvr_target_place(pass, t, i, &target->image)) {
		return false;
	}
	if (!t->memoryless) {
		mm_uses_add(&pass->uses, t->extent.gpu, t->extent.bytes, target->stores, MM_USE_TARGET, i);
	}
	return c->store != MM_STORE_RESOLVE || pvr_pass_resolve(pass, desc, i, &target->resolved);
}

/* -- depth and stencil: two images, as the shared layer has them -- */

/* Memory of a plane, and how large the core is to take it for. One without any gets some here, as a colour does */
static struct pvr_extent
pvr_plane_place(struct mm_pass *pass, const struct mm_image *image, unsigned slot, uint32_t *width, uint32_t *height)
{
	struct pvr_extent extent = pvr_image_level_extent(image, 0);

	*width = *height = 0;
	if (pass->samples_log2 != 0) {
		extent.gpu = pvr_target_samples(pass, image, slot, &extent.bytes);
		return extent;
	}
	pvr_target_order(image, width, height);
	extent.bytes = mm_image_level_bytes(image, 0);
	if (extent.gpu == 0) {
		extent.gpu = pvr_pass_lend(pass, extent.bytes);
	}
	return extent;
}

static bool
pvr_pass_plane(struct mm_pass *pass, const struct mm_pass_desc *desc, bool stencil, struct pvr_picture_state *state)
{
	const struct mm_pass_zs *zs = stencil ? &desc->stencil : &desc->depth;
	struct pvr_picture_plane *plane = stencil ? &state->stencil : &state->depth;
	uint64_t *address = stencil ? &state->stencil_address : &state->depth_address;
	const char *what = stencil ? "stencil" : "depth";
	struct pvr_extent extent;
	uint32_t width, height;
	const char *why;

	if (zs->image == NULL) {
		return true;
	}
	if ((why = pvr_target_refusal(desc, zs->image, zs->load, zs->store)) != NULL) {
		return pvr_target_no(what, 0, why);
	}
	if (zs->store == MM_STORE_RESOLVE) {
		return pvr_target_no(what, 0, "samples made one, which only colours are");
	}
	if (mm_zs_format_kind(zs->image->format->mtl) != (stencil ? 2u : 1u) || zs->image->row != 0) {
		return pvr_target_no(what, 0, zs->image->row != 0 ? "a texture in rows" : "another format");
	}
	extent = pvr_plane_place(pass, zs->image, MM_MAX_COLORS + stencil, &width, &height);
	if (state->depth_width != 0 && (state->depth_width != width || state->depth_height != height)) {
		return pvr_target_no(what, 0, "it is of another size than the depth attachment");
	}
	state->depth_width = width;
	state->depth_height = height;
	if (zs->image->base != 0) {
		mm_uses_add(&pass->uses, extent.gpu, extent.bytes, zs->store == MM_STORE_STORE, MM_USE_TARGET, MM_MAX_COLORS + stencil);
	}
	*plane = (struct pvr_picture_plane){ .here = true, .starts = pvr_target_starts(zs->load), .stores = zs->store == MM_STORE_STORE };
	*address = extent.gpu;
	state->depth_bytes += (uint32_t)extent.bytes;
	if (stencil) {
		pass->has_stencil = true;
		state->clear_stencil = (uint8_t)zs->clear_stencil;
	} else {
		pass->has_depth = true;
		state->depth_kind = zs->image->seen.pixel == PVR_PIXEL_DEPTH16_UNORM ? PVR_DEPTH_16 : PVR_DEPTH_32F;
		state->clear_depth = zs->clear_depth;
	}
	return extent.gpu != 0;
}

/* -- the shaders tiles start with -- */

/* again: every target as it is in memory; else what the pass says. No shader where nobody asks for anything */
static bool
pvr_pass_start(struct mm_pass *pass, const struct pvr_picture_state *state, bool again, const struct pvr_bindings *b, struct pvr_picture_start *start)
{
	struct pvr_start_state s;
	bool gives = false;

	memset(&s, 0, sizeof(s));
	s.samples_log2 = pass->samples_log2;
	for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
		if (state->target[i].pixel == PVR_PIXEL_NONE) {
			continue;
		}
		s.target[i].begins = again || state->target[i].starts == PVR_START_IMAGE ? PVR_BEGINS_TEXTURE :
		    state->target[i].starts == PVR_START_CLEAR ? PVR_BEGINS_COLOR : PVR_BEGINS_ANYHOW;
		if (s.target[i].begins == PVR_BEGINS_ANYHOW) {
			continue;
		}
		s.target[i].format = mm_pipe_format(pass->target[i].format);
		s.target[i].at = pass->target[i].at;
		gives = true;
	}
	start->bindings = b;
	start->shader = gives ? pvr_starts_find(pass->device, &s) : NULL;
	return !gives || start->shader != NULL;
}

static bool
pvr_pass_starts(struct mm_pass *pass, const struct mm_pass_desc *desc, struct pvr_picture_state *state, struct pvr_bindings *b)
{
	uint32_t color[MM_MAX_COLORS][4] = { { 0 } };
	uint8_t at[PVR_STORES_MOST];
	uint64_t gpu;
	void *cpu;

	pvr_picture_words(state, at);
	for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
		struct pvr_pass_target *t = &pass->target[i];

		if (state->target[i].pixel == PVR_PIXEL_NONE) {
			continue;
		}
		t->at = at[i];
		pvr_target_clear(color[i], desc->colors[i].clear, mm_pipe_format(t->format));
		if (!pvr_target_texture(pass, t, &state->target[i].image, &b->texture[i])) {
			return false;
		}
	}
	if ((cpu = pvr_blocks_take(&pass->device->blocks, &pass->own, PVR_ROOM_GENERAL, sizeof(color), 16, &gpu)) == NULL) {
		mm_set_error(MM_DRIVER ": out of memory for a pass");
		return false;
	}
	memcpy(cpu, color, sizeof(color));
	b->buffer[PVR_START_COLORS] = gpu;
	b->buffer_bytes[PVR_START_COLORS] = sizeof(color);
	b->sampler_fetch = pvr_common_fetch(&pass->device->common, &pass->device->states);
	return b->sampler_fetch != 0 && pvr_pass_start(pass, state, false, b, &state->start) && pvr_pass_start(pass, state, true, b, &state->again);
}

/* A pass that does not say how wide or how high it is (renderTargetWidth, renderTargetHeight: only CoreAnimation does) is as its
 * smallest attachment. 0: it has none either */
static uint32_t
pvr_pass_side(const struct mm_pass_desc *desc, bool down)
{
	uint32_t least = down ? desc->height : desc->width, side[2];

	if (least != 0) {
		return least;
	}
	for (unsigned i = 0; i < MM_MAX_COLORS + 2; i++) {
		const struct mm_image *image = i < MM_MAX_COLORS ? desc->colors[i].image : i == MM_MAX_COLORS ? desc->depth.image : desc->stencil.image;

		if (image != NULL) {
			mm_image_level(image, 0, &side[0], &side[1], NULL, NULL);
			least = least == 0 ? side[down] : MIN2(least, side[down]);
		}
	}
	return least;
}

bool
pvr_pass_targets(struct mm_pass *pass, const struct mm_pass_desc *desc)
{
	struct pvr_picture_state state = { .width = pvr_pass_side(desc, false), .height = pvr_pass_side(desc, true) };
	struct pvr_bindings bindings = { 0 };
	struct pvr_say say = { 0 };
	enum pvr_result result;

	if (!pvr_device_samples(desc->sample_count, &pass->samples_log2)) {
		mm_set_error(MM_DRIVER ": not supported: a pass of %u samples a pixel (MM_MSAA=1: 4)", desc->sample_count);
		return false;
	}
	state.samples_log2 = pass->samples_log2;
	pass->width = state.width;
	pass->height = state.height;
	for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
		if (desc->colors[i].image != NULL && !pvr_pass_color(pass, desc, i, &state.target[i])) {
			return false;
		}
	}
	if (!pvr_pass_plane(pass, desc, false, &state) || !pvr_pass_plane(pass, desc, true, &state) ||
	    !pvr_pass_starts(pass, desc, &state, &bindings)) {
		return false;
	}
	do {
		result = pvr_picture_begin(&pass->picture, &state, &pass->own.rooms, &say);
	} while (pvr_pass_again(pass, &result, &say, "a render pass"));
	return result == PVR_OK;
}
