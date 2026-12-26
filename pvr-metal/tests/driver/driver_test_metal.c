/* SPDX-License-Identifier: MIT-0 */
/* Metal itself, as the bridge calls it (native-metal's mmd_*, NativeMetalObjects.h), over this driver. */
#include "driver_test_scene.h"

#include "mm_log.h"
#include "mm_objects.h"
#include "mmd_abi.h"

#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

#define METAL_WIDTH     256u
#define METAL_HEIGHT    128u
#define METAL_ROW       (METAL_WIDTH * 4u)
#define METAL_SURFACE   (METAL_ROW * METAL_HEIGHT)
#define METAL_ICON      64u
#define METAL_BGRA      80u             /* MTLPixelFormat */
#define METAL_VIDEO     500u            /* YCbCr8_420_2P */
#define METAL_WIDE      554u            /* BGR10_XR */
#define METAL_PRIVATE   (2u << 4)       /* MTLStorageModePrivate, in a resource's options */
#define METAL_NO_MEMORY (3u << 4)       /* MTLStorageModeMemoryless */

enum { METAL_FUNCTIONS = 3 };           /* mm_tint_vs, mm_tint_fs, mm_sample_cs */

struct metal {
	NmbDevice *device;
	struct pvr_fake *fake;
	NmbLibrary *library[METAL_FUNCTIONS];
	NmbFunction *function[METAL_FUNCTIONS];
	NmbRenderPipeline *pipeline;
	NmbComputePipeline *samples;
	NmbQueue *queue;
	NmbSampler *sampler;
	NmbBuffer *vertices, *pages, *out;
	void *surface;                          /* what an IOSurface would be: pages of the process */
	NmbTexture *drawable, *icon, *offscreen, *glow, *blurred;
};

/* -- objects -- */

static NmbTexture *
metal_texture(struct metal *m, uint64_t format, uint32_t side, uint32_t levels, uint64_t options)
{
	const struct NmbTextureDescriptor desc = { .type = 2, .format = format, .width = side, .height = side, .levels = levels, .samples = 1, .usage = 5,
		.options = options };
	NmbTexture *texture = mmd_texture_new(m->device, &desc);

	if (texture == NULL) {
		fprintf(stderr, "texture: %s\n", mmd_last_error());
		exit(1);
	}
	return texture;
}

static NmbRenderPipeline *
metal_pipeline(struct metal *m, uint64_t format, uint64_t samples)
{
	struct NmbRenderPipelineDescriptor *desc = calloc(1, sizeof(*desc));
	NmbRenderPipeline *pipeline;

	desc->vertex = m->function[0];
	desc->fragment = m->function[1];
	desc->vertex_inputs = 1;
	desc->samples = samples;
	desc->attributes[0] = (struct NmbVertexAttribute){ 29, 0, 30 };
	desc->attributes[1] = (struct NmbVertexAttribute){ 29, 8, 30 };
	desc->layouts[30] = (struct NmbVertexLayout){ 16, 1, 1 };
	/* Core Animation's: already multiplied, over what is there */
	desc->colors[0] = (struct NmbColorAttachment){ .format = format, .write_mask = 0xf, .blending = 1, .source_rgb = 1, .destination_rgb = 5, .source_alpha = 1,
		.destination_alpha = 5 };
	pipeline = mmd_render_pipeline_new(m->device, desc);
	free(desc);
	return pipeline;
}

static NmbLibrary *
metal_library(struct metal *m, const char *name)
{
	size_t size;
	const void *code = test_code(name, &size);

	return mmd_library_new(m->device, code, size, true);
}

static void
metal_open(struct metal *m)
{
	static const char *const names[METAL_FUNCTIONS] = { "mm_tint_vs", "mm_tint_fs", "mm_sample_cs" };
	static const float corners[32] = { -1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0 };
	const struct NmbSurfacePlane plane = { .bytes_per_row = METAL_ROW, .surface = 77 };
	const struct NmbTextureDescriptor drawable = { .type = 2, .format = METAL_BGRA, .width = METAL_WIDTH, .height = METAL_HEIGHT, .levels = 1, .samples = 1, .usage = 5 };
	const struct NmbSamplerDescriptor sampler = { .min_filter = 1, .mag_filter = 1, .normalized = 1, .lod_max = 1000 };

	*m = (struct metal){ .device = mmd_device_open("fake", NULL) };
	CHECK(m->device != NULL && posix_memalign(&m->surface, 16384, METAL_SURFACE) == 0);
	m->fake = (struct pvr_fake *)mm_objects_gpu(m->device);
	for (unsigned i = 0; i < METAL_FUNCTIONS; i++) {
		m->library[i] = metal_library(m, names[i]);
		m->function[i] = m->library[i] != NULL ? mmd_function_new(m->library[i], names[i]) : NULL;
		CHECK(m->function[i] != NULL);
	}
	m->pipeline = metal_pipeline(m, METAL_BGRA, 1);
	m->samples = mmd_compute_pipeline_new(m->device, m->function[2]);
	m->queue = mmd_queue_new(m->device);
	m->sampler = mmd_sampler_new(m->device, &sampler);
	m->vertices = mmd_buffer_new(m->device, sizeof(corners), 0, corners);
	m->out = mmd_buffer_new(m->device, 65536, 0, NULL);
	m->pages = mmd_buffer_new_no_copy(m->device, m->surface, METAL_SURFACE, 0);
	m->drawable = m->pages != NULL ? mmd_texture_new_iosurface(m->pages, &drawable, &plane) : NULL;
	test_check(m->fake->surface == 77, "which surface the pages are", m->fake->surface);
	m->icon = metal_texture(m, 70, METAL_ICON, 7, 0);
	m->offscreen = metal_texture(m, METAL_BGRA, 128, 1, METAL_PRIVATE);
	m->blurred = metal_texture(m, METAL_BGRA, 128, 5, METAL_PRIVATE);
	m->glow = metal_texture(m, 115, METAL_WIDTH, 1, METAL_NO_MEMORY);
	test_check(m->pipeline != NULL && m->samples != NULL && m->queue != NULL && m->sampler != NULL && m->vertices != NULL && m->out != NULL &&
	    m->drawable != NULL, "Metal's objects", 0);
	if (m->pipeline == NULL || m->samples == NULL || m->drawable == NULL) {
		exit(1);
	}
	pvr_fake_memory(m->fake);
}

static void
metal_close(struct metal *m)
{
	NmbTexture *const textures[5] = { m->drawable, m->icon, m->offscreen, m->glow, m->blurred };

	for (unsigned i = 0; i < 5; i++) {
		mmd_texture_release(textures[i]);
	}
	mmd_buffer_release(m->pages);
	mmd_buffer_release(m->vertices);
	mmd_buffer_release(m->out);
	mmd_sampler_release(m->sampler);
	mmd_queue_release(m->queue);
	mmd_render_pipeline_release(m->pipeline);
	mmd_compute_pipeline_release(m->samples);
	for (unsigned i = 0; i < METAL_FUNCTIONS; i++) {
		mmd_function_release(m->function[i]);
		mmd_library_release(m->library[i]);
	}
	mmd_device_release(m->device);
	free(m->surface);
	pvr_fake_memory(NULL);
}

/* -- a frame -- */

static bool
metal_draw(struct metal *m, NmbEncoder *e, NmbTexture *texture, unsigned n)
{
	const float tint[4] = { 1, 1, 1, (float)n }, offset[2] = { (float)n / 100, 0 };
	const uint64_t scissor[4] = { n % 7, n % 5, 64, 64 };

	return mmd_render_set_pipeline(e, m->pipeline) && mmd_encoder_set_buffer(e, 1, m->vertices, 0, 30) && mmd_encoder_set_texture(e, 2, texture, 0) &&
	    mmd_encoder_set_sampler(e, 2, m->sampler, 0) && mmd_encoder_set_bytes(e, 1, offset, sizeof(offset), 1) &&
	    mmd_encoder_set_bytes(e, 2, tint, sizeof(tint), 0) && mmd_render_set_scissor(e, scissor) && mmd_render_draw(e, 4, 0, 4, 1, 0);
}

static bool
metal_pass(struct metal *m, NmbCommandBuffer *cb, NmbTexture *target, NmbTexture *second, uint32_t width, uint32_t height, NmbTexture *texture, unsigned draws)
{
	struct NmbRenderPassDescriptor *desc = calloc(1, sizeof(*desc));
	NmbEncoder *e;
	bool well = true;

	desc->colors[0] = (struct NmbPassAttachment){ .texture = target, .load = 2, .store = 1, .clear = { 0, 0, 0, 1 } };
	desc->colors[1] = (struct NmbPassAttachment){ .texture = second, .load = second != NULL ? 2 : 0 };
	desc->width = width;
	desc->height = height;
	e = mmd_render_encoder_new(cb, desc);
	free(desc);
	if (e == NULL) {
		return false;
	}
	for (unsigned i = 0; i < draws; i++) {
		well = well && metal_draw(m, e, texture, i);
	}
	return mmd_encoder_end(e) && well;
}

static bool
metal_kernel(struct metal *m, NmbCommandBuffer *cb, NmbTexture *texture)
{
	const uint64_t groups[3] = { 2, 2, 1 }, size[3] = { 8, 8, 1 };
	NmbEncoder *e = mmd_compute_encoder_new(cb);

	return e != NULL && mmd_compute_set_pipeline(e, m->samples) && mmd_encoder_set_texture(e, 0, texture, 0) && mmd_encoder_set_sampler(e, 0, m->sampler, 0) &&
	    mmd_encoder_set_buffer(e, 0, m->out, 0, 0) && mmd_compute_dispatch(e, groups, size, false) && mmd_encoder_end(e);
}

/* like Core Animation's: something into a picture of its own, that into the drawable with others, and a kernel at the end */
static bool
metal_frame(struct metal *m, unsigned draws)
{
	NmbCommandBuffer *cb = mmd_command_buffer_new(m->queue);
	const bool well = cb != NULL && metal_pass(m, cb, m->offscreen, NULL, 128, 128, m->icon, draws) &&
	    metal_pass(m, cb, m->drawable, m->glow, METAL_WIDTH, METAL_HEIGHT, m->offscreen, draws) && metal_kernel(m, cb, m->drawable) &&
	    mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0 && mmd_command_buffer_status(cb) == 4;

	mmd_command_buffer_release(cb);
	return well;
}

static void
metal_count(const struct seen *seen, uint32_t n, void *with)
{
	(void)seen;
	*(uint32_t *)with = n + 1;
}

static void
test_frame(struct metal *m)
{
	const unsigned before = m->fake->jobs;
	const struct pvr_user_job *job = m->fake->job;
	uint32_t drawn = 0;

	test_check(metal_frame(m, 5), "a frame through Metal", 0);
	test_check(m->fake->jobs - before == 3 && before == 0, "two pictures and a kernel", m->fake->jobs);
	test_check(job[0].queue == PVR_USER_PICTURES && job[0].pass.width == 128 && job[1].pass.width == METAL_WIDTH && job[2].queue == PVR_USER_COMPUTE, "the jobs", 0);
	test_check(job[1].pass.pixel_words == 3 && job[1].pass.end.images == 1 && job[1].pass.spill.images == 2, "a target in tiles only", job[1].pass.pixel_words);
	for (unsigned i = 0; i < 2; i++) {
		walk_draws(job[i].pass.root, (job[i].pass.width + 31) / 32, (job[i].pass.height + 31) / 32, metal_count, &drawn);
		test_check(drawn == 5, "draws of a pass", drawn);
	}
}

/* four samples a pixel, in a texture with memory or without: what is kept is their average, in the drawable */
static void
metal_four_samples(struct metal *m, NmbRenderPipeline *pipeline, uint64_t options)
{
	const struct NmbTextureDescriptor made = { .type = 4, .format = METAL_BGRA, .width = METAL_WIDTH, .height = METAL_HEIGHT, .levels = 1, .samples = 4,
		.usage = 4, .options = options };
	struct NmbRenderPassDescriptor desc = { .width = METAL_WIDTH, .height = METAL_HEIGHT, .samples = 4 };
	NmbCommandBuffer *cb = mmd_command_buffer_new(m->queue);
	NmbTexture *samples = mmd_texture_new(m->device, &made);
	struct metal four = *m;
	const struct pvr_user_pass *pass;
	NmbEncoder *e;

	test_check(samples != NULL, "a texture of four samples through Metal", (long)options);
	four.pipeline = pipeline;
	desc.colors[0] = (struct NmbPassAttachment){ .texture = samples, .load = 2, .store = 2, .clear = { 0, 0, 0, 1 }, .resolve_texture = m->drawable };
	e = mmd_render_encoder_new(cb, &desc);
	test_check(e != NULL && metal_draw(&four, e, m->icon, 1) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
	    mmd_command_buffer_wait(cb, 10000) == 0, "a pass of four samples", (long)options);
	pass = &m->fake->job[(m->fake->jobs - 1) % PVR_FAKE_JOBS].pass;
	test_check(pass->samples_log2 == 2 && pass->width == METAL_WIDTH && pass->end.images == 1, "its average in the drawable", pass->end.images);
	mmd_command_buffer_release(cb);
	mmd_texture_release(samples);
}

static void
test_four_samples(struct metal *m)
{
	NmbRenderPipeline *pipeline;

	test_check(metal_pipeline(m, METAL_BGRA, 4) == NULL, "four samples, off", 0);
	scene_samples(true);
	pipeline = metal_pipeline(m, METAL_BGRA, 4);
	test_check(pipeline != NULL, "a pipeline for four samples through Metal", 0);
	metal_four_samples(m, pipeline, METAL_NO_MEMORY);
	metal_four_samples(m, pipeline, METAL_PRIVATE);
	mmd_render_pipeline_release(pipeline);
	scene_samples(false);
}

/* what a texture is made of comes back out of the core's order, for the CPU and for blits */
static void
test_texels(struct metal *m)
{
	const uint64_t all[6] = { 0, 0, 0, METAL_ICON, METAL_ICON, 1 }, some[6] = { 3, 5, 0, 17, 9, 1 }, origin[3] = { 0 }, size[3] = { METAL_ICON, METAL_ICON, 1 };
	static uint32_t put[METAL_ICON * METAL_ICON], got[METAL_ICON * METAL_ICON];
	NmbCommandBuffer *cb = mmd_command_buffer_new(m->queue);
	const uint32_t *copied = mmd_buffer_contents(m->out);
	NmbEncoder *e;
	bool same = true;

	for (unsigned i = 0; i < METAL_ICON * METAL_ICON; i++) {
		put[i] = test_random();
	}
	test_check(mmd_texture_replace(m->icon, all, 0, 0, put, METAL_ICON * 4, 0, sizeof(put)), "pixels into a texture", 0);
	test_check(mmd_texture_get_bytes(m->icon, got, 17 * 4, 0, sizeof(got), some, 0, 0), "pixels out of a texture", 0);
	for (unsigned i = 0; i < 17 * 9; i++) {
		same = same && got[i] == put[(5 + i / 17) * METAL_ICON + 3 + i % 17];
	}
	test_check(same, "the same pixels", 0);
	e = mmd_blit_encoder_new(cb);
	test_check(e != NULL && mmd_blit_texture_to_buffer(e, m->icon, 0, 0, origin, size, m->out, 0, METAL_ICON * 4, sizeof(put)) && mmd_encoder_end(e) &&
	    mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0, "a blit to a buffer", 0);
	test_check(memcmp(copied, put, sizeof(put)) == 0, "a texture in a buffer", 0);
	mmd_command_buffer_release(cb);
}

/* a copy and a chain of levels, as pictures: Metal's own small shaders through this compiler */
static void
test_blits_drawn(struct metal *m)
{
	const uint64_t zero[3] = { 0 }, size[3] = { 128, 128, 1 };
	const unsigned before = m->fake->jobs;
	NmbCommandBuffer *cb = mmd_command_buffer_new(m->queue);
	NmbEncoder *e = mmd_blit_encoder_new(cb);
	bool synced = true;

	mm_gpu_blit_on_fake = 1;
	test_check(mmd_blit_copy_texture(e, m->offscreen, 0, 0, zero, size, m->blurred, 0, 0, zero) && mmd_blit_generate_mipmaps(e, m->blurred) &&
	    mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0, "blits on the GPU", 0);
	mm_gpu_blit_on_fake = 0;
	test_check(mm_objects_command_buffer_passes(cb, &synced) == 5 && !synced && m->fake->jobs - before == 5, "a copy and four levels", m->fake->jobs - before);
	/* each reads the level the one before it drew; pixels of pictures are in their order anyway */
	for (unsigned i = before + 1; i < m->fake->jobs; i++) {
		const struct pvr_user_pass *pass = &m->fake->job[i % PVR_FAKE_JOBS].pass;

		test_check(pass->width == 128u >> (i - before) && pass->end.images == 1 && (pass->flags & PVR_USER_EVERYWHERE) == 0, "a level", pass->width);
	}
	mmd_command_buffer_release(cb);
}

/* Formats that are held as something else: made into that by a picture before the first that reads one, and back by
 * others behind the last. Here a video's two planes and a wide screen's 10 bits */
static void
test_held(struct metal *m)
{
	const struct NmbTextureDescriptor video = { .type = 2, .format = METAL_VIDEO, .width = 64, .height = 64, .levels = 1, .samples = 1, .usage = 5 };
	const struct NmbTextureDescriptor wide = { .type = 2, .format = METAL_WIDE, .width = 128, .height = 128, .levels = 1, .samples = 1, .usage = 5 };
	const struct NmbSurfacePlane planes = { .bytes_per_row = 64, .planar = true, .has_ycbcr = true, .pixel_format = 0x34323066 /* 420f */, .width = 64,
		.height = 64, .chroma_offset = 4096, .chroma_bytes_per_row = 64, .matrix = "ITU_R_709_2" };
	const struct NmbSurfacePlane words = { .offset = 16384, .bytes_per_row = 512, .pixel_format = 0x77333072 /* w30r */ };
	const unsigned before = m->fake->jobs;
	NmbBuffer *surface = mmd_buffer_new(m->device, 131072, 0, NULL);
	NmbTexture *of_video = mmd_texture_new_iosurface(surface, &video, &planes), *of_words = mmd_texture_new_iosurface(surface, &wide, &words);
	NmbRenderPipeline *const usual = m->pipeline, *const of_wide = metal_pipeline(m, METAL_WIDE, 1);
	NmbCommandBuffer *cb = mmd_command_buffer_new(m->queue);
	uint32_t width[4];

	test_check(of_video != NULL && of_words != NULL && of_wide != NULL, "held formats", 0);
	test_check(metal_pass(m, cb, m->offscreen, NULL, 128, 128, of_video, 1), "a picture of a video", 0);
	m->pipeline = of_wide;
	test_check(metal_pass(m, cb, of_words, NULL, 128, 128, m->offscreen, 1) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0, "a picture into a held format", 0);
	m->pipeline = usual;
	test_check(m->fake->jobs - before == 4, "a picture before them and one behind", m->fake->jobs - before);
	for (unsigned i = 0; i < 4; i++) {
		width[i] = m->fake->job[(before + i) % PVR_FAKE_JOBS].pass.width;
	}
	test_check(width[0] == 64 && width[1] == 128 && width[2] == 128 && width[3] == 128, "in that order", width[0]);
	mmd_command_buffer_release(cb);
	mmd_render_pipeline_release(of_wide);
	mmd_texture_release(of_video);
	mmd_texture_release(of_words);
	mmd_buffer_release(surface);
}

/* -- waits -- */

struct metal_told {
	atomic_uint scheduled, completed;
	atomic_ulong value;
};

static void
metal_scheduled(void *with)
{
	atomic_fetch_add(&((struct metal_told *)with)->scheduled, 1);
}

static void
metal_completed(void *with)
{
	atomic_fetch_add(&((struct metal_told *)with)->completed, 1);
}

static void
metal_reached(void *with, uint64_t value)
{
	atomic_store(&((struct metal_told *)with)->value, value);
}

/* one queue waits for another, and the CPU for both */
static void
test_events(struct metal *m)
{
	NmbQueue *second = mmd_queue_new(m->device);
	NmbEvent *event = mmd_event_new(m->device, true);
	NmbCommandBuffer *waits = mmd_command_buffer_new(second), *signals = mmd_command_buffer_new(m->queue);
	struct metal_told told = { 0 };

	test_check(mmd_command_buffer_wait_event(waits, event, 1) && metal_kernel(m, waits, m->offscreen) && mmd_command_buffer_signal_event(waits, event, 2),
	    "a command buffer that waits", 0);
	test_check(mmd_shared_event_notify(event, 2, metal_reached, &told) && mmd_command_buffer_on_scheduled(signals, metal_scheduled, &told) &&
	    mmd_command_buffer_on_completed(signals, metal_completed, &told), "handlers", 0);
	test_check(mmd_command_buffer_commit(waits), "the one that waits first", 0);
	test_check(metal_pass(m, signals, m->offscreen, NULL, 128, 128, m->icon, 1) && mmd_command_buffer_signal_event(signals, event, 1) &&
	    mmd_command_buffer_commit(signals), "the one that signals", 0);
	test_check(mmd_shared_event_wait(event, 2, 10000) && mmd_command_buffer_wait(waits, 10000) == 0 && mmd_command_buffer_wait(signals, 10000) == 0 &&
	    mmd_shared_event_value(event) == 2, "both are over", (long)mmd_shared_event_value(event));
	/* the last command buffer is the kernel's: it was submitted behind the picture it reads */
	test_check(m->fake->job[(m->fake->jobs - 1) % PVR_FAKE_JOBS].queue == PVR_USER_COMPUTE, "in the order of the event", 0);
	/* an event's handler runs on a thread of its own, which nobody waits for: on a busy machine that is after all of this */
	for (unsigned ms = 0; atomic_load(&told.value) == 0 && ms < 10000; ms++) {
		usleep(1000);
	}
	mmd_command_buffer_release(waits);
	mmd_command_buffer_release(signals);
	mmd_queue_release(second);
	mmd_event_release(event);
	test_check(told.scheduled == 1 && told.completed == 1 && told.value == 2, "each handler once", told.completed);
}

/* a job that fails is its command buffer's error, and nobody else's */
static void
test_failed_job(struct metal *m)
{
	NmbQueue *const queue = m->queue;
	NmbCommandBuffer *cb;
	char why[256] = "";

	/* only a real GPU's passes are asked whether they failed, and a queue's threads look at that as they start */
	m->fake->gpu.gpu.simulated = false;
	m->queue = mmd_queue_new(m->device);
	cb = mmd_command_buffer_new(m->queue);
	m->fake->failed = PVR_USER_JOB(PVR_USER_PICTURES, m->fake->last[PVR_USER_PICTURES] + 1);
	test_check(metal_pass(m, cb, m->offscreen, NULL, 128, 128, m->icon, 1) && metal_kernel(m, cb, m->offscreen) && mmd_command_buffer_commit(cb), "a command buffer", 0);
	mmd_command_buffer_wait(cb, 10000);
	mmd_command_buffer_error(cb, why, sizeof(why));
	test_check(mmd_command_buffer_status(cb) == 5 && strstr(why, "pass 0") != NULL, why, (long)mmd_command_buffer_status(cb));
	mmd_command_buffer_release(cb);
	m->fake->failed = 0;
	test_check(metal_frame(m, 3), "the frame after it", 0);
	mmd_queue_release(m->queue);
	m->queue = queue;
	m->fake->gpu.gpu.simulated = true;
}

/* -- one frame after another -- */

static void
test_many_frames(struct metal *m)
{
	uint64_t made;

	for (unsigned i = 0; i < 4; i++) {
		metal_frame(m, 40);
	}
	made = m->fake->stats.creates;
	for (unsigned i = 0; i < 30; i++) {
		test_check(metal_frame(m, 40), "one frame of many", i);
	}
	/* blocks for code: one for some eighty passes */
	test_check(m->fake->stats.creates - made <= 2, "frames that ask for no memory", (long)(m->fake->stats.creates - made));
}

/* iOS lays out an IOSurface in rows of 64 bytes, and Core Animation asks whether we take that. One 100 pixels wide, behind 64 bytes of something else, is
 * drawn to and then sampled */
static void
test_rows_of_64(struct metal *m)
{
	static const char *const asked[5] = { "iosurfaceReadOnlyTextureAlignmentBytes", "iosurfaceTextureAlignmentBytes", "linearTextureAlignmentBytes",
		"deviceLinearTextureAlignmentBytes", "deviceLinearReadOnlyTextureAlignmentBytes" };
	const struct NmbSurfacePlane plane = { .offset = 64, .bytes_per_row = 448, .surface = 77 };
	const struct NmbTextureDescriptor desc = { .type = 2, .format = METAL_BGRA, .width = 100, .height = 100, .levels = 1, .samples = 1, .usage = 5 };
	NmbTexture *narrow = mmd_texture_new_iosurface(m->pages, &desc, &plane);
	NmbCommandBuffer *cb = mmd_command_buffer_new(m->queue);
	uint64_t answer = 0;

	for (unsigned i = 0; i < 5; i++) {
		test_check(mmd_device_answer(m->device, asked[i], 0, &answer) && answer == 64, asked[i], (long)answer);
	}
	test_check(mmd_device_answer(m->device, "minimumLinearTextureAlignmentForPixelFormat:", METAL_BGRA, &answer) && answer == 64, "the public question",
	    (long)answer);
	test_check(narrow != NULL && metal_pass(m, cb, narrow, NULL, 100, 100, m->icon, 1) && metal_pass(m, cb, m->offscreen, NULL, 128, 128, narrow, 1) &&
	    mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0 && mmd_command_buffer_status(cb) == 4, "a surface with rows of 448 bytes", 0);
	mmd_command_buffer_release(cb);
	mmd_texture_release(narrow);
}

/* most apps leave renderTargetWidth and renderTargetHeight at 0: the pass is as its smallest attachment, a level of a texture too */
static void
test_no_size(struct metal *m)
{
	const uint64_t levels[2] = { 2, 1 }, slices[2] = { 0, 1 };
	const struct pvr_user_pass *pass;

	for (unsigned i = 0; i < 4; i++) {
		static const uint32_t width[4] = { METAL_WIDTH, METAL_WIDTH, 32, 100 }, height[4] = { METAL_HEIGHT, METAL_HEIGHT, 32, METAL_HEIGHT };
		NmbTexture *level = mmd_texture_new_view(m->blurred, METAL_BGRA, 2, levels, slices, false), *target = i == 2 ? level : m->drawable;
		NmbCommandBuffer *cb = mmd_command_buffer_new(m->queue);

		test_check(level != NULL && metal_pass(m, cb, target, i == 1 ? m->glow : NULL, i == 3 ? 100 : 0, 0, m->icon, 1) && mmd_command_buffer_commit(cb) &&
		    mmd_command_buffer_wait(cb, 10000) == 0 && mmd_command_buffer_status(cb) == 4, "a pass that does not say how large it is", i);
		pass = &m->fake->job[(m->fake->jobs - 1) % PVR_FAKE_JOBS].pass;
		test_check(pass->width == width[i] && pass->height == height[i], "as large as its smallest attachment", (long)(pass->width * 10000 + pass->height));
		mmd_command_buffer_release(cb);
		mmd_texture_release(level);
	}
}

static double
metal_now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* PVR_TIME=1: what the thread that encodes needs, the queue's own threads not counted */
static void
metal_time(struct metal *m)
{
	static const unsigned draws[3] = { 10, 40, 200 };

	for (unsigned i = 0; i < 3; i++) {
		const double begin = metal_now();

		for (unsigned n = 0; n < 500; n++) {
			metal_frame(m, draws[i]);
		}
		printf("pvr-driver-test: through Metal, a frame of 2 passes with %u draws each and a dispatch: %.4f ms\n", draws[i], (metal_now() - begin) / 500);
	}
}

void
test_metal(void)
{
	struct metal m;

	metal_open(&m);
	test_frame(&m);
	test_texels(&m);
	test_blits_drawn(&m);
	test_held(&m);
	test_events(&m);
	test_failed_job(&m);
	test_four_samples(&m);
	test_rows_of_64(&m);
	test_no_size(&m);
	test_many_frames(&m);
	if (getenv("PVR_TIME") != NULL) {
		metal_time(&m);
	}
	metal_close(&m);
}
