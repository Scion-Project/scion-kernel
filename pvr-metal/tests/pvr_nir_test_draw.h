/* SPDX-License-Identifier: MIT-0 */
/* What the tests of vertex and fragment shaders share. */
#ifndef PVR_NIR_TEST_DRAW_H
#define PVR_NIR_TEST_DRAW_H

#include "pvr_nir_test.h"

/* -- shaders -- */

nir_builder test_stage(mesa_shader_stage stage, const char *name);
nir_variable *test_in(nir_builder *b, unsigned slot, const struct glsl_type *type, enum glsl_interp_mode interp);
nir_variable *test_out(nir_builder *b, unsigned slot, const struct glsl_type *type);
/* an output made and stored: floats, or with `type` numbers, of the width of the value */
void test_give(nir_builder *b, unsigned slot, nir_def *value, enum glsl_base_type type);

/* compiled and run; the shader is gone afterwards. run->program stays for the caller to look at, but for its words */
bool test_vertices(nir_builder *b, const struct pvr_vertex_state *state, struct run *run, const uint32_t first_count[4], uint32_t *results);
struct test_triangle;
bool test_fragments(nir_builder *b, const struct pvr_fragment_state *state, struct run *run, const struct test_triangle *triangle, struct run_area *area);

/* -- a triangle: corners at (0, 0), (TEST_SIDE, 0) and (0, TEST_SIDE) -- */

#define TEST_SIDE       64.0f

struct test_triangle {
	float w[3], z[3];
	float value[NUM_TOTAL_VARYING_SLOTS][4][3];     /* by its vertices. Flat: what the first one has, bit by bit */
	uint32_t number;
};

/* any triangle */
void test_triangle(struct test_triangle *t);
/* a value in the middle of pixel x, y, over w or not */
double test_smooth(const struct test_triangle *t, const float value[3], unsigned x, unsigned y);
double test_linear(const float value[3], double x, double y);

/* -- targets -- */

/* the next target, written over: its words lie behind the others'. How many there are so far */
unsigned test_target(struct pvr_fragment_state *state, unsigned rt, enum pipe_format format);
/* whether an image has a component, alpha being the fourth */
bool test_storage_has(enum pipe_format format, unsigned i);
/* a colour out of a pixel's storage and into it. What the image has no component for is 0, alpha 1 */
void test_storage_get(enum pipe_format format, const uint32_t *words, float color[4]);
void test_storage_put(enum pipe_format format, uint32_t *words, const float color[4]);

/* floats that may differ by `off` */
void test_near(uint32_t got, double want, double off, const char *what);
float test_float(float least, float most);

#endif /* PVR_NIR_TEST_DRAW_H */
