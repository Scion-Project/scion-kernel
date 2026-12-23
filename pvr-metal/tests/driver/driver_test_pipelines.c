/* SPDX-License-Identifier: MIT-0 */
/* Pipelines and kernels made from Apple's kind of shader (driver/compile, driver/pipeline), and shaders kept on the disk. */
#include "driver_test.h"

#include "mm_log.h"
#include "pvr_compile.h"
#include "pvr_pipeline_object.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define TEST_FUNCTIONS  2u      /* a vertex function and a fragment function */

struct test_pair {
	struct mm_air_function *function[TEST_FUNCTIONS];
	struct mm_air_library *library[TEST_FUNCTIONS];
};

static struct test_pair
test_pair(const char *vertex, const char *fragment)
{
	struct test_pair p;

	p.function[0] = test_function(vertex, &p.library[0]);
	p.function[1] = test_function(fragment, &p.library[1]);
	return p;
}

static void
test_pair_end(struct test_pair *p)
{
	for (unsigned i = 0; i < TEST_FUNCTIONS; i++) {
		mm_air_function_destroy(p->function[i]);
		mm_air_library_destroy(p->library[i]);
	}
}

/* a position and a place in a texture for each vertex, 16 bytes in vertex buffer 0; BGRA8 */
static struct mm_pipeline_desc
test_desc(const struct test_pair *p)
{
	return (struct mm_pipeline_desc){ .vs_air = p->function[0], .fs_air = p->function[1], .color_formats = { 80 }, .attribute_count = 2,
		.attributes = { { 29, 0, 0 }, { 29, 8, 0 } }, .buffer_stride = { 16 } };
}

/* the shader's words are where the core is told to look, and its tables too */
static void
test_placed(struct test_gpu *t, const struct pvr_shader *shader, const struct pvr_compiled *again, const char *what)
{
	const struct pvr_program *program = &again->program;
	const size_t bytes = program->count * sizeof(uint32_t);
	const void *words = pvr_fake_at(t->fake, PVR_HEAP_USC_BASE + shader->code, bytes);
	const void *tables = pvr_fake_at(t->fake, shader->tables, program->table_bytes);

	test_check(program->count > 0 && words != NULL && memcmp(words, program->words, bytes) == 0, what, shader->code);
	test_check(program->table_bytes == 0 || (tables != NULL && memcmp(tables, program->tables, program->table_bytes) == 0), "a shader's tables", 0);
	test_check(shader->program->words == NULL && shader->program->tables == NULL, "words kept that nobody needs", 0);
}

static bool
test_loads(const struct pvr_program *program, enum pvr_shared_kind kind, uint32_t index)
{
	for (unsigned i = 0; i < program->n_shared; i++) {
		if (program->shared[i].kind == kind && program->shared[i].index == index) {
			return true;
		}
	}
	return false;
}

/* the same function compiled by itself */
static void
test_fragment_placed(struct test_gpu *t, const struct mm_pipeline *p, const struct test_pair *pair, enum pipe_format format)
{
	const struct pvr_source source = { .function = pair->function[1] };
	const nir_lower_blend_channel over = { PIPE_BLEND_ADD, PIPE_BLENDFACTOR_ONE, PIPE_BLENDFACTOR_ZERO };
	struct pvr_fragment_state state;
	struct pvr_compiled again;

	memset(&state, 0, sizeof(state));
	state.target[0].blend.format = format;
	state.target[0].blend.rgb = state.target[0].blend.alpha = over;
	state.target[0].blend.colormask = 0xf;
	if (!pvr_compile_fragment(t->device, &source, pair->function[0], &state, &again)) {
		test_check(false, "a fragment shader by itself", 0);
		return;
	}
	test_placed(t, &p->fragment_shader, &again, "a fragment shader where its pipeline has it");
	pvr_program_end(&again.program);
}

static void
test_drawing(struct test_gpu *t)
{
	struct test_pair pair = test_pair("mm_tint_vs", "mm_tint_fs");
	struct mm_pipeline_desc desc = test_desc(&pair);
	struct mm_pipeline *p = mm_pipeline_new(t->device, &desc), *other;
	uint32_t textures, samplers;

	if (p == NULL) {
		test_check(false, "a pipeline", 0);
		test_pair_end(&pair);
		return;
	}
	test_fragment_placed(t, p, &pair, PIPE_FORMAT_B8G8R8A8_UNORM);
	mm_pipeline_counts(p, &textures, &samplers);
	test_check(textures == 1 && samplers == 1, "what the fragment shader samples", textures);
	mm_pipeline_vs_counts(p, &textures, &samplers);
	test_check(textures == 0 && samplers == 0, "what the vertex shader samples", textures);
	/* the function has a buffer 1 of its own; Metal's slot 0 is not its buffer 0 either */
	test_check(p->slots == 1 && p->slot_at[0] == 30, "where vertices are read from", p->slot_at[0]);
	test_check(test_loads(&p->vertex.program, PVR_SHARED_CONSTANTS, 30) || test_loads(&p->vertex.program, PVR_SHARED_BUFFER, 30), "vertices are read", 0);
	test_check(p->formats[0] == 80 && p->formats[1] == 0 && p->depth_format == 0, "what it is drawn to", p->formats[0]);

	desc.attributes[1].buffer = 1;
	desc.buffer_stride[1] = 8;
	other = mm_pipeline_new(t->device, &desc);
	test_check(other != NULL && other->slots == 2 && other->slot_at[0] == 30 && other->slot_at[1] == 29 &&
	    test_loads(&other->vertex.program, PVR_SHARED_CONSTANTS, 29), "two vertex buffers", 0);
	mm_pipeline_destroy(other);
	desc = test_desc(&pair);
	desc.blend[0] = (struct mm_blend_state){ .set = true, .blends = true, .color_mask = 0xf, .source = { 1, 1 }, .destination = { 5, 5 } };
	other = mm_pipeline_new(t->device, &desc);
	test_check(other != NULL && other->fragment.program.fragment.through && !p->fragment.program.fragment.through, "one that blends", 0);
	mm_pipeline_destroy(other);
	mm_pipeline_destroy(p);
	test_pair_end(&pair);
}

static void
test_targets(struct test_gpu *t)
{
	struct test_pair pair = test_pair("mm_tri_vs", "mm_mrt_fs");
	struct mm_pipeline_desc desc = test_desc(&pair);
	struct mm_pipeline *p;

	desc.color_formats[0] = 0;
	desc.color_formats[1] = 115;
	p = mm_pipeline_new(t->device, &desc);
	test_check(p != NULL && p->fragment.program.fragment.targets == 2, "only the second target", p != NULL ? p->fragment.program.fragment.targets : 0);
	mm_pipeline_destroy(p);
	for (unsigned i = 0; i < 4; i++) {
		desc.color_formats[i] = 125;
	}
	test_check(mm_pipeline_new(t->device, &desc) == NULL && strstr(mm_last_error(), "more than a pixel") != NULL, "more than a pixel can have", 0);
	desc = test_desc(&pair);
	desc.sample_count = 4;
	test_check(mm_pipeline_new(t->device, &desc) == NULL && strstr(mm_last_error(), "sample") != NULL, "more than one sample", 0);
	desc = test_desc(&pair);
	desc.vs_air = pair.function[1];
	test_check(mm_pipeline_new(t->device, &desc) == NULL && strstr(mm_last_error(), "no vertex function") != NULL, "a fragment function for a vertex function", 0);
	desc = test_desc(&pair);
	desc.attributes[1].format = 1000;
	test_check(mm_pipeline_new(t->device, &desc) == NULL, "an attribute of no format", 0);
	test_pair_end(&pair);
}

static void
test_kernel(struct test_gpu *t, const char *name, struct mm_kernel_props want)
{
	struct mm_air_library *library;
	struct mm_air_function *function = test_function(name, &library);
	struct mm_kernel *k = mm_kernel_new(t->device, function);
	struct mm_kernel_props got;
	struct pvr_compiled again;

	if (k == NULL || !pvr_compile_kernel(t->device, function, &again)) {
		test_check(false, name, 0);
	} else {
		mm_kernel_get_props(k, &got);
		test_check(got.device_buffers == want.device_buffers && got.constant_buffers == want.constant_buffers, "a kernel's buffers", got.device_buffers);
		test_check(got.textures == want.textures && got.samplers == want.samplers && got.images == want.images, "a kernel's textures", got.textures);
		test_check(got.threadgroup_arg == want.threadgroup_arg && got.work_registers > 0, "a kernel's threadgroup memory", 0);
		test_placed(t, &k->shader, &again, "a kernel where its pipeline has it");
		pvr_program_end(&again.program);
	}
	mm_kernel_destroy(k);
	mm_air_function_destroy(function);
	mm_air_library_destroy(library);
}

static void
test_kernels(struct test_gpu *t)
{
	test_kernel(t, "mm_tg_cs", (struct mm_kernel_props){ .device_buffers = 5, .constant_buffers = 2, .threadgroup_arg = true });
	test_kernel(t, "mm_sample_cs", (struct mm_kernel_props){ .device_buffers = 1, .textures = 1, .samplers = 1 });
	test_kernel(t, "mm_texw_cs", (struct mm_kernel_props){ .constant_buffers = 1, .textures = 1, .images = 1 });
}

/* -- several threads -- */

struct test_thread {
	pthread_t thread;
	struct test_gpu *t;
	const struct test_pair *pair;
	unsigned made;
};

static void *
test_make_some(void *context)
{
	struct test_thread *is = context;

	for (unsigned i = 0; i < 6; i++) {
		struct mm_pipeline_desc desc = test_desc(is->pair);
		struct mm_pipeline *p;

		desc.color_formats[0] = i % 2 != 0 ? 80 : 115;
		if ((p = mm_pipeline_new(is->t->device, &desc)) != NULL) {
			is->made++;
		}
		mm_pipeline_destroy(p);
	}
	return NULL;
}

static void
test_threads(struct test_gpu *t)
{
	struct test_pair pair = test_pair("mm_tri_vs", "mm_tri_fs");
	struct test_thread thread[4];

	for (unsigned i = 0; i < 4; i++) {
		thread[i] = (struct test_thread){ .t = t, .pair = &pair };
		pthread_create(&thread[i].thread, NULL, test_make_some, &thread[i]);
	}
	for (unsigned i = 0; i < 4; i++) {
		pthread_join(thread[i].thread, NULL);
		test_check(thread[i].made == 6, "pipelines of a thread", thread[i].made);
	}
	test_pair_end(&pair);
}

/* -- kept on the disk -- */

struct test_counts {
	unsigned compiles, hits, stores;
};

static struct test_counts
test_counts(struct test_gpu *t)
{
	struct test_counts c;

	mm_device_shader_stats(t->device, &c.compiles, &c.hits, &c.stores);
	return c;
}

static bool
test_same_shaders(struct test_gpu *a, const struct mm_pipeline *p, struct test_gpu *b, const struct mm_pipeline *q)
{
	const struct pvr_shader *of[2][2] = { { &p->vertex_shader, &q->vertex_shader }, { &p->fragment_shader, &q->fragment_shader } };
	bool same = memcmp(&p->vertex.facts, &q->vertex.facts, sizeof(p->vertex.facts)) == 0;

	for (unsigned i = 0; i < 2; i++) {
		const struct pvr_program *x = of[i][0]->program, *y = of[i][1]->program;
		const void *u = pvr_fake_at(a->fake, PVR_HEAP_USC_BASE + of[i][0]->code, x->count * 4);
		const void *v = pvr_fake_at(b->fake, PVR_HEAP_USC_BASE + of[i][1]->code, y->count * 4);

		same = same && x->count == y->count && x->n_shared == y->n_shared && x->temps == y->temps && u != NULL && v != NULL &&
		    memcmp(u, v, x->count * 4) == 0 && memcmp(x->shared, y->shared, x->n_shared * sizeof(x->shared[0])) == 0 &&
		    memcmp(&x->vertex, &y->vertex, sizeof(x->vertex)) == 0 && memcmp(&x->fragment, &y->fragment, sizeof(x->fragment)) == 0;
	}
	return same;
}

static void
test_kept(const char *cache)
{
	struct test_gpu first = test_open(), second = test_open();
	struct test_pair pair = test_pair("mm_tint_vs", "mm_tint_fs");
	struct mm_pipeline_desc desc = test_desc(&pair);
	struct mm_pipeline *p, *q;
	struct test_counts c;

	mm_device_set_cache(first.device, cache);
	mm_device_set_cache(second.device, cache);
	mm_set_cache_only(true);
	test_check(mm_pipeline_new(first.device, &desc) == NULL && mm_cache_only_missed(), "only what is kept, and nothing is", 0);
	mm_set_cache_only(false);
	p = mm_pipeline_new(first.device, &desc);
	c = test_counts(&first);
	test_check(c.compiles == 2 && c.stores == 2 && c.hits == 0, "two shaders kept", c.stores);
	mm_set_cache_only(true);
	q = mm_pipeline_new(second.device, &desc);
	test_check(!mm_cache_only_missed(), "only what is kept", 0);
	mm_set_cache_only(false);
	c = test_counts(&second);
	test_check(c.compiles == 0 && c.hits == 2, "two shaders found", c.hits);
	test_check(p != NULL && q != NULL && test_same_shaders(&first, p, &second, q), "shaders found are the shaders kept", 0);
	mm_pipeline_destroy(q);

	/* what a shader was made for is part of its name */
	desc.color_formats[0] = 81;
	mm_pipeline_destroy(mm_pipeline_new(second.device, &desc));
	c = test_counts(&second);
	test_check(c.compiles == 1 && c.hits == 3, "another format: another fragment shader, the same vertex shader", c.compiles);
	desc.buffer_stride[0] = 32;
	mm_pipeline_destroy(mm_pipeline_new(second.device, &desc));
	c = test_counts(&second);
	test_check(c.compiles == 2 && c.hits == 4, "vertices further apart: another vertex shader", c.compiles);
	mm_pipeline_destroy(p);
	test_pair_end(&pair);
	test_close(&first);
	test_close(&second);
}

void
test_pipelines(const char *cache)
{
	struct test_gpu t = test_open();

	test_drawing(&t);
	test_targets(&t);
	test_kernels(&t);
	test_threads(&t);
	test_close(&t);
	test_kept(cache);
}
