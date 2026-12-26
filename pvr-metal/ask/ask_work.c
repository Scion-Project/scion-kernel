/* SPDX-License-Identifier: MIT-0 */
#include "ask_work.h"

#include "compare_case.h"
#include "mmd_abi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

double
ask_now_ms(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec * 1e3 + (double)now.tv_nsec / 1e6;
}

/* what is missing is said, and the caller goes on with nothing: each call of the driver's refuses that */
static bool
work_there(const void *thing, const char *what)
{
	if (thing == NULL) {
		fprintf(stderr, "pvr-ask: %s: %s\n", what, mmd_last_error());
	}
	return thing != NULL;
}

/* -- things -- */

struct NmbBuffer *
ask_buffer(struct ask_gpu *gpu, const void *bytes, size_t n)
{
	struct NmbBuffer *buffer = mmd_buffer_new(gpu->device, n, 0, bytes);

	work_there(buffer, "a buffer");
	return buffer;
}

void *
ask_bytes_of(struct NmbBuffer *buffer)
{
	return mmd_buffer_contents(buffer);
}

struct NmbTextureDescriptor
ask_describe(uint64_t type, uint64_t format, uint64_t width, uint64_t height, uint64_t usage)
{
	return (struct NmbTextureDescriptor){ .type = type, .format = format, .width = width, .height = height, .depth = 1, .levels = 1, .samples = 1,
	    .array_length = 1, .usage = usage };
}

struct NmbTexture *
ask_texture(struct ask_gpu *gpu, const struct NmbTextureDescriptor *t, const void *texels)
{
	struct NmbTexture *texture = mmd_texture_new(gpu->device, t);
	const uint32_t each = compare_texel(t->format);

	if (!work_there(texture, "a texture") || texels == NULL) {
		return texture;
	}
	for (uint32_t layer = 0; layer < compare_layers(t); layer++) {
		for (uint32_t level = 0; level < t->levels; level++) {
			uint64_t region[6] = { 0 };

			compare_level(t, level, region + 3);
			if (!mmd_texture_replace(texture, region, level, layer, (const uint8_t *)texels + compare_place(t, layer, level), region[3] * each,
			    region[3] * region[4] * each, region[3] * region[4] * region[5] * each)) {
				work_there(NULL, "texels for a texture");
				return NULL;
			}
		}
	}
	return texture;
}

struct NmbTexture *
ask_target(struct ask_gpu *gpu, uint64_t format, uint64_t width, uint64_t height)
{
	const struct NmbTextureDescriptor t = ask_describe(ASK_2D, format, width, height, ASK_TARGET | ASK_READ);

	return ask_texture(gpu, &t, NULL);
}

struct NmbSampler *
ask_sampler(struct ask_gpu *gpu, uint64_t filter, uint64_t mips)
{
	const struct NmbSamplerDescriptor d = { .min_filter = filter, .mag_filter = filter, .mip_filter = mips, .normalized = 1, .max_anisotropy = 1, .lod_max = 1000 };
	struct NmbSampler *sampler = mmd_sampler_new(gpu->device, &d);

	work_there(sampler, "a sampler");
	return sampler;
}

void *
ask_texels(struct NmbTexture *texture)
{
	struct NmbTextureDescriptor t;
	void *texels;

	mmd_texture_describe(texture, &t);
	const uint64_t row = t.width * compare_texel(t.format), all = row * t.height;
	const uint64_t region[6] = { 0, 0, 0, t.width, t.height, 1 };

	texels = calloc(1, all);
	if (texels == NULL || !mmd_texture_get_bytes(texture, texels, row, all, all, region, 0, 0)) {
		fprintf(stderr, "pvr-ask: a texture cannot be read: %s\n", mmd_last_error());
		exit(1);
	}
	return texels;
}

void
ask_shown(struct ask_answer *a, const char *what, struct NmbTexture *texture)
{
	struct NmbTextureDescriptor t;
	void *texels = ask_texels(texture);

	mmd_texture_describe(texture, &t);
	t.type = ASK_2D;
	t.levels = t.array_length = t.depth = 1;
	ask_picture(a, what, &t, texels);
	free(texels);
}

bool
ask_done(struct NmbCommandBuffer *commands)
{
	char why[256] = "";

	if (!mmd_command_buffer_commit(commands)) {
		fprintf(stderr, "pvr-ask: not sent: %s\n", mmd_last_error());
		return false;
	}
	if (mmd_command_buffer_wait(commands, 0) == 0 && mmd_command_buffer_status(commands) == 4) {
		return true;
	}
	mmd_command_buffer_error(commands, why, sizeof(why));
	fprintf(stderr, "pvr-ask: the GPU did not do it: %s\n", why);
	return false;
}

/* -- a kernel -- */

static struct NmbFunction *
work_function(struct ask_gpu *gpu, const char *name)
{
	struct NmbFunction *function = mmd_function_new(gpu->library, name);

	work_there(function, name);
	return function;
}

static bool
work_bind(struct NmbEncoder *e, uint32_t stage, struct NmbTexture *const *textures, unsigned n, struct NmbSampler *sampler)
{
	for (unsigned i = 0; i < n; i++) {
		if (textures[i] != NULL && !mmd_encoder_set_texture(e, stage, textures[i], i)) {
			return false;
		}
	}
	return sampler == NULL || mmd_encoder_set_sampler(e, stage, sampler, 0);
}

/* the biggest group that divides the threads: smaller ones at the end are a question of their own */
static uint64_t
work_group(uint64_t threads)
{
	uint64_t size = threads < 32 ? threads : 32;

	while (threads % size != 0) {
		size--;
	}
	return size;
}

bool
ask_kernel_in(struct ask_gpu *gpu, struct NmbCommandBuffer *commands, const struct ask_kernel *k)
{
	struct NmbFunction *function = work_function(gpu, k->name);
	struct NmbComputePipeline *pipeline = function != NULL ? mmd_compute_pipeline_new(gpu->device, function) : NULL;
	struct NmbEncoder *e = mmd_compute_encoder_new(commands);
	uint64_t threads[3], group[3];
	bool good = work_there(pipeline, k->name) && work_there(e, "an encoder") && mmd_compute_set_pipeline(e, pipeline);

	for (unsigned i = 0; i < 3; i++) {
		threads[i] = k->threads[i] != 0 ? k->threads[i] : 1;
		group[i] = k->group[i] != 0 ? k->group[i] : i == 0 ? work_group(threads[0]) : 1;
	}
	for (unsigned i = 0; i < ASK_BUFFERS && good; i++) {
		good = k->buffers[i] == NULL || mmd_encoder_set_buffer(e, 0, k->buffers[i], 0, i);
	}
	good = good && (k->bytes_n == 0 || mmd_encoder_set_bytes(e, 0, k->bytes, k->bytes_n, k->bytes_at)) &&
	    (k->group_memory == 0 || mmd_compute_set_threadgroup_memory(e, k->group_memory, 0)) &&
	    work_bind(e, 0, k->textures, ASK_TEXTURES, k->sampler) && mmd_compute_dispatch(e, threads, group, true) && mmd_encoder_end(e);
	return good || work_there(NULL, k->name);
}

bool
ask_kernel(struct ask_gpu *gpu, const struct ask_kernel *k)
{
	struct NmbCommandBuffer *commands = mmd_command_buffer_new(gpu->queue);

	return ask_kernel_in(gpu, commands, k) && ask_done(commands);
}

/* -- a pass -- */

struct NmbRenderPassDescriptor
ask_pass_of(struct NmbTexture *color, struct NmbTexture *depth)
{
	struct NmbRenderPassDescriptor pass = { .array_length = 0, .samples = 1 };
	struct NmbTextureDescriptor t;

	mmd_texture_describe(color != NULL ? color : depth, &t);
	pass.width = t.width;
	pass.height = t.height;
	if (color != NULL) {
		pass.colors[0] = (struct NmbPassAttachment){ .texture = color, .load = 2, .store = 1, .clear = { 0.25, 0.5, 0.75, 1 } };
	}
	if (depth != NULL) {
		pass.depth = (struct NmbPassAttachment){ .texture = depth, .load = 2, .store = 1, .clear = { 1 } };
	}
	return pass;
}

static uint64_t
work_format(struct NmbTexture *texture)
{
	struct NmbTextureDescriptor t = { 0 };

	if (texture != NULL) {
		mmd_texture_describe(texture, &t);
	}
	return t.format;
}

static struct NmbColorAttachment
work_blended(uint64_t format, uint32_t blend)
{
	/* one, and one less the alpha of what is drawn; or one, and one */
	const uint64_t kept = blend == 1 ? 5 : 1;

	return (struct NmbColorAttachment){ .format = format, .write_mask = 15, .blending = blend != 0, .source_rgb = 1, .destination_rgb = kept, .source_alpha = 1,
	    .destination_alpha = kept };
}

static struct NmbRenderPipeline *
work_pipeline(struct ask_gpu *gpu, const struct NmbRenderPassDescriptor *pass, const struct ask_draw *d)
{
	struct NmbRenderPipelineDescriptor p = { .samples = pass->samples, .rasterization = 1, .topology = d->primitive == ASK_POINTS ? 1 : d->primitive == ASK_LINES ? 2 : 3 };

	p.vertex = work_function(gpu, d->vertex);
	p.fragment = work_function(gpu, d->fragment);
	if (p.vertex == NULL || p.fragment == NULL) {
		return NULL;
	}
	for (unsigned i = 0; i < 8; i++) {
		if (pass->colors[i].texture != NULL) {
			p.colors[i] = work_blended(work_format(pass->colors[i].texture), d->blend);
		}
	}
	p.depth_format = work_format(pass->depth.texture);
	p.stencil_format = work_format(pass->stencil.texture);
	return mmd_render_pipeline_new(gpu->device, &p);
}

static bool
work_draw(struct ask_gpu *gpu, struct NmbEncoder *e, const struct NmbRenderPassDescriptor *pass, const struct ask_draw *d)
{
	struct NmbRenderPipeline *pipeline = work_pipeline(gpu, pass, d);
	const uint32_t instances = d->instances != 0 ? d->instances : 1;

	return pipeline != NULL && mmd_render_set_pipeline(e, pipeline) &&
	    (d->depth == NULL || (mmd_render_set_depth_stencil(e, mmd_depth_stencil_new(gpu->device, d->depth)) &&
	    mmd_render_set_stencil_reference(e, d->stencil, d->stencil))) &&
	    (d->corners == NULL || mmd_encoder_set_buffer(e, 1, d->corners, 0, 0)) &&
	    (d->bytes_n == 0 || mmd_encoder_set_bytes(e, 1, d->bytes, d->bytes_n, 1)) && work_bind(e, 2, &d->texture, 1, d->sampler) &&
	    (d->indices != NULL ? mmd_render_draw_indexed(e, d->primitive, d->count, 0, d->indices, 0, instances, 0, 0) :
	    mmd_render_draw(e, d->primitive, 0, d->count, instances, 0));
}

bool
ask_pass_in(struct ask_gpu *gpu, struct NmbCommandBuffer *commands, const struct NmbRenderPassDescriptor *pass, const struct ask_draw *draws, unsigned n)
{
	struct NmbEncoder *e = mmd_render_encoder_new(commands, pass);
	bool good = work_there(e, "a pass");

	for (unsigned i = 0; i < n && good; i++) {
		good = work_draw(gpu, e, pass, &draws[i]) || work_there(NULL, draws[i].fragment);
	}
	return good && (mmd_encoder_end(e) || work_there(NULL, "a pass's end"));
}

bool
ask_pass(struct ask_gpu *gpu, const struct NmbRenderPassDescriptor *pass, const struct ask_draw *draws, unsigned n)
{
	struct NmbCommandBuffer *commands = mmd_command_buffer_new(gpu->queue);

	return ask_pass_in(gpu, commands, pass, draws, n) && ask_done(commands);
}
