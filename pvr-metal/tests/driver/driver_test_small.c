/* SPDX-License-Identifier: MIT-0 */
/*
 * Metal's four colour formats of two bytes, drawn to on the software core: every texel there is comes back as it was where
 * nothing is drawn, and what is drawn has its components where Apple's GPU puts them (each bit alone and each colour alone
 * looked at on a Mac with an M1).
 */
#include "driver_test_scene.h"

#include "../core/pvr_core.h"

#include "mm_objects.h"
#include "mmd_abi.h"

#define SMALL_SIDE      256u            /* so that there is a texel for every number of two bytes */

struct small {
	NmbDevice *device;
	NmbFunction *function[2];
	struct pvr_core core;
};

/* the word for red, green, blue and alpha, each alone, and for four numbers that differ */
static const struct small_format {
	uint32_t format;
	uint16_t alone[4], differ;
} small_formats[] = {
	{ 40, { 0xf800, 0x07e0, 0x001f, 0 }, 31 << 11 | 42 << 5 | 10 },
	{ 41, { 0xf800, 0x07c0, 0x003e, 1 }, 31 << 11 | 21 << 6 | 10 << 1 },
	{ 42, { 0xf000, 0x0f00, 0x00f0, 0x000f }, 15 << 12 | 10 << 8 | 5 << 4 },
	{ 43, { 0x7c00, 0x03e0, 0x001f, 0x8000 }, 31 << 10 | 21 << 5 | 10 },
};

static const float small_differ[4] = { 1, 2.0f / 3, 1.0f / 3, 0 };

/* all but a triangle over the lower left half of it stays */
static void
small_draw(struct small *s, NmbTexture *target, uint32_t format, const float color[4])
{
	static const float corner[3][4] = { { -1, 1, 0, 1 }, { -1, -1, 0, 1 }, { 1, -1, 0, 1 } };
	struct NmbRenderPipelineDescriptor desc = { .vertex = s->function[0], .fragment = s->function[1], .samples = 1 };
	struct NmbRenderPassDescriptor pass = { .width = SMALL_SIDE, .height = SMALL_SIDE, .samples = 1 };
	NmbQueue *queue = mmd_queue_new(s->device);
	NmbCommandBuffer *cb = mmd_command_buffer_new(queue);
	NmbRenderPipeline *pipeline;
	NmbEncoder *e;

	desc.colors[0] = (struct NmbColorAttachment){ .format = format, .write_mask = 0xf };
	pipeline = mmd_render_pipeline_new(s->device, &desc);
	test_check(pipeline != NULL, mmd_last_error(), format);
	pass.colors[0] = (struct NmbPassAttachment){ .texture = target, .load = 1, .store = 1 };
	e = mmd_render_encoder_new(cb, &pass);
	test_check(e != NULL && mmd_render_set_pipeline(e, pipeline) && mmd_encoder_set_bytes(e, 1, corner, sizeof(corner), 0) &&
	    mmd_encoder_set_bytes(e, 2, color, 4 * sizeof(float), 0) && mmd_render_draw(e, 3, 0, 3, 1, 0) && mmd_encoder_end(e) &&
	    mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0, "a picture of two bytes a pixel", format);
	mmd_render_pipeline_release(pipeline);
	mmd_command_buffer_release(cb);
	mmd_queue_release(queue);
}

static void
small_look(struct small *s, const struct small_format *f, const float color[4], uint16_t want)
{
	const struct NmbTextureDescriptor made = { .type = 2, .format = f->format, .width = SMALL_SIDE, .height = SMALL_SIDE, .levels = 1, .samples = 1, .usage = 5 };
	const uint64_t all[6] = { 0, 0, 0, SMALL_SIDE, SMALL_SIDE, 1 };
	static uint16_t before[SMALL_SIDE * SMALL_SIDE], after[SMALL_SIDE * SMALL_SIDE];
	NmbTexture *target = mmd_texture_new(s->device, &made);

	test_check(target != NULL, mmd_last_error(), f->format);
	for (uint32_t i = 0; i < SMALL_SIDE * SMALL_SIDE; i++) {
		before[i] = (uint16_t)i;
	}
	test_check(mmd_texture_replace(target, all, 0, 0, before, SMALL_SIDE * 2, sizeof(before), sizeof(before)), mmd_last_error(), f->format);
	small_draw(s, target, f->format, color);
	test_check(mmd_texture_get_bytes(target, after, SMALL_SIDE * 2, 0, sizeof(after), all, 0, 0), mmd_last_error(), f->format);
	for (uint32_t i = 0; i < SMALL_SIDE * SMALL_SIDE; i++) {
		const uint32_t x = i % SMALL_SIDE, y = i / SMALL_SIDE;

		if (x != y) {
			test_check(after[i] == (x < y ? want : before[i]), x < y ? "a colour in two bytes" : "a texel of two bytes nothing was drawn to", (long)(f->format << 16 | i));
		}
	}
	mmd_texture_release(target);
}

void
test_small_pictures(void)
{
	static const char *const name[2] = { "pvr_four_vs", "pvr_four_fs" };
	static struct small s;
	NmbLibrary *library[2];
	struct pvr_fake *fake;

	s.device = mmd_device_open("fake", NULL);
	fake = (struct pvr_fake *)mm_objects_gpu(s.device);
	pvr_fake_memory(fake);
	pvr_core_begin(&s.core, fake, &mm_objects_mm_device(s.device)->parts);
	for (unsigned i = 0; i < 2; i++) {
		size_t size;
		const void *code = test_code(name[i], &size);

		library[i] = mmd_library_new(s.device, code, size, true);
		s.function[i] = library[i] != NULL ? mmd_function_new(library[i], name[i]) : NULL;
		test_check(s.function[i] != NULL, name[i], 0);
	}
	for (unsigned i = 0; i < sizeof(small_formats) / sizeof(small_formats[0]); i++) {
		small_look(&s, &small_formats[i], small_differ, small_formats[i].differ);
		for (unsigned k = 0; k < 4; k++) {
			const float alone[4] = { k == 0, k == 1, k == 2, k == 3 };

			small_look(&s, &small_formats[i], alone, small_formats[i].alone[k]);
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		mmd_function_release(s.function[i]);
		mmd_library_release(library[i]);
	}
	pvr_core_end(&s.core);
	mmd_device_release(s.device);
	pvr_fake_memory(NULL);
}
