/* SPDX-License-Identifier: MIT-0 */
/* Render passes (driver/pass): what the core would find in them, read as it reads it. */
#include "driver_test_scene.h"

#include "mm_log.h"
#include "pvr_common.h"
#include "pvr_sampler.h"
#include "pvr_starts.h"

#include <math.h>

/* -- draws -- */

#define PICTURE_DRAWS   8u

struct picture {
	struct scene *s;
	struct seen seen[PICTURE_DRAWS];
	uint32_t n;
};

static void
picture_draw(const struct seen *seen, uint32_t n, void *with)
{
	struct picture *p = with;

	CHECK(n == p->n && n < PICTURE_DRAWS);
	p->seen[p->n++] = *seen;
}

/* the last job's draws */
static void
picture_read(struct picture *p, struct scene *s)
{
	p->s = s;
	p->n = 0;
	walk_draws(scene_job(s)->pass.root, (SCENE_WIDTH + 31) / 32, (SCENE_HEIGHT + 31) / 32, picture_draw, p);
}

static bool
picture_holds(uint64_t gpu, const void *data, uint32_t bytes)
{
	return memcmp(memory_at(gpu, bytes / 4), data, bytes) == 0;
}

static void
picture_look(struct picture *p, unsigned i, const float offset[2], const float tint[4])
{
	const struct pvr_program *vertex = &p->s->pipeline->vertex.program, *fragment = &p->s->pipeline->fragment.program;
	const struct seen *seen = &p->seen[i];

	test_check(scene_address(&seen->vertex, scene_register(vertex, PVR_SHARED_CONSTANTS, p->s->pipeline->slot_at[0])) ==
	    p->s->bo[SCENE_VERTICES].gpu + 32, "the vertices of a draw", i);
	test_check(picture_holds(scene_address(&seen->vertex, scene_register(vertex, PVR_SHARED_CONSTANTS, 1)), offset, 8), "bytes for the vertex function", i);
	test_check(picture_holds(scene_address(&seen->fragment, scene_register(fragment, PVR_SHARED_CONSTANTS, 0)), tint, 16), "bytes for the fragment function", i);
	test_check(seen->fragment.word[scene_register(fragment, PVR_SHARED_TEXTURE, 0)] == p->s->texture->words.handle, "the texture of a draw", i);
	test_check(seen->fragment.word[scene_register(fragment, PVR_SHARED_SAMPLER, 0)] != 0, "the sampler of a draw", i);
}

static uint64_t
picture_more(struct mm_pass *pass, const struct mm_draw *d)
{
	const uint64_t before = pvr_blocks_written(&pass->own);

	test_check(mm_pass_draw(pass, d), "a draw", (long)pass->drawn.draws);
	return pvr_blocks_written(&pass->own) - before;
}

/* a draw writes what is another than for the one before it, and no more */
static void
test_draws_say_little(struct scene *s)
{
	const struct mm_pass_desc desc = scene_pass(s);
	struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);
	const float tint[4] = { 1, 2, 3, 5 }, offset[2] = { 0, 1 }, same[4] = { 1, 2, 3, 4 };
	struct mm_draw d = scene_draw(s);
	struct picture p;
	uint64_t some, more;

	if (pass == NULL) {
		test_check(false, "a pass", 0);
		return;
	}
	picture_more(pass, &d);
	d.buffers[1][0].cpu = same;                                     /* at another place, but the same */
	some = picture_more(pass, &d);
	test_check(some == PVR_VDM_NUMBERS_WORDS * 4, "a draw like the one before it: only its numbers", (long)some);
	d.vertex_count = 3;
	some = picture_more(pass, &d);
	test_check(some == PVR_VDM_NUMBERS_WORDS * 4, "another number of vertices", (long)some);
	d.scissor[0] = 10; d.scissor[1] = 20; d.scissor[2] = 100; d.scissor[3] = 65530;
	more = picture_more(pass, &d);
	test_check(more > some && more <= some + PVR_PPP_WORDS_MOST * 4 + 16, "another scissor: the state, and no registers", (long)more);
	d.buffers[1][0].cpu = tint;
	picture_more(pass, &d);
	d.buffers[0][1].cpu = offset;
	d.cull_back = true;
	d.front_ccw = true;
	picture_more(pass, &d);
	test_check(scene_submit(s, pass) != 0, "a picture's job", 0);

	picture_read(&p, s);
	test_check(p.n == 6, "draws in the list", p.n);
	for (unsigned i = 0; i < p.n; i++) {
		picture_look(&p, i, i < 5 ? s->offset : offset, i < 4 ? s->tint : tint);
		test_check(p.seen[i].numbers[0] == (i < 2 ? 4u : 3u) && p.seen[i].numbers[1] == 1 && p.seen[i].numbers[2] == 4, "the numbers of a draw", i);
		test_check(!p.seen[i].indexed && p.seen[i].shape == 0x280080, "what vertices make", i);
	}
	test_check(p.seen[0].scissor[0] == SCENE_WIDTH << 16 && p.seen[0].scissor[1] == SCENE_HEIGHT << 16, "no scissor: all of the picture", p.seen[0].scissor[0]);
	test_check(p.seen[3].scissor[0] == (110u << 16 | 10) && p.seen[3].scissor[1] == (SCENE_HEIGHT << 16 | 20), "a scissor", p.seen[3].scissor[1]);
	test_check((p.seen[4].state[p.seen[4].state_words - 4] & 0x10003) == 0 &&
	    (p.seen[5].state[p.seen[5].state_words - 4] & 0x10003) == (0x10000 | PVR_CULL_BACK), "sides", p.seen[5].state[p.seen[5].state_words - 4]);
	mm_pass_destroy_done(pass, true);
}

static void
test_indices(struct scene *s)
{
	const struct mm_pass_desc desc = scene_pass(s);
	struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);
	struct mm_draw d = scene_draw(s);
	struct picture p;

	d.index_size = 2;
	d.index_gpu = s->bo[SCENE_INDICES].gpu + 6;
	d.vertex_count = 30;
	d.vertex_start = 0;
	d.base_vertex = -3;
	d.instance_count = 7;
	d.base_instance = 5;
	picture_more(pass, &d);
	d.index_size = 3;
	test_check(!mm_pass_draw(pass, &d), "indices of three bytes", 0);
	d.index_size = 0;
	d.vertex_count = 0;
	test_check(mm_pass_draw(pass, &d) && pass->drawn.draws == 1, "a draw of nothing", 0);
	scene_submit(s, pass);
	picture_read(&p, s);
	test_check(p.n == 1 && p.seen[0].indexed && !p.seen[0].wide && p.seen[0].indices == d.index_gpu && p.seen[0].index_bytes == 60, "indices", p.seen[0].index_bytes);
	test_check(p.seen[0].numbers[0] == 30 && p.seen[0].numbers[1] == 7 && p.seen[0].numbers[2] == 0 && p.seen[0].numbers[3] == (uint32_t)-3 &&
	    p.seen[0].numbers[4] == 5, "numbers of a draw with indices", p.seen[0].numbers[3]);
	mm_pass_destroy_done(pass, true);
}

/* a draw that is refused halfway leaves nothing out of the next one */
static void
test_after_refusal(struct scene *s)
{
	const struct mm_pass_desc desc = scene_pass(s);
	struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);
	const float tint[4] = { 9, 9, 9, 9 };
	struct mm_draw d = scene_draw(s), wrong;
	struct picture p;

	picture_more(pass, &d);
	d.buffers[1][0].cpu = tint;
	wrong = d;
	wrong.textures[0] = NULL;
	test_check(!mm_pass_draw(pass, &wrong) && strstr(mm_last_error(), "texture 0") != NULL, "a draw without its texture", 0);
	picture_more(pass, &d);
	scene_submit(s, pass);
	test_check(!mm_pass_draw(pass, &d), "a draw after the end", 0);
	picture_read(&p, s);
	test_check(p.n == 2, "a refused draw", p.n);
	picture_look(&p, 0, s->offset, s->tint);
	picture_look(&p, 1, s->offset, tint);
	mm_pass_destroy_done(pass, true);
}

/* -- targets -- */

/* what a start shader is given: the state of a target, and the colours */
static void
test_start_registers(const struct pvr_user_background *b, struct registers *r)
{
	memset(r, 0, sizeof(*r));
	r->n = b->shared_registers;
	walk_loads(r, b->shared_code, b->shared_data, b->shared_data_words);
}

static const struct pvr_program *
test_start_program(struct scene *s, enum pvr_begins begins, uint8_t at, unsigned target)
{
	struct pvr_start_state state;
	const struct pvr_shader *shader;
	const unsigned made = s->gpu.device->starts.made;

	memset(&state, 0, sizeof(state));
	state.target[target].format = PIPE_FORMAT_B8G8R8A8_UNORM;
	state.target[target].begins = begins;
	state.target[target].at = at;
	shader = pvr_starts_find(s->gpu.device, &state);
	CHECK(shader != NULL);
	test_check(s->gpu.device->starts.made == made, "a shader for the start of a tile, made once", made);
	return shader->program;
}

/* whether the words at a handle tell of rows at such a place */
static bool
test_state_is(const struct registers *r, const struct pvr_program *program, const struct pvr_image *image)
{
	uint32_t want[PVR_IMAGE_WORDS];
	const int at = scene_register(program, PVR_SHARED_TEXTURE, 0);

	return at >= 0 && pvr_image_state(image, want) &&
	    memcmp(memory_in(PVR_ROOM_STATES, r->word[at] << 4, PVR_IMAGE_WORDS), want, sizeof(want)) == 0;
}

static void
test_clear_and_load(struct scene *s)
{
	static const float quarter[4] = { 0.25f, 0.5f, 0.75f, 1 };
	struct mm_pass_desc desc = scene_pass(s);
	struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);
	struct pvr_image rows = { .type = PVR_IMAGE_LINEAR, .pixel = s->target->seen.pixel, .width = SCENE_WIDTH, .height = SCENE_HEIGHT, .depth = 1, .layers = 1,
		.levels = 1, .level_count = 1, .stride = SCENE_ROW / 4, .address = s->bo[SCENE_TARGET].gpu, .swizzle = { 0, 1, 2, 3 } };
	const struct pvr_program *program;
	const struct pvr_user_pass *u;
	struct registers r;
	struct mm_draw d;

	test_check(scene_submit(s, pass) != 0, "a pass that only clears", 0);
	u = &scene_job(s)->pass;
	test_check(scene_job(s)->queue == PVR_USER_PICTURES && u->width == SCENE_WIDTH && u->height == SCENE_HEIGHT && u->samples_log2 == 0 && u->pixel_words == 1,
	    "a picture", u->pixel_words);
	test_check((u->flags & PVR_USER_EVERYWHERE) != 0 && u->end.images == 1 && u->spill.images == 1, "a clear goes everywhere", u->flags);
	program = test_start_program(s, PVR_BEGINS_COLOR, 0, 0);
	test_start_registers(&u->background, &r);
	test_check(picture_holds(scene_address(&r, scene_register(program, PVR_SHARED_CONSTANTS, PVR_START_COLORS)), quarter, 16), "the colour of a clear", 0);
	program = test_start_program(s, PVR_BEGINS_TEXTURE, 0, 0);
	test_start_registers(&u->again, &r);
	test_check(test_state_is(&r, program, &rows), "what a tile that begins again loads", 0);
	mm_pass_destroy_done(pass, true);

	/* nothing drawn, nothing changed: no job */
	desc.colors[0].load = MM_LOAD_LOAD;
	pass = mm_pass_begin(s->gpu.device, &desc);
	test_check(scene_submit(s, pass) == 0, "a pass that does nothing", 0);
	mm_pass_destroy_done(pass, true);

	/* what is loaded is what is in memory, not what a texture's swizzle makes of it */
	test_check(mm_image_swizzle(s->target, 0x02030405), "a swizzle", 0);
	pass = mm_pass_begin(s->gpu.device, &desc);
	d = scene_draw(s);
	picture_more(pass, &d);
	scene_submit(s, pass);
	u = &scene_job(s)->pass;
	test_check((u->flags & PVR_USER_EVERYWHERE) == 0, "tiles nothing is drawn in stay as they are", u->flags);
	test_start_registers(&u->background, &r);
	test_check(test_state_is(&r, program, &rows), "a target that is loaded", 0);
	mm_pass_destroy_done(pass, true);
	mm_image_swizzle(s->target, 0);
}

/* a target in the core's order: a small level of a large texture, whose sides are not powers of two */
static void
test_levels(struct scene *s)
{
	const uint64_t bytes = mm_image_size(MM_FMT_BGRA8_UNORM, 129, 100, 8);
	struct mm_image *image, *level;
	struct mm_pass_desc desc = scene_pass(s);
	struct mm_pass *pass;
	struct mm_bo bo;

	CHECK(s->gpu.fake->gpu.gpu.ops->bo_new(s->gpu.fake, bytes, false, "mmd-texture", &bo));
	image = mm_image_new_levels(s->gpu.device, MM_FMT_BGRA8_UNORM, 129, 100, 8, bo.gpu, 0);
	level = image != NULL ? mm_image_new_layer_view(image, 0, 3) : NULL;
	CHECK(level != NULL);
	desc.width = 9;
	desc.height = 12;
	desc.colors[0].image = level;
	pass = mm_pass_begin(s->gpu.device, &desc);
	test_check(pass != NULL, "a level as a target", 0);
	if (pass != NULL) {
		const struct pvr_store store = { .va = bo.gpu + image->layout.level[3], .width = 32, .height = 16, .swizzle = { 2, 1, 0, 3 } };
		uint32_t want[PVR_IMAGE_JOB_WORDS];
		const uint32_t *got = pass->picture.pass.end.image[0];

		/* 129 is made 256: a row of level 3 has 32 pixels, although 16 would be enough for it */
		pvr_target_image(want, &store, 9, 12);
		test_check(got[1] == want[1] && ((got[0] ^ want[0]) & 0xff000000) == 0 && got[2] == 11 && got[3] == 8 && got[5] == 31, "the order of a level", got[5]);
		test_check(pass->uses.nr == 1 && pass->uses.ranges[0].gpu == store.va && pass->uses.ranges[0].size == 32 * 16 * 4, "a level's memory", (long)pass->uses.ranges[0].size);
		mm_pass_destroy(pass);
	}
	desc.width = 17;
	test_check(mm_pass_begin(s->gpu.device, &desc) == NULL && strstr(mm_last_error(), "smaller") != NULL, "a target smaller than the pass", 0);
	mm_image_destroy(level);
	mm_image_destroy(image);
	s->gpu.fake->gpu.gpu.ops->bo_free(s->gpu.fake, &bo);
}

static void
test_refused(struct scene *s, struct mm_pass_desc desc, const char *why)
{
	struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);

	test_check(pass == NULL && strstr(mm_last_error(), why) != NULL, why, 0);
	mm_pass_destroy(pass);
}

/* targets that live in tiles get memory for when a tile has to begin again */
static void
test_memoryless(struct scene *s)
{
	struct mm_pass_desc desc = scene_pass(s);
	struct mm_pass *pass;
	struct mm_draw d = scene_draw(s);
	const struct pvr_user_pass *u;

	desc.colors[1] = (struct mm_pass_color){ .image = s->tiles, .load = MM_LOAD_CLEAR };
	pass = mm_pass_begin(s->gpu.device, &desc);
	test_check(pass != NULL && pass->n_lent == 1 && pass->lent[0].size >= 256 * SCENE_HEIGHT * 4 && pass->target[1].at == 1, "memory for a target without any", 0);
	test_check(pass->uses.nr == 1, "memory of the pass's own is nobody else's business", pass->uses.nr);
	picture_more(pass, &d);
	scene_submit(s, pass);
	u = &scene_job(s)->pass;
	test_check(u->end.images == 1 && u->spill.images == 2, "stored only when it has to be", u->spill.images);
	mm_pass_destroy_done(pass, true);

	d.textures[0] = s->tiles;
	pass = mm_pass_begin(s->gpu.device, &desc);
	test_check(!mm_pass_draw(pass, &d) && strstr(mm_last_error(), "memoryless") != NULL, "a texture that is not in memory", 0);
	mm_pass_destroy(pass);
	desc.colors[1].load = MM_LOAD_LOAD;
	test_refused(s, desc, "memoryless");
	desc = scene_pass(s);
	desc.sample_count = 4;
	test_refused(s, desc, "samples");
	desc = scene_pass(s);
	desc.colors[1] = desc.colors[0];
	desc.colors[0].image = NULL;
	pass = mm_pass_begin(s->gpu.device, &desc);
	d = scene_draw(s);
	test_check(!mm_pass_draw(pass, &d) && strstr(mm_last_error(), "colour attachment 0") != NULL, "a pipeline for another pass", 0);
	mm_pass_destroy(pass);
}

/* -- depth -- */

static void
test_depth(struct scene *s)
{
	struct mm_image *depth = mm_image_new(s->gpu.device, 252, SCENE_WIDTH, SCENE_HEIGHT, 0, 0), *stencil = mm_image_new(s->gpu.device, 253, SCENE_WIDTH, SCENE_HEIGHT, 0, 0);
	struct mm_pass_desc desc = scene_pass(s);
	struct mm_draw d = scene_draw(s);
	struct mm_pass *pass;
	struct picture p;
	const struct pvr_user_pass *u;

	CHECK(depth != NULL && stencil != NULL);
	d.zs = (struct mm_draw_zs){ .set = true, .state = { .compare = PVR_LESS, .writes = true, .stencil = true, .front = { PVR_EQUAL, 1, 2, 3, 0xf0, 0x0f },
		.back = { PVR_ALWAYS, 0, 0, 0, 0xff, 0xff } }, .reference_front = 9, .reference_back = 8, .bias = 2, .slope_scale = 1 };
	/* a pass without depth: what the state says does not count */
	pass = mm_pass_begin(s->gpu.device, &desc);
	picture_more(pass, &d);
	test_check(pass->encoder.depth == PVR_ALWAYS && !pass->encoder.keeps_depth && !pass->encoder.stencil && !pass->encoder.bias, "no depth, no test", 0);
	mm_pass_destroy(pass);

	desc.depth = (struct mm_pass_zs){ .image = depth, .load = MM_LOAD_CLEAR, .clear_depth = 0.5f };
	desc.stencil = (struct mm_pass_zs){ .image = stencil, .load = MM_LOAD_CLEAR, .clear_stencil = 0x47 };
	pass = mm_pass_begin(s->gpu.device, &desc);
	test_check(pass != NULL && pass->n_lent == 2, "memory for depth and stencil", 0);
	if (pass != NULL) {
		picture_more(pass, &d);
		d.zs.state.compare = PVR_GREATER;
		picture_more(pass, &d);
		d.zs.set = false;
		picture_more(pass, &d);
		scene_submit(s, pass);
		u = &scene_job(s)->pass;
		test_check((u->flags & ~PVR_USER_EVERYWHERE) == (PVR_USER_DEPTH | PVR_USER_STENCIL) && u->depth == pass->lent[0].gpu && u->stencil == pass->lent[1].gpu,
		    "depth and stencil of the job", u->flags);
		test_check(u->depth_clear == 0x3f000000 && u->stencil_clear == 0x47 && u->depth_width == 256 && u->depth_height == 128, "what they start with", u->depth_width);
		picture_read(&p, s);
		test_check(p.n == 3 && (p.seen[0].state[2] >> 17 & 7) == PVR_LESS && (p.seen[1].state[2] >> 17 & 7) == PVR_GREATER &&
		    (p.seen[2].state[2] >> 17 & 7) == PVR_ALWAYS, "how depth is compared", p.seen[0].state[2]);
		test_check((p.seen[0].state[2] & 0xff) == 9 && (p.seen[0].state[2] >> 21 & 1) == 0 && (p.seen[2].state[2] >> 21 & 1) == 1, "what is kept", p.seen[0].state[2]);
		mm_pass_destroy_done(pass, true);
	}
	mm_image_destroy(depth);
	mm_image_destroy(stencil);
}

/* texels that are read by their place need a sampler too, one of the driver's */
static void
test_fetch(struct scene *s)
{
	const uint32_t handle = pvr_common_fetch(&s->gpu.device->common, &s->gpu.device->states);
	uint32_t want[PVR_SAMPLER_WORDS];

	pvr_sampler_state(&pvr_sampler_fetch, want);
	test_check(memcmp(memory_in(PVR_ROOM_STATES, handle << 4, PVR_SAMPLER_WORDS), want, sizeof(want)) == 0, "the sampler of a fetch", handle);
}

void
test_pictures_drawn(void)
{
	struct scene s;

	scene_begin(&s);
	test_draws_say_little(&s);
	test_indices(&s);
	test_after_refusal(&s);
	test_fetch(&s);
	test_clear_and_load(&s);
	test_levels(&s);
	test_memoryless(&s);
	test_depth(&s);
	scene_end(&s);
}
