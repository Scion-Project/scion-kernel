/* SPDX-License-Identifier: MIT-0 */
#include "compare.h"

#include "mmd_abi.h"

#include <stdlib.h>
#include <string.h>

#define PLAY_CONSTANTS  64u

static void
play_wrong(const char *what)
{
	fprintf(stderr, "pvr-compare: the file: %s\n", what);
	exit(1);
}

static const void *
play_bytes(const struct compare_piece *p, uint32_t least)
{
	if (p == NULL || p->bytes < least) {
		play_wrong("a piece is not there");
	}
	return p + 1;
}

/* -- functions -- */

/* a stage's own library, or the one for all of them */
static struct NmbLibrary *
play_library(struct compare_play *play, uint32_t stage)
{
	const struct compare_piece *own = compare_find(play->is, COMPARE_LIBRARY, stage, 0);
	const char *path = play_bytes(own != NULL ? own : compare_find(play->is, COMPARE_LIBRARY, 0, 0), 2);
	struct compare_case library;
	struct NmbLibrary *made;

	if (!compare_open(&library, path)) {
		play_wrong(path);
	}
	made = mmd_library_new(play->device, library.bytes, library.n, library.n < 4 || memcmp(library.bytes, "MTLB", 4) != 0);
	compare_close(&library);
	return made;
}

static bool
play_function(struct compare_play *play, uint32_t stage)
{
	const char *name = play_bytes(compare_find(play->is, COMPARE_FUNCTION, stage, 0), 2);
	const struct compare_piece *p;
	struct NmbConstant constants[PLAY_CONSTANTS];
	struct NmbLibrary *library = play_library(play, stage);
	uint32_t n = 0;

	if (library == NULL) {
		return false;
	}
	while (n < PLAY_CONSTANTS && (p = compare_find(play->is, COMPARE_CONSTANT, stage, n)) != NULL) {
		const struct compare_constant *c = play_bytes(p, sizeof(*c));

		constants[n++] = (struct NmbConstant){ c->type, c->index, c->named ? c->name : NULL, c->bytes, c->length };
	}
	play->function[stage] = n != 0 ? mmd_function_new_specialized(library, name, constants, n) : mmd_function_new(library, name);
	return play->function[stage] != NULL;
}

/* -- what is bound -- */

static bool
play_keep(struct compare_play *play, const struct compare_piece *p, struct NmbTexture *texture, struct NmbBuffer *buffer)
{
	if (play->n_kept == sizeof(play->kept) / sizeof(play->kept[0])) {
		play_wrong("too much is bound");
	}
	play->kept[play->n_kept++] = (struct compare_kept){ p->kind, p->stage, p->index, texture, buffer };
	return texture != NULL || buffer != NULL;
}

static struct NmbTexture *
play_texture(struct compare_play *play, const struct compare_piece *p)
{
	const struct NmbTextureDescriptor *t = play_bytes(p, sizeof(*t));
	const uint8_t *texels = (const uint8_t *)(t + 1);
	const uint32_t each = compare_texel(t->format);
	struct NmbTexture *texture = mmd_texture_new(play->device, t);
	bool good = texture != NULL;

	play_bytes(p, (uint32_t)(sizeof(*t) + compare_place(t, compare_layers(t), 0)));
	for (uint32_t layer = 0; layer < compare_layers(t) && good; layer++) {
		for (uint32_t level = 0; level < t->levels && good; level++) {
			uint64_t region[6] = { 0 };

			compare_level(t, level, region + 3);
			good = mmd_texture_replace(texture, region, level, layer, texels + compare_place(t, layer, level), region[3] * each,
			    region[3] * region[4] * each, region[3] * region[4] * region[5] * each);
		}
	}
	if (!good && texture != NULL) {
		mmd_texture_release(texture);
		texture = NULL;
	}
	return play_keep(play, p, texture, NULL) ? texture : NULL;
}

static bool
play_bind_one(struct compare_play *play, struct NmbEncoder *e, const struct compare_piece *p)
{
	struct NmbTexture *texture;
	struct NmbBuffer *buffer;

	switch (p->kind) {
	case COMPARE_BUFFER:
		buffer = mmd_buffer_new(play->device, p->bytes, 0, p + 1);
		return play_keep(play, p, NULL, buffer) && mmd_encoder_set_buffer(e, p->stage, buffer, 0, p->index);
	case COMPARE_TEXTURE:
		texture = play_texture(play, p);
		return texture != NULL && mmd_encoder_set_texture(e, p->stage, texture, p->index);
	case COMPARE_SAMPLER: {
		struct NmbSampler *sampler = mmd_sampler_new(play->device, play_bytes(p, sizeof(struct NmbSamplerDescriptor)));

		return sampler != NULL && mmd_encoder_set_sampler(e, p->stage, sampler, p->index);
	}
	case COMPARE_GROUP_MEMORY:
		return mmd_compute_set_threadgroup_memory(e, *(const uint32_t *)play_bytes(p, 4), p->index);
	default:
		return true;
	}
}

static bool
play_bind(struct compare_play *play, struct NmbEncoder *e)
{
	const struct compare_piece *p = NULL;

	while ((p = compare_next(play->is, p)) != NULL) {
		if (!play_bind_one(play, e, p)) {
			return false;
		}
	}
	return true;
}

/* -- done -- */

static struct NmbEncoder *
play_pass(struct compare_play *play, struct NmbCommandBuffer *commands)
{
	struct NmbRenderPassDescriptor pass = { .array_length = 0, .samples = 1 };

	for (uint32_t i = 0; i <= COMPARE_DEPTH; i++) {
		const struct compare_piece *p = compare_find(play->is, COMPARE_TARGET, 0, i);
		struct NmbPassAttachment *to = i == COMPARE_DEPTH ? &pass.depth : &pass.colors[i];
		const struct NmbTextureDescriptor *t;

		if (p == NULL) {
			continue;
		}
		t = play_bytes(p, sizeof(*t));
		pass.width = t->width;
		pass.height = t->height;
		*to = (struct NmbPassAttachment){ .texture = play_texture(play, p), .load = 1, .store = 1 };
		if (to->texture == NULL) {
			return NULL;
		}
	}
	return mmd_render_encoder_new(commands, &pass);
}

/* a depth that is always taken, where there is one */
static bool
play_depth(struct compare_play *play, struct NmbEncoder *e)
{
	const struct NmbStencil none = { .compare = 7, .read_mask = ~0u, .write_mask = ~0u };
	const struct NmbDepthStencilDescriptor always = { .compare = 7, .write = 1, .front = none, .back = none };
	struct NmbDepthStencil *state;

	if (compare_find(play->is, COMPARE_TARGET, 0, COMPARE_DEPTH) == NULL) {
		return true;
	}
	state = mmd_depth_stencil_new(play->device, &always);
	return state != NULL && mmd_render_set_depth_stencil(e, state);
}

static bool
play_draw(struct compare_play *play, struct NmbCommandBuffer *commands)
{
	struct NmbRenderPipelineDescriptor d = *(const struct NmbRenderPipelineDescriptor *)play_bytes(compare_find(play->is, COMPARE_PIPELINE, 0, 0), sizeof(d));
	const struct compare_draw *draw = play_bytes(compare_find(play->is, COMPARE_DRAW, 0, 0), sizeof(*draw));
	struct NmbRenderPipeline *pipeline;
	struct NmbEncoder *e;

	d.vertex = play->function[COMPARE_VERTEX];
	d.fragment = play->function[COMPARE_FRAGMENT];
	pipeline = mmd_render_pipeline_new(play->device, &d);
	return pipeline != NULL && (e = play_pass(play, commands)) != NULL && mmd_render_set_pipeline(e, pipeline) &&
	    play_depth(play, e) && mmd_render_set_blend_color(e, draw->blend) && play_bind(play, e) &&
	    mmd_render_draw(e, draw->primitive, draw->start, draw->count, draw->instances, 0) && mmd_encoder_end(e);
}

static bool
play_groups(struct compare_play *play, struct NmbCommandBuffer *commands)
{
	const struct compare_groups *g = play_bytes(compare_find(play->is, COMPARE_GROUPS, 0, 0), sizeof(*g));
	struct NmbComputePipeline *pipeline = mmd_compute_pipeline_new(play->device, play->function[COMPARE_COMPUTE]);
	struct NmbEncoder *e;

	return pipeline != NULL && (e = mmd_compute_encoder_new(commands)) != NULL && mmd_compute_set_pipeline(e, pipeline) && play_bind(play, e) &&
	    mmd_compute_dispatch(e, g->threads, g->group, true) && mmd_encoder_end(e);
}

bool
compare_play(struct compare_play *play, struct NmbDevice *device, const struct compare_case *is)
{
	const bool compute = compare_find(is, COMPARE_FUNCTION, COMPARE_COMPUTE, 0) != NULL;
	struct NmbCommandBuffer *commands;

	*play = (struct compare_play){ .is = is, .device = device };
	if (!(compute ? play_function(play, COMPARE_COMPUTE) : play_function(play, COMPARE_VERTEX) && play_function(play, COMPARE_FRAGMENT))) {
		return false;
	}
	commands = mmd_command_buffer_new(mmd_queue_new(device));
	return (compute ? play_groups(play, commands) : play_draw(play, commands)) && mmd_command_buffer_commit(commands) &&
	    mmd_command_buffer_wait(commands, 0) == 0 && mmd_command_buffer_status(commands) == 4;
}

uint8_t *
compare_play_read(const struct compare_play *play, const struct compare_piece *after)
{
	const uint32_t kind = after->kind & ~(uint32_t)COMPARE_AFTER;
	const struct compare_kept *k = play->kept;
	uint8_t *bytes = calloc(1, after->bytes + 1u);

	while (k < play->kept + play->n_kept && (k->kind != kind || k->stage != after->stage || k->index != after->index)) {
		k++;
	}
	if (bytes == NULL || k == play->kept + play->n_kept) {
		play_wrong("something after that was not before");
	}
	if (k->buffer != NULL) {
		memcpy(bytes, mmd_buffer_contents(k->buffer), after->bytes);
		return bytes;
	}
	const struct NmbTextureDescriptor *t = play_bytes(after, sizeof(*t));
	const uint32_t each = compare_texel(t->format);

	for (uint32_t layer = 0; layer < compare_layers(t); layer++) {
		for (uint32_t level = 0; level < t->levels; level++) {
			uint64_t region[6] = { 0 };

			compare_level(t, level, region + 3);
			if (!mmd_texture_get_bytes(k->texture, bytes + compare_place(t, layer, level), region[3] * each, region[3] * region[4] * each,
			    region[3] * region[4] * region[5] * each, region, level, layer)) {
				play_wrong("a texture that cannot be read back");
			}
		}
	}
	return bytes;
}
