/* SPDX-License-Identifier: MIT-0 */
/* Passes of four samples a pixel (MM_MSAA=1, off unless asked for): where the samples are while the pass is drawn, what
 * becomes of them, and what is refused. */
#include "driver_test_scene.h"

#include "mm_log.h"

#define SAMPLES_WIDE    224u    /* the scene's sides, made multiples of 32 */
#define SAMPLES_HIGH    96u
#define SAMPLES_BYTES   (SAMPLES_WIDE * SAMPLES_HIGH * 4u * 4u)

struct samples {
	struct scene *s;
	struct mm_image *depth, *stencil;       /* without memory */
	struct mm_pipeline *pipeline;           /* for four samples */
};

static struct mm_pipeline_desc
samples_pipeline(const struct scene *s)
{
	return (struct mm_pipeline_desc){ .vs_air = s->function[0], .fs_air = s->function[1], .color_formats = { MM_FMT_BGRA8_UNORM }, .attribute_count = 2,
		.attributes = { { 29, 0, 0 }, { 29, 8, 0 } }, .buffer_stride = { 16 }, .sample_count = 4 };
}

/* cleared, and its samples made one in the scene's target */
static struct mm_pass_desc
samples_pass(const struct scene *s)
{
	return (struct mm_pass_desc){ .width = SCENE_WIDTH, .height = SCENE_HEIGHT, .sample_count = 4,
		.colors[0] = { .image = s->tiles, .load = MM_LOAD_CLEAR, .store = MM_STORE_RESOLVE, .clear = { 0.25f, 0.5f, 0.75f, 1 }, .resolve = s->target } };
}

static struct mm_draw
samples_draw(const struct samples *m)
{
	struct mm_draw d = scene_draw(m->s);

	d.pipeline = m->pipeline;
	return d;
}

/* -- off -- */

static void
samples_off(struct scene *s)
{
	const struct mm_pipeline_desc pipeline = samples_pipeline(s);
	const struct mm_pass_desc pass = samples_pass(s);

	scene_samples(false);
	test_check(!mm_switch_msaa(), "off unless asked for", 0);
	test_check(mm_pass_begin(s->gpu.device, &pass) == NULL && strstr(mm_last_error(), "MM_MSAA") != NULL, "samples: a pass, off", 0);
	test_check(mm_pipeline_new(s->gpu.device, &pipeline) == NULL && strstr(mm_last_error(), "MM_MSAA") != NULL, "samples: a pipeline, off", 0);
}

/* -- on -- */

static void
samples_drawn(const struct samples *m)
{
	struct scene *s = m->s;
	const struct mm_pass_desc desc = samples_pass(s);
	const struct mm_draw d = samples_draw(m);
	struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);
	const struct pvr_program *program;
	const struct pvr_user_pass *u;
	struct registers r;

	test_check(pass != NULL, "samples: a pass", 0);
	if (pass == NULL) {
		return;
	}
	test_check(pass->n_lent == 1 && pass->lent[0].size >= SAMPLES_BYTES, "samples: memory for all of them", (long)pass->lent[0].size);
	test_check(pass->uses.nr == 1 && pass->uses.ranges[0].written && pass->uses.ranges[0].gpu == s->bo[SCENE_TARGET].gpu,
	    "samples: only the average is anybody else's business", pass->uses.nr);
	test_check(mm_pass_draw(pass, &d), "samples: a draw", 0);
	test_check(scene_submit(s, pass) != 0, "samples: a job", 0);
	u = &scene_job(s)->pass;
	test_check(u->samples_log2 == 2 && (u->flags & PVR_USER_EVERYWHERE) != 0, "samples: how many", u->samples_log2);

	/* at the end one image, of the average; when the triangles are too many, all samples to where they are looked for again */
	{
		const struct pvr_image all = { .type = PVR_IMAGE_2D, .pixel = s->tiles->seen.pixel, .width = SCENE_WIDTH, .height = SCENE_HEIGHT, .depth = 1,
			.layers = 1, .levels = 1, .level_count = 1, .swizzle = { 0, 1, 2, 3 }, .address = pass->lent[0].gpu, .samples_log2 = 2 };
		const struct pvr_store average = { .va = s->bo[SCENE_TARGET].gpu, .stride = SCENE_ROW / 4, .averages = true, .swizzle = { 2, 1, 0, 3 } };
		const struct pvr_store each = { .va = pass->lent[0].gpu, .swizzle = { 2, 1, 0, 3 } };
		uint32_t want[2][PVR_IMAGE_JOB_WORDS];

		pvr_target_image(want[0], &average, SCENE_WIDTH, SCENE_HEIGHT);
		pvr_target_image(want[1], &each, SCENE_WIDTH, SCENE_HEIGHT);
		test_check(u->end.images == 1 && u->spill.images == 1, "samples: an image each time", u->end.images);
		for (unsigned i = 1; i < PVR_IMAGE_JOB_WORDS; i++) {
			test_check(u->end.image[0][i] == want[0][i], "samples: the image of the average", i);
			test_check(u->spill.image[0][i] == want[1][i], "samples: the image of all of them", i);
		}
		program = scene_start_program(s, PVR_BEGINS_TEXTURE, 0, 0, 2);
		scene_start_registers(&u->again, &r);
		test_check(scene_state_is(&r, program, &all), "samples: a tile that begins again", 0);
	}
	mm_pass_destroy_done(pass, true);
}

static void
samples_depth(const struct samples *m)
{
	struct scene *s = m->s;
	struct mm_pass_desc desc = samples_pass(s);
	const struct pvr_user_pass *u;
	struct mm_pass *pass;

	desc.depth = (struct mm_pass_zs){ .image = m->depth, .load = MM_LOAD_CLEAR, .clear_depth = 1 };
	desc.stencil = (struct mm_pass_zs){ .image = m->stencil, .load = MM_LOAD_CLEAR };
	pass = mm_pass_begin(s->gpu.device, &desc);
	test_check(pass != NULL && pass->n_lent == 3 && pass->lent[1].size >= SAMPLES_BYTES && pass->lent[2].size >= SAMPLES_BYTES / 4,
	    "samples: memory for depth and stencil", 0);
	if (pass != NULL) {
		scene_submit(s, pass);
		u = &scene_job(s)->pass;
		test_check(u->depth == pass->lent[1].gpu && u->stencil == pass->lent[2].gpu && u->depth_width == 0 && u->depth_height == 0 &&
		    u->depth_bytes == SAMPLES_BYTES + SAMPLES_BYTES / 4, "samples: depth and stencil", u->depth_bytes);
		mm_pass_destroy_done(pass, true);
	}
	desc.depth.store = MM_STORE_RESOLVE;
	test_check(mm_pass_begin(s->gpu.device, &desc) == NULL && strstr(mm_last_error(), "only colours") != NULL, "samples: an average of depths", 0);
}

/* textures that Metal gave memory: the samples are there while the pass is drawn, and the pass has none for them */
static void
samples_own_memory(const struct samples *m)
{
	struct scene *s = m->s;
	const uint64_t color = s->bo[SCENE_OUT].gpu, depth = color + 2 * SAMPLES_BYTES;
	struct mm_pass_desc desc = samples_pass(s);
	struct mm_image *image[2] = { mm_image_new_msaa(s->gpu.device, MM_FMT_BGRA8_UNORM, SCENE_WIDTH, SCENE_HEIGHT, 4, color),
		mm_image_new_msaa(s->gpu.device, 252, SCENE_WIDTH, SCENE_HEIGHT, 4, depth) };
	const struct pvr_store each = { .va = color, .swizzle = { 2, 1, 0, 3 } };
	uint32_t want[PVR_IMAGE_JOB_WORDS];
	struct mm_pass *pass;

	test_check(mm_image_size_msaa(MM_FMT_BGRA8_UNORM, SCENE_WIDTH, SCENE_HEIGHT, 4) == SAMPLES_BYTES, "samples: how much memory", 0);
	test_check(mm_image_size_msaa(MM_FMT_BGRA8_UNORM, SCENE_WIDTH, SCENE_HEIGHT, 1) == 0 &&
	    mm_image_size_msaa(MM_FMT_BGRA8_UNORM, SCENE_WIDTH, SCENE_HEIGHT, 8) == 0,
	    "samples: one, or eight, in a texture", 0);
	desc.colors[0].image = image[0];
	desc.depth = (struct mm_pass_zs){ .image = image[1], .load = MM_LOAD_CLEAR, .clear_depth = 1 };
	pass = image[0] != NULL && image[1] != NULL ? mm_pass_begin(s->gpu.device, &desc) : NULL;
	test_check(pass != NULL && pass->n_lent == 0, "samples: in the texture's memory", 0);
	if (pass != NULL) {
		test_check(pass->uses.nr == 3 && pass->uses.ranges[0].written && pass->uses.ranges[1].written && pass->uses.ranges[2].written,
		    "samples: memory others wait for", pass->uses.nr);
		scene_submit(s, pass);
		pvr_target_image(want, &each, SCENE_WIDTH, SCENE_HEIGHT);
		test_check(memcmp(&scene_job(s)->pass.spill.image[0][1], &want[1], sizeof(want) - sizeof(want[0])) == 0, "samples: where they are", 0);
		test_check(scene_job(s)->pass.depth == depth, "samples: where depth is", 0);
		mm_pass_destroy_done(pass, true);
	}
	mm_image_destroy(image[0]);
	mm_image_destroy(image[1]);
}

/* -- refused -- */

static void
samples_no(const struct samples *m, const struct mm_pass_desc *desc, const char *why)
{
	struct mm_pass *pass = mm_pass_begin(m->s->gpu.device, desc);

	test_check(pass == NULL && strstr(mm_last_error(), why) != NULL, why, 0);
	mm_pass_destroy(pass);
}

static void
samples_refused(const struct samples *m)
{
	struct scene *s = m->s;
	struct mm_image *other = mm_image_new(s->gpu.device, MM_FMT_RGBA8_UNORM, SCENE_WIDTH, SCENE_HEIGHT, s->bo[SCENE_OUT].gpu, SCENE_ROW);
	struct mm_image *whole = mm_image_new(s->gpu.device, 73, SCENE_WIDTH, SCENE_HEIGHT, 0, 0);      /* RGBA8Uint */
	struct mm_image *numbers = mm_image_new(s->gpu.device, 73, SCENE_WIDTH, SCENE_HEIGHT, s->bo[SCENE_OUT].gpu, SCENE_ROW);
	struct mm_pass_desc desc = samples_pass(s);

	CHECK(other != NULL && whole != NULL && numbers != NULL);
	desc.sample_count = 2;
	samples_no(m, &desc, "2 samples");
	desc = samples_pass(s);
	desc.sample_count = 1;
	samples_no(m, &desc, "one sample a pixel");
	desc = samples_pass(s);
	desc.colors[0].image = s->target;
	samples_no(m, &desc, "of one sample");
	desc = samples_pass(s);
	desc.colors[0].load = MM_LOAD_LOAD;
	samples_no(m, &desc, "loaded or stored");
	desc = samples_pass(s);
	desc.colors[0].store = MM_STORE_STORE;
	samples_no(m, &desc, "loaded or stored");
	desc = samples_pass(s);
	desc.colors[0].resolve = NULL;
	samples_no(m, &desc, "no texture for it");
	desc.colors[0].resolve = s->tiles;
	samples_no(m, &desc, "in a memoryless texture");
	desc.colors[0].resolve = s->texture;
	samples_no(m, &desc, "smaller");
	desc.colors[0].resolve = other;
	samples_no(m, &desc, "another format");
	desc.colors[0].image = whole;
	desc.colors[0].resolve = numbers;
	samples_no(m, &desc, "no average");
	mm_image_destroy(other);
	mm_image_destroy(whole);
	mm_image_destroy(numbers);
}

/* a pipeline's samples are the pass's, or its shaders run for the wrong ones */
static void
samples_mixed(const struct samples *m)
{
	struct scene *s = m->s;
	struct mm_pass_desc desc = samples_pass(s);
	struct mm_draw d = scene_draw(s);
	struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);

	test_check(!mm_pass_draw(pass, &d) && strstr(mm_last_error(), "for 1 samples") != NULL, "samples: a pipeline for one", 0);
	mm_pass_destroy(pass);
	desc = scene_pass(s);
	d = samples_draw(m);
	pass = mm_pass_begin(s->gpu.device, &desc);
	test_check(!mm_pass_draw(pass, &d) && strstr(mm_last_error(), "for 4 samples") != NULL, "samples: a pipeline for four", 0);
	mm_pass_destroy(pass);
}

void
test_samples(void)
{
	struct scene scene;
	struct samples m = { .s = &scene };
	struct mm_pipeline_desc desc;

	scene_begin(&scene);
	samples_off(&scene);
	scene_samples(true);
	desc = samples_pipeline(&scene);
	m.pipeline = mm_pipeline_new(scene.gpu.device, &desc);
	m.depth = mm_image_new(scene.gpu.device, 252, SCENE_WIDTH, SCENE_HEIGHT, 0, 0);         /* Depth32Float */
	m.stencil = mm_image_new(scene.gpu.device, 253, SCENE_WIDTH, SCENE_HEIGHT, 0, 0);       /* Stencil8 */
	CHECK(m.pipeline != NULL && m.depth != NULL && m.stencil != NULL);
	samples_drawn(&m);
	samples_depth(&m);
	samples_own_memory(&m);
	samples_refused(&m);
	samples_mixed(&m);
	mm_image_destroy(m.depth);
	mm_image_destroy(m.stencil);
	mm_pipeline_destroy(m.pipeline);
	scene_end(&scene);
	scene_samples(false);
}
