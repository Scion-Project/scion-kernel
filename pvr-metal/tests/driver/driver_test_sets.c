/* SPDX-License-Identifier: MIT-0 */
/* Argument buffers through Metal's own calls: a program writes the names of buffers, textures and samplers into a buffer,
 * and the shader (tests/air/sets.py) looks at what they name. Run on the software core, so what comes out is what was read. */
#include "driver_test.h"

#include "../core/pvr_core.h"
#include "../pvr_fake_memory.h"
#include "../pvr_stream_test.h"

#include "mm_objects.h"
#include "mmd_abi.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define SETS_THREADS    256u            /* 32 x 8 texels */
#define SETS_RESULTS    6u              /* of a thread */
#define SETS_WIDTH      32u
#define SETS_HEIGHT     16u
#define SETS_AT         64u             /* where in its buffer the set begins, and each number in its own */
#define SETS_FLOATS     125u            /* RGBA32Float */
#define SETS_BGRA       80u

/* what the kernel's struct is, as Metal lays it out */
struct sets_set {
	uint64_t numbers;
	float add, nothing;
	uint64_t looks[2], sampler, inner;
	float scale, nothing2;
	uint32_t step, nothing3;
};

struct sets {
	NmbDevice *device;
	struct pvr_core core;
	NmbQueue *queue;
	NmbTexture *texture[3];                 /* the last one is half as wide */
	float texels[4][SETS_HEIGHT][SETS_WIDTH][4];
	NmbSampler *sampler;
	NmbBuffer *out, *set, *numbers;
};

/* -- objects -- */

static NmbTexture *
sets_texture(struct sets *s, unsigned n, uint32_t width)
{
	const struct NmbTextureDescriptor desc = { .type = 2, .format = SETS_FLOATS, .width = width, .height = SETS_HEIGHT, .levels = 1, .samples = 1, .usage = 1 };
	const uint64_t all[6] = { 0, 0, 0, width, SETS_HEIGHT, 1 };
	NmbTexture *texture = mmd_texture_new(s->device, &desc);

	for (unsigned i = 0; i < SETS_HEIGHT * SETS_WIDTH * 4u; i++) {
		s->texels[n][i / 4u / SETS_WIDTH][i / 4u % SETS_WIDTH][i % 4u] = (float)(test_random() % 1000u);
	}
	test_check(texture != NULL && mmd_texture_replace(texture, all, 0, 0, s->texels[n], sizeof(s->texels[n][0]), 0, sizeof(s->texels[n])), "a texture of numbers", n);
	return texture;
}

static void
sets_open(struct sets *s)
{
	const struct NmbSamplerDescriptor nearest = { .normalized = 1, .lod_max = 1000 };

	memset(s, 0, sizeof(*s));
	s->device = mmd_device_open("fake", NULL);
	CHECK(s->device != NULL);
	pvr_fake_memory((struct pvr_fake *)mm_objects_gpu(s->device));
	pvr_core_begin(&s->core, (struct pvr_fake *)mm_objects_gpu(s->device), &mm_objects_mm_device(s->device)->parts);
	s->queue = mmd_queue_new(s->device);
	for (unsigned i = 0; i < 3; i++) {
		s->texture[i] = sets_texture(s, i, i == 2 ? SETS_WIDTH / 2 : SETS_WIDTH);
	}
	s->sampler = mmd_sampler_new(s->device, &nearest);
	s->out = mmd_buffer_new(s->device, SETS_THREADS * SETS_RESULTS * 4, 0, NULL);
	s->set = mmd_buffer_new(s->device, 4096, 0, NULL);
	s->numbers = mmd_buffer_new(s->device, 4096, 0, NULL);
	CHECK(s->queue != NULL && s->sampler != NULL && s->out != NULL && s->set != NULL && s->numbers != NULL);
	for (unsigned i = 0; i < SETS_THREADS; i++) {
		((uint32_t *)((uint8_t *)mmd_buffer_contents(s->numbers) + SETS_AT))[i] = test_random() % 8u;
	}
}

static void
sets_close(struct sets *s)
{
	pvr_core_end(&s->core);
	for (unsigned i = 0; i < 3; i++) {
		mmd_texture_release(s->texture[i]);
	}
	mmd_sampler_release(s->sampler);
	mmd_buffer_release(s->out);
	mmd_buffer_release(s->set);
	mmd_buffer_release(s->numbers);
	mmd_queue_release(s->queue);
	mmd_device_release(s->device);
	pvr_fake_memory(NULL);
}

static NmbFunction *
sets_function(struct sets *s, const char *name, NmbLibrary **library)
{
	size_t size;
	const void *code = test_code(name, &size);
	NmbFunction *function;

	*library = mmd_library_new(s->device, code, size, true);
	function = *library != NULL ? mmd_function_new(*library, name) : NULL;
	if (function == NULL) {
		fprintf(stderr, "%s: %s\n", name, mmd_last_error());
		exit(1);
	}
	return function;
}

/* NULL: refused */
static NmbComputePipeline *
sets_kernel(struct sets *s, const char *name)
{
	NmbLibrary *library;
	NmbFunction *function = sets_function(s, name, &library);
	NmbComputePipeline *pipeline = mmd_compute_pipeline_new(s->device, function);

	mmd_function_release(function);
	mmd_library_release(library);
	return pipeline;
}

/* -- a kernel -- */

static struct sets_set *
sets_written(struct sets *s)
{
	struct sets_set *set = (struct sets_set *)((uint8_t *)mmd_buffer_contents(s->set) + SETS_AT);

	*set = (struct sets_set){ .numbers = mmd_buffer_gpu_address(s->numbers) + SETS_AT, .add = 5.5f, .scale = 0.25f, .step = 77,
		.looks = { mm_texture_resource_id(s->texture[0]), mm_texture_resource_id(s->texture[1]) }, .sampler = mm_sampler_resource_id(s->sampler),
		.inner = mm_texture_resource_id(s->texture[2]) };
	return set;
}

static bool
sets_dispatch(struct sets *s, NmbEncoder *e)
{
	const uint64_t groups[3] = { SETS_THREADS / 64, 1, 1 }, size[3] = { 64, 1, 1 };

	(void)s;
	return mmd_compute_dispatch(e, groups, size, false);
}

static bool
sets_run(struct sets *s, NmbComputePipeline *pipeline)
{
	NmbCommandBuffer *cb = mmd_command_buffer_new(s->queue);
	NmbEncoder *e = mmd_compute_encoder_new(cb);
	const bool well = mmd_compute_set_pipeline(e, pipeline) && mmd_encoder_set_buffer(e, 0, s->out, 0, 0) &&
	    mmd_encoder_set_buffer(e, 0, s->set, SETS_AT, 1) && sets_dispatch(s, e) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
	    mmd_command_buffer_wait(cb, 10000) == 0;

	mmd_command_buffer_release(cb);
	return well;
}

/* the red of a texel, 0 beside of the image; n < 0: of nothing */
static float
sets_texel(const struct sets *s, int n, uint32_t x, uint32_t y)
{
	return n < 0 || x >= (n == 2 ? SETS_WIDTH / 2 : SETS_WIDTH) ? 0 : s->texels[n][y][x][0];
}

static void
sets_same(float got, float want, const char *what, long at)
{
	test_check(fabsf(got - want) < 0.02f, what, at);
}

/* looks[0], looks[1] and inner.t are these textures now, -1 for none */
static void
sets_look(const struct sets *s, const int is[3], bool numbers, const char *what)
{
	const float *out = mmd_buffer_contents(s->out);
	const uint32_t *number = (const uint32_t *)((const uint8_t *)mmd_buffer_contents(s->numbers) + SETS_AT);

	for (uint32_t i = 0; i < SETS_THREADS; i++) {
		const uint32_t x = i % SETS_WIDTH, y = i / SETS_WIDTH, n = numbers ? number[i] : 0;
		const int by_way = is[n & 4u ? 2 : 0], by_select = is[n & 2u ? 2 : 1];
		const float *got = out + SETS_RESULTS * i;

		sets_same(got[0], sets_texel(s, is[n & 1u], x, y), what, i);
		sets_same(got[1], sets_texel(s, by_select, by_select == 2 ? x / 2 : x, y), what, i);
		sets_same(got[2], sets_texel(s, by_way, x, y), what, i);
		sets_same(got[4], (float)i * 0.25f + 5.5f, what, i);
		sets_same(got[5], 77, what, i);
	}
}

static void
test_kernel_sets(struct sets *s)
{
	NmbComputePipeline *pipeline = sets_kernel(s, "pvr_sets_cs");
	struct sets_set *set = sets_written(s);
	NmbTexture *gone;

	test_check(pipeline != NULL, mmd_last_error(), 0);
	if (pipeline == NULL) {
		return;
	}
	test_check(sets_run(s, pipeline), "a kernel with a set", 0);
	sets_look(s, (const int[3]){ 0, 1, 2 }, true, "what a set names");
	set->looks[0] = mm_texture_resource_id(s->texture[1]);
	set->looks[1] = mm_texture_resource_id(s->texture[0]);
	test_check(sets_run(s, pipeline), "the same set, written again", 0);
	sets_look(s, (const int[3]){ 1, 0, 2 }, true, "what a set names now");
	/* nothing, what never was anything's name, and what is gone: they read as nothing, and nothing falls over */
	gone = sets_texture(s, 3, SETS_WIDTH);
	set->looks[0] = 0;
	set->looks[1] = mm_texture_resource_id(gone);
	set->inner = 0x1234567;
	set->numbers = mmd_buffer_gpu_address(s->numbers) + mmd_buffer_length(s->numbers);
	mmd_texture_release(gone);
	test_check(sets_run(s, pipeline), "a set that names nothing", 0);
	sets_look(s, (const int[3]){ -1, -1, -1 }, false, "what nothing is");
	mmd_compute_pipeline_release(pipeline);
}

/* a texture that is not there is not written past the end of a table */
static void
test_last_texture(struct sets *s)
{
	NmbComputePipeline *last = sets_kernel(s, "pvr_last_texture_cs"), *past = sets_kernel(s, "pvr_past_texture_cs");
	NmbCommandBuffer *cb = mmd_command_buffer_new(s->queue);
	NmbEncoder *e = mmd_compute_encoder_new(cb);
	const float *out = mmd_buffer_contents(s->out);

	test_check(last != NULL && past == NULL && strstr(mmd_last_error(), "33 textures") != NULL, mmd_last_error(), 0);
	test_check(!mmd_encoder_set_texture(e, 0, s->texture[1], 32), "a place for a texture that is not there", 32);
	test_check(mmd_compute_set_pipeline(e, last) && mmd_encoder_set_buffer(e, 0, s->out, 0, 0) && mmd_encoder_set_texture(e, 0, s->texture[1], 31) &&
	    sets_dispatch(s, e) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0, "the last texture", 31);
	for (uint32_t i = 0; i < SETS_THREADS; i++) {
		sets_same(out[i], s->texels[1][i / SETS_WIDTH][i % SETS_WIDTH][0], "a texel of the last texture", i);
	}
	mmd_command_buffer_release(cb);
	mmd_compute_pipeline_release(last);
}

/* -- a picture -- */

/* a texture over the whole of a target of its size, times a tint: everything the fragment shader has is in its set */
static void
test_picture_sets(struct sets *s)
{
	static const float corners[16] = { -1, 1, 0, 0, 1, 1, 1, 0, -1, -1, 0, 1, 1, -1, 1, 1 }, tint[4] = { 0.001f, 0, 0, 1 }, still[2] = { 0 };
	const struct NmbTextureDescriptor made = { .type = 2, .format = SETS_BGRA, .width = SETS_WIDTH, .height = SETS_HEIGHT, .levels = 1, .samples = 1, .usage = 5 };
	const uint64_t all[6] = { 0, 0, 0, SETS_WIDTH, SETS_HEIGHT, 1 };
	struct NmbRenderPipelineDescriptor desc = { .vertex_inputs = 1, .samples = 1 };
	struct NmbRenderPassDescriptor pass = { .width = SETS_WIDTH, .height = SETS_HEIGHT };
	uint64_t *set = mmd_buffer_contents(s->set);
	uint8_t pixels[SETS_HEIGHT][SETS_WIDTH][4];
	NmbTexture *target = mmd_texture_new(s->device, &made);
	NmbLibrary *library[2];
	NmbFunction *function[2] = { sets_function(s, "mm_tint_vs", &library[0]), sets_function(s, "pvr_set_tint_fs", &library[1]) };
	NmbRenderPipeline *pipeline;
	NmbCommandBuffer *cb = mmd_command_buffer_new(s->queue);
	NmbEncoder *e;

	desc.vertex = function[0];
	desc.fragment = function[1];
	desc.attributes[0] = (struct NmbVertexAttribute){ 29, 0, 30 };
	desc.attributes[1] = (struct NmbVertexAttribute){ 29, 8, 30 };
	desc.layouts[30] = (struct NmbVertexLayout){ 16, 1, 1 };
	desc.colors[0] = (struct NmbColorAttachment){ .format = SETS_BGRA, .write_mask = 0xf };
	pipeline = mmd_render_pipeline_new(s->device, &desc);
	test_check(pipeline != NULL, mmd_last_error(), 0);
	memcpy((uint8_t *)mmd_buffer_contents(s->numbers) + 2048, tint, sizeof(tint));
	/* behind sixteen bytes of numbers */
	set[2] = mm_texture_resource_id(s->texture[0]);
	set[3] = mm_sampler_resource_id(s->sampler);
	set[4] = mmd_buffer_gpu_address(s->numbers) + 2048;
	pass.colors[0] = (struct NmbPassAttachment){ .texture = target, .load = 2, .store = 1 };
	e = mmd_render_encoder_new(cb, &pass);
	test_check(mmd_render_set_pipeline(e, pipeline) && mmd_encoder_set_bytes(e, 1, corners, sizeof(corners), 30) &&
	    mmd_encoder_set_bytes(e, 1, still, sizeof(still), 1) && mmd_encoder_set_buffer(e, 2, s->set, 0, 3) && mmd_render_draw(e, 4, 0, 4, 1, 0) &&
	    mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0, "a picture with a set", 0);
	test_check(mmd_texture_get_bytes(target, pixels, SETS_WIDTH * 4, 0, sizeof(pixels), all, 0, 0), "its pixels", 0);
	for (uint32_t i = 0; i < SETS_WIDTH * SETS_HEIGHT; i++) {
		const uint8_t *is = pixels[i / SETS_WIDTH][i % SETS_WIDTH];

		test_check(fabsf(is[2] - s->texels[0][i / SETS_WIDTH][i % SETS_WIDTH][0] * 0.255f) < 1.01f && is[0] == 0, "a pixel out of a set", i);
	}
	mmd_command_buffer_release(cb);
	mmd_render_pipeline_release(pipeline);
	mmd_texture_release(target);
	for (unsigned i = 0; i < 2; i++) {
		mmd_function_release(function[i]);
		mmd_library_release(library[i]);
	}
}

void
test_argument_buffers(void)
{
	static struct sets s;

	sets_open(&s);
	test_kernel_sets(&s);
	test_last_texture(&s);
	test_picture_sets(&s);
	sets_close(&s);
}
