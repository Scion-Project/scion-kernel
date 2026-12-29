/* SPDX-License-Identifier: MIT-0 */
/* Pictures with four samples a pixel (MM_MSAA=1) drawn on the software core through Metal's calls, and the same with one: slanted edges, two
 * triangles with an edge between them that are added to what is there, depth, a shader that runs for each sample, one that says which
 * samples it covers, and an input at a place that is covered (tests/air/four.py). Each once in one go, and once put aside after every draw,
 * as when the core has no room for more triangles. What has to come out is worked out here, a sample after the other. */
#include "driver_test_scene.h"

#include "../core/pvr_core.h"

#include "mm_objects.h"
#include "mmd_abi.h"

#include <math.h>
#include <string.h>

#include "util/half_float.h"

#define FOUR_WIDTH      70u             /* three tiles, the last not a whole one */
#define FOUR_HEIGHT     40u
#define FOUR_MOST       4u              /* samples */
#define FOUR_RGBA8      70u
#define FOUR_RGBA16F    115u
#define FOUR_DEPTH      252u            /* Depth32Float */

enum four_shader { FOUR_PLAIN, FOUR_NUMBER, FOUR_MASK, FOUR_INSIDE, FOUR_ADDS, FOUR_GREEN, FOUR_SHADERS };

struct four_draw {
	enum four_shader shader;
	float color[4];
	uint32_t mask;
	float corner[3][4];             /* pixels across and down, how deep, and the value for the fragments */
};

/* in this order. A corner on a sample would leave to the core what it is */
static const struct four_draw four_draws[] = {
	{ FOUR_PLAIN, { 0.2f, 0.4f, 0.6f, 1 }, 0, { { 3.3f, 1.7f, 0.5f, 0 }, { 66.1f, 9.4f, 0.5f, 0 }, { 11.9f, 38.2f, 0.5f, 0 } } },
	/* farther away than the first, on both sides of its edge */
	{ FOUR_PLAIN, { 1, 0, 0, 1 }, 0, { { 1.1f, 20.3f, 0.75f, 0 }, { 60.7f, 2.9f, 0.75f, 0 }, { 68.2f, 36.6f, 0.75f, 0 } } },
	/* two with an edge between them: every sample has it added once */
	{ FOUR_ADDS, { 0.25f, 0.125f, 0, 0 }, 0, { { 8.2f, 6.1f, 0.4f, 0 }, { 40.9f, 7.3f, 0.4f, 0 }, { 12.4f, 30.8f, 0.4f, 0 } } },
	{ FOUR_ADDS, { 0.25f, 0.125f, 0, 0 }, 0, { { 40.9f, 7.3f, 0.4f, 0 }, { 48.3f, 33.7f, 0.4f, 0 }, { 12.4f, 30.8f, 0.4f, 0 } } },
	/* only the green of it, which the shader puts together with the rest itself */
	{ FOUR_GREEN, { 1, 0.875f, 1, 0.5f }, 0, { { 2.7f, 22.2f, 0.35f, 0 }, { 21.6f, 26.3f, 0.35f, 0 }, { 9.8f, 38.9f, 0.35f, 0 } } },
	{ FOUR_NUMBER, { 0, 1, 0.5f, 1 }, 0, { { 44.6f, 3.2f, 0.3f, 0 }, { 63.9f, 12.8f, 0.3f, 0 }, { 40.3f, 24.7f, 0.3f, 0 } } },
	/* two of a pixel's samples; what is behind it, but in front of the rest, is in the two others */
	{ FOUR_MASK, { 1, 1, 0, 1 }, 5, { { 18.8f, 12.3f, 0.1f, 0 }, { 35.2f, 14.9f, 0.1f, 0 }, { 25.7f, 35.4f, 0.1f, 0 } } },
	{ FOUR_PLAIN, { 0, 0, 1, 1 }, 0, { { 16.4f, 17.1f, 0.2f, 0 }, { 38.6f, 18.2f, 0.2f, 0 }, { 22.3f, 28.9f, 0.2f, 0 } } },
	/* the value is above zero in all of the triangle, and below it in the middle of a pixel that is mostly outside */
	{ FOUR_INSIDE, { 1, 0, 1, 1 }, 0, { { 47.2f, 20.6f, 0.05f, 0 }, { 67.4f, 25.3f, 0.05f, 0 }, { 50.1f, 37.8f, 0.05f, 1 } } },
};
#define FOUR_DRAWS      (sizeof(four_draws) / sizeof(four_draws[0]))

struct four {
	NmbDevice *device;
	struct pvr_core core;
	NmbLibrary *library[FOUR_ADDS + 1];
	NmbFunction *function[FOUR_ADDS + 1];   /* the last: the vertex function. What comes behind it in enum four_shader is FOUR_PLAIN too */
	uint64_t format;
	uint32_t samples;
	float want[FOUR_HEIGHT][FOUR_WIDTH][4];
};

/* -- what has to come out -- */

/* the pattern of four every Metal GPU has, in sixteenths */
static void
four_place(const struct four *f, uint32_t sample, float place[2])
{
	static const float four[FOUR_MOST][2] = { { 6, 2 }, { 14, 6 }, { 2, 10 }, { 10, 14 } };

	place[0] += f->samples == 1 ? 0.5f : four[sample][0] / 16;
	place[1] += f->samples == 1 ? 0.5f : four[sample][1] / 16;
}

static bool
four_covers(const struct four_draw *d, const float at[2])
{
	bool left = false, right = false;

	for (unsigned i = 0; i < 3; i++) {
		const float *a = d->corner[i], *b = d->corner[(i + 1) % 3];
		const float side = (b[0] - a[0]) * (at[1] - a[1]) - (b[1] - a[1]) * (at[0] - a[0]);

		left |= side < 0;
		right |= side > 0;
	}
	return left != right;
}

static void
four_sample(const struct four *f, uint32_t sample, const float at[2], float color[4])
{
	float depth = 1;

	for (unsigned i = 0; i < FOUR_DRAWS; i++) {
		const struct four_draw *d = &four_draws[i];

		if (!four_covers(d, at) || d->corner[0][2] > depth || (d->shader == FOUR_MASK && (d->mask >> sample & 1) == 0)) {
			continue;
		}
		depth = d->corner[0][2];
		for (unsigned k = 0; k < 4; k++) {
			if (d->shader == FOUR_GREEN && k != 1) {
				continue;
			}
			color[k] = d->shader == FOUR_ADDS ? fminf(color[k] + d->color[k], f->format == FOUR_RGBA8 ? 1 : 4) : d->shader == FOUR_NUMBER ? d->color[k] * (float)(sample + 1) / 4 : d->color[k];
		}
	}
}

static void
four_paint(struct four *f)
{
	for (uint32_t i = 0; i < FOUR_WIDTH * FOUR_HEIGHT; i++) {
		float *want = f->want[i / FOUR_WIDTH][i % FOUR_WIDTH];

		memset(want, 0, sizeof(f->want[0][0]));
		for (uint32_t s = 0; s < f->samples; s++) {
			float at[2] = { (float)(i % FOUR_WIDTH), (float)(i / FOUR_WIDTH) }, color[4] = { 0.5f, 0.5f, 0.5f, 1 };

			four_place(f, s, at);
			four_sample(f, s, at, color);
			for (unsigned k = 0; k < 4; k++) {
				want[k] += color[k] / (float)f->samples;
			}
		}
	}
}

/* -- the same with Metal's calls -- */

static NmbRenderPipeline *
four_pipeline(struct four *f, enum four_shader shader)
{
	struct NmbRenderPipelineDescriptor desc = { .vertex = f->function[FOUR_ADDS], .fragment = f->function[shader >= FOUR_ADDS ? FOUR_PLAIN : shader],
		.samples = f->samples, .depth_format = FOUR_DEPTH };
	NmbRenderPipeline *pipeline;

	desc.colors[0] = (struct NmbColorAttachment){ .format = f->format, .write_mask = shader == FOUR_GREEN ? 4 : 0xf, .blending = shader == FOUR_ADDS, .source_rgb = 1, .destination_rgb = 1,
		.source_alpha = 1, .destination_alpha = 1 };
	pipeline = mmd_render_pipeline_new(f->device, &desc);
	test_check(pipeline != NULL, mmd_last_error(), shader);
	return pipeline;
}

static NmbTexture *
four_texture(struct four *f, uint64_t format, uint32_t samples, bool memory)
{
	const struct NmbTextureDescriptor made = { .type = samples == 1 ? 2 : 4, .format = format, .width = FOUR_WIDTH, .height = FOUR_HEIGHT, .levels = 1,
		.samples = samples, .usage = 5, .options = memory ? 0x20 : 0x30 };      /* private, memoryless */
	NmbTexture *texture = mmd_texture_new(f->device, &made);

	test_check(texture != NULL, mmd_last_error(), (long)format);
	return texture;
}

static bool
four_draw(NmbEncoder *e, NmbRenderPipeline *pipeline, const struct four_draw *d)
{
	float corner[3][4];

	for (unsigned i = 0; i < 3; i++) {
		corner[i][0] = d->corner[i][0] * 2 / FOUR_WIDTH - 1;
		corner[i][1] = 1 - d->corner[i][1] * 2 / FOUR_HEIGHT;
		corner[i][2] = d->corner[i][2];
		corner[i][3] = d->corner[i][3];
	}
	return mmd_render_set_pipeline(e, pipeline) && mmd_encoder_set_bytes(e, 1, corner, sizeof(corner), 0) &&
	    mmd_encoder_set_bytes(e, 2, d->color, sizeof(d->color), 0) && mmd_encoder_set_bytes(e, 2, &d->mask, sizeof(d->mask), 1) && mmd_render_draw(e, 3, 0, 3, 1, 0);
}

static void
four_look(const struct four *f, NmbTexture *target, const char *what)
{
	const uint64_t all[6] = { 0, 0, 0, FOUR_WIDTH, FOUR_HEIGHT, 1 };
	static union {
		uint8_t bytes[FOUR_HEIGHT][FOUR_WIDTH][4];
		uint16_t halves[FOUR_HEIGHT][FOUR_WIDTH][4];
	} is;
	const bool bytes = f->format == FOUR_RGBA8;
	const size_t row = bytes ? sizeof(is.bytes[0]) : sizeof(is.halves[0]);

	test_check(mmd_texture_get_bytes(target, &is, row, 0, row * FOUR_HEIGHT, all, 0, 0), mmd_last_error(), 0);
	for (uint32_t i = 0; i < FOUR_WIDTH * FOUR_HEIGHT * 4; i++) {
		const uint32_t y = i / 4 / FOUR_WIDTH, x = i / 4 % FOUR_WIDTH, k = i % 4;
		const float got = bytes ? (float)is.bytes[y][x][k] / 255 : _mesa_half_to_float(is.halves[y][x][k]);

		test_check(fabsf(got - f->want[y][x][k]) < (bytes ? 1.6f / 255 : 0.001f), what, (long)(y * 1000 + x));
	}
}

static void
four_picture(struct four *f, bool memory, bool aside)
{
	const struct NmbDepthStencilDescriptor nearer = { .compare = 3, .write = 1 };
	struct NmbRenderPassDescriptor pass = { .width = FOUR_WIDTH, .height = FOUR_HEIGHT, .samples = f->samples };
	const char *what = f->samples == 1 ? aside ? "one sample, put aside" : "one sample" : aside ? "four samples, put aside" : "four samples";
	NmbDepthStencil *state = mmd_depth_stencil_new(f->device, &nearer);
	NmbTexture *target = four_texture(f, f->format, 1, true), *depth = four_texture(f, FOUR_DEPTH, f->samples, memory);
	NmbTexture *samples = f->samples == 1 ? NULL : four_texture(f, f->format, f->samples, memory);
	NmbRenderPipeline *pipeline[FOUR_SHADERS];
	NmbQueue *queue = mmd_queue_new(f->device);
	NmbCommandBuffer *cb = mmd_command_buffer_new(queue);
	const uint64_t before = f->core.aside;
	NmbEncoder *e;
	bool good;

	for (unsigned i = 0; i < FOUR_SHADERS; i++) {
		pipeline[i] = four_pipeline(f, i);
	}
	pass.colors[0] = (struct NmbPassAttachment){ .texture = samples != NULL ? samples : target, .load = 2, .store = samples != NULL ? 2 : 1,
		.clear = { 0.5, 0.5, 0.5, 1 }, .resolve_texture = samples != NULL ? target : NULL };
	pass.depth = (struct NmbPassAttachment){ .texture = depth, .load = 2, .clear = { 1 } };
	e = mmd_render_encoder_new(cb, &pass);
	good = e != NULL && mmd_render_set_depth_stencil(e, state);
	for (unsigned i = 0; i < FOUR_DRAWS && good; i++) {
		good = four_draw(e, pipeline[four_draws[i].shader], &four_draws[i]);
	}
	f->core.aside_each = aside;
	test_check(good && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0, what, 0);
	test_check(f->core.aside - before == (aside ? FOUR_DRAWS - 1 : 0), "how often a picture was put aside", (long)f->core.aside);
	if (good) {
		four_look(f, target, what);
	}
	for (unsigned i = 0; i < FOUR_SHADERS; i++) {
		mmd_render_pipeline_release(pipeline[i]);
	}
	mmd_command_buffer_release(cb);
	mmd_queue_release(queue);
	mmd_depth_stencil_release(state);
	mmd_texture_release(target);
	mmd_texture_release(depth);
	mmd_texture_release(samples);
}

void
test_four_pictures(void)
{
	static const char *const name[FOUR_ADDS + 1] = { "pvr_four_fs", "pvr_four_number_fs", "pvr_four_mask_fs", "pvr_four_inside_fs", "pvr_four_vs" };
	static struct four f;
	struct pvr_fake *fake;

	scene_samples(true);
	f.device = mmd_device_open("fake", NULL);
	fake = (struct pvr_fake *)mm_objects_gpu(f.device);
	pvr_fake_memory(fake);
	pvr_core_begin(&f.core, fake, &mm_objects_mm_device(f.device)->parts);
	for (unsigned i = 0; i <= FOUR_ADDS; i++) {
		size_t size;
		const void *code = test_code(name[i], &size);

		f.library[i] = mmd_library_new(f.device, code, size, true);
		f.function[i] = f.library[i] != NULL ? mmd_function_new(f.library[i], name[i]) : NULL;
		test_check(f.function[i] != NULL, name[i], 0);
	}
	for (unsigned i = 0; i < 16; i++) {
		f.samples = (i & 1) != 0 ? 1 : FOUR_MOST;
		f.format = (i & 2) != 0 ? FOUR_RGBA8 : FOUR_RGBA16F;
		four_paint(&f);
		four_picture(&f, (i & 4) != 0, (i & 8) != 0);
	}
	pvr_core_end(&f.core);
	for (unsigned i = 0; i <= FOUR_ADDS; i++) {
		mmd_function_release(f.function[i]);
		mmd_library_release(f.library[i]);
	}
	mmd_device_release(f.device);
	pvr_fake_memory(NULL);
	scene_samples(false);
}
