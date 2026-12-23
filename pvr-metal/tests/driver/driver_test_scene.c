/* SPDX-License-Identifier: MIT-0 */
#include "driver_test_scene.h"

#include "mm_log.h"

#include <math.h>
#include <stdlib.h>

unsigned checks;
static struct pvr_fake *scene_memory;

/* -- memory, as the reader of streams wants it -- */

void
scene_reads(struct pvr_fake *fake)
{
	scene_memory = fake;
}

const uint32_t *
memory_at(uint64_t gpu, uint32_t words)
{
	const uint32_t *at = pvr_fake_at(scene_memory, gpu, (uint64_t)words * 4);

	CHECK((gpu & 3) == 0 && at != NULL);
	return at;
}

const uint32_t *
memory_in(enum pvr_room_kind kind, uint32_t offset, uint32_t words)
{
	static const uint64_t base[PVR_ROOMS] = { PVR_HEAP_GENERAL_BASE, PVR_HEAP_PDS_BASE, PVR_HEAP_USC_BASE, PVR_HEAP_LISTS_BASE,
		PVR_HEAP_RECORDS_BASE, PVR_HEAP_STATES_BASE };

	return memory_at(base[kind] + offset, words);
}

void
scene_samples(bool on)
{
	setenv("MM_MSAA", on ? "1" : "0", 1);
	mm_switches_reread();
}

/* -- the scene -- */

static struct mm_image *
scene_image(struct scene *s, uint32_t width, uint32_t height, uint64_t gpu, uint32_t row)
{
	struct mm_image *image = mm_image_new(s->gpu.device, MM_FMT_BGRA8_UNORM, width, height, gpu, row);

	CHECK(image != NULL);
	return image;
}

void
scene_begin(struct scene *s)
{
	static const char *const names[SCENE_FUNCTIONS] = { "mm_tint_vs", "mm_tint_fs", "mm_tg_cs", "mm_sample_cs", "mm_texw_cs" };
	struct mm_pipeline_desc desc;

	*s = (struct scene){ .gpu = test_open(), .offset = { 0.5f, 0.25f }, .tint = { 1, 2, 3, 4 } };
	scene_memory = s->gpu.fake;
	for (unsigned i = 0; i < SCENE_FUNCTIONS; i++) {
		s->function[i] = test_function(names[i], &s->library[i]);
	}
	for (unsigned i = 0; i < SCENE_PIECES; i++) {
		CHECK(s->gpu.fake->gpu.gpu.ops->bo_new(s->gpu.fake, SCENE_PIECE, false, "mmd-buffer", &s->bo[i]));
	}
	s->texture = scene_image(s, 16, 16, s->bo[SCENE_TEXTURE].gpu, 64);
	s->target = scene_image(s, SCENE_WIDTH, SCENE_HEIGHT, s->bo[SCENE_TARGET].gpu, SCENE_ROW);
	s->tiles = scene_image(s, SCENE_WIDTH, SCENE_HEIGHT, 0, 0);
	s->sampler = mm_sampler_new(s->gpu.device, 1, 1, 0, 0);
	desc = (struct mm_pipeline_desc){ .vs_air = s->function[0], .fs_air = s->function[1], .color_formats = { MM_FMT_BGRA8_UNORM }, .attribute_count = 2,
		.attributes = { { 29, 0, 0 }, { 29, 8, 0 } }, .buffer_stride = { 16 } };
	s->pipeline = mm_pipeline_new(s->gpu.device, &desc);
	s->groups = mm_kernel_new(s->gpu.device, s->function[2]);
	s->samples = mm_kernel_new(s->gpu.device, s->function[3]);
	s->fills = mm_kernel_new(s->gpu.device, s->function[4]);
	CHECK(s->fills != NULL && s->sampler != NULL && s->pipeline != NULL && s->groups != NULL && s->samples != NULL);
}

void
scene_end(struct scene *s)
{
	mm_pipeline_destroy(s->pipeline);
	mm_kernel_destroy(s->groups);
	mm_kernel_destroy(s->samples);
	mm_kernel_destroy(s->fills);
	mm_sampler_destroy(s->sampler);
	mm_image_destroy(s->texture);
	mm_image_destroy(s->target);
	mm_image_destroy(s->tiles);
	for (unsigned i = 0; i < SCENE_PIECES; i++) {
		s->gpu.fake->gpu.gpu.ops->bo_free(s->gpu.fake, &s->bo[i]);
	}
	for (unsigned i = 0; i < SCENE_FUNCTIONS; i++) {
		mm_air_function_destroy(s->function[i]);
		mm_air_library_destroy(s->library[i]);
	}
	test_close(&s->gpu);
	scene_memory = NULL;
}

struct mm_pass_desc
scene_pass(const struct scene *s)
{
	return (struct mm_pass_desc){ .width = SCENE_WIDTH, .height = SCENE_HEIGHT,
		.colors[0] = { .image = s->target, .load = MM_LOAD_CLEAR, .store = MM_STORE_STORE, .clear = { 0.25f, 0.5f, 0.75f, 1 } } };
}

struct mm_draw
scene_draw(struct scene *s)
{
	return (struct mm_draw){ .pipeline = s->pipeline, .primitive = MM_PRIM_TRIANGLE_STRIP, .vertex_start = 4, .vertex_count = 4, .instance_count = 1,
		.vertex_buffers = { s->bo[SCENE_VERTICES].gpu + 32 }, .vertex_buffer_size = { 4096 }, .textures = { s->texture }, .samplers = { s->sampler },
		.texture_count = 1, .sampler_count = 1, .buffer_mask_valid = true, .buffer_mask = { 2, 1 },
		.buffers = { { [1] = { 0, s->offset, sizeof(s->offset) } }, { [0] = { 0, s->tint, sizeof(s->tint) } } } };
}

uint64_t
scene_submit(struct scene *s, struct mm_pass *pass)
{
	uint64_t job, none;

	CHECK(mm_pass_end(pass, &job, &none) && none == 0);
	CHECK(s->gpu.fake->gpu.gpu.ops->submit(s->gpu.fake, job, none, &s->line));
	return job != 0 ? scene_job(s)->number : 0;
}

const struct pvr_user_job *
scene_job(const struct scene *s)
{
	return &s->gpu.fake->job[(s->gpu.fake->jobs - 1) % PVR_FAKE_JOBS];
}

/* -- registers -- */

int
scene_register(const struct pvr_program *program, enum pvr_shared_kind kind, uint32_t index)
{
	for (unsigned i = 0; i < program->n_shared; i++) {
		if (program->shared[i].kind == kind && program->shared[i].index == index) {
			return (int)program->shared[i].at;
		}
	}
	return -1;
}

uint64_t
scene_address(const struct registers *r, int at)
{
	CHECK(at >= 0 && (uint32_t)at + 1 < r->n && r->there[at] && r->there[at + 1]);
	return (uint64_t)r->word[at + 1] << 32 | r->word[at];
}

/* -- the start of a tile -- */

void
scene_start_registers(const struct pvr_user_background *b, struct registers *r)
{
	memset(r, 0, sizeof(*r));
	r->n = b->shared_registers;
	walk_loads(r, b->shared_code, b->shared_data, b->shared_data_words);
}

const struct pvr_program *
scene_start_program(struct scene *s, enum pvr_begins begins, uint8_t at, unsigned target, uint8_t samples_log2)
{
	struct pvr_start_state state;
	const struct pvr_shader *shader;
	const unsigned made = s->gpu.device->starts.made;

	memset(&state, 0, sizeof(state));
	state.samples_log2 = samples_log2;
	state.target[target].format = PIPE_FORMAT_B8G8R8A8_UNORM;
	state.target[target].begins = begins;
	state.target[target].at = at;
	shader = pvr_starts_find(s->gpu.device, &state);
	CHECK(shader != NULL);
	test_check(s->gpu.device->starts.made == made, "a shader for the start of a tile, made once", made);
	return shader->program;
}

bool
scene_state_is(const struct registers *r, const struct pvr_program *program, const struct pvr_image *image)
{
	uint32_t want[PVR_IMAGE_WORDS];
	const int at = scene_register(program, PVR_SHARED_TEXTURE, 0);

	return at >= 0 && pvr_image_state(image, want) &&
	    memcmp(memory_in(PVR_ROOM_STATES, r->word[at] << 4, PVR_IMAGE_WORDS), want, sizeof(want)) == 0;
}
