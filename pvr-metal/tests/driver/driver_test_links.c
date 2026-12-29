/* SPDX-License-Identifier: MIT-0 */
/* A picture whose vertex function gives a fragment 54 values with a name of their own (tests/air/links.py): each has to arrive at the
 * right word, interpolated its own way. Run on the software core. */
#include "driver_test.h"

#include "../core/pvr_core.h"
#include "../pvr_fake_memory.h"
#include "../pvr_stream_test.h"

#include "mm_objects.h"
#include "mmd_abi.h"

#include <math.h>
#include <string.h>

#define LINKS_WORDS     60u
#define LINKS_HEIGHT    7u
#define LINKS_R32       55u             /* R32Float */

enum links_kind { LINKS_SMOOTH, LINKS_FLAT, LINKS_LINEAR };

static enum links_kind
links_kind(unsigned word)
{
	return word < 40 || (word >= 50 && word < 59) ? LINKS_SMOOTH : word < 45 || word == 59 ? LINKS_FLAT : LINKS_LINEAR;
}

/* the word in the middle of a pixel of the target, which the triangle covers: its corners are at -1 -1, 3 -1 and -1 3 */
static float
links_word(unsigned word, unsigned row)
{
	static const float w[3] = { 1, 2, 4 };
	const float x = 2 * ((float)word + 0.5f) / (float)LINKS_WORDS - 1, y = 1 - 2 * ((float)row + 0.5f) / (float)LINKS_HEIGHT;
	const float weight[3] = { 1 - (x + y + 2) / 4, (x + 1) / 4, (y + 1) / 4 };
	const enum links_kind kind = links_kind(word);
	float sum = 0, all = 0;

	for (unsigned i = 0; i < 3; i++) {
		const float corner = (float)(8 * (word + 1) + (5 * word + 3 * i) % 8);
		const float part = kind == LINKS_FLAT ? (i == 0) : kind == LINKS_SMOOTH ? weight[i] / w[i] : weight[i];

		sum += part * corner;
		all += part;
	}
	return sum / all;
}

static NmbFunction *
links_function(NmbDevice *device, const char *name, NmbLibrary **library)
{
	size_t size;
	const void *code = test_code(name, &size);
	NmbFunction *function;

	*library = mmd_library_new(device, code, size, true);
	function = *library != NULL ? mmd_function_new(*library, name) : NULL;
	test_check(function != NULL, name, 0);
	return function;
}

static void
links_draw(NmbDevice *device, NmbRenderPipeline *pipeline)
{
	const struct NmbTextureDescriptor made = { .type = 2, .format = LINKS_R32, .width = LINKS_WORDS, .height = LINKS_HEIGHT, .levels = 1, .samples = 1,
	    .usage = 5 };
	const uint64_t all[6] = { 0, 0, 0, LINKS_WORDS, LINKS_HEIGHT, 1 };
	struct NmbRenderPassDescriptor pass = { .width = LINKS_WORDS, .height = LINKS_HEIGHT };
	NmbTexture *target = mmd_texture_new(device, &made);
	NmbQueue *queue = mmd_queue_new(device);
	NmbCommandBuffer *cb = mmd_command_buffer_new(queue);
	float is[LINKS_HEIGHT][LINKS_WORDS];
	NmbEncoder *e;

	pass.colors[0] = (struct NmbPassAttachment){ .texture = target, .load = 2, .store = 1 };
	e = mmd_render_encoder_new(cb, &pass);
	test_check(mmd_render_set_pipeline(e, pipeline) && mmd_render_draw(e, 3, 0, 3, 1, 0) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
	    mmd_command_buffer_wait(cb, 10000) == 0, "a picture of many inputs", 0);
	test_check(mmd_texture_get_bytes(target, is, sizeof(is[0]), 0, sizeof(is), all, 0, 0), "its pixels", 0);
	for (unsigned i = 0; i < LINKS_HEIGHT * LINKS_WORDS; i++) {
		const unsigned word = i % LINKS_WORDS, row = i / LINKS_WORDS;

		test_check(fabsf(is[row][word] - links_word(word, row)) < 0.01f, "one of many inputs", i);
	}
	mmd_command_buffer_release(cb);
	mmd_queue_release(queue);
	mmd_texture_release(target);
}

void
test_many_links(void)
{
	NmbDevice *device = mmd_device_open("fake", NULL);
	struct pvr_fake *fake = (struct pvr_fake *)mm_objects_gpu(device);
	struct NmbRenderPipelineDescriptor desc = { .samples = 1 };
	NmbLibrary *library[2];
	NmbRenderPipeline *pipeline;
	struct pvr_core core;

	pvr_fake_memory(fake);
	pvr_core_begin(&core, fake, &mm_objects_mm_device(device)->parts);
	desc.vertex = links_function(device, "pvr_links_vs", &library[0]);
	desc.fragment = links_function(device, "pvr_links_fs", &library[1]);
	desc.colors[0] = (struct NmbColorAttachment){ .format = LINKS_R32, .write_mask = 0xf };
	pipeline = mmd_render_pipeline_new(device, &desc);
	test_check(pipeline != NULL, mmd_last_error(), 0);
	if (pipeline != NULL) {
		links_draw(device, pipeline);
		mmd_render_pipeline_release(pipeline);
	}
	pvr_core_end(&core);
	mmd_function_release(desc.vertex);
	mmd_function_release(desc.fragment);
	mmd_library_release(library[0]);
	mmd_library_release(library[1]);
	mmd_device_release(device);
	pvr_fake_memory(NULL);
}
