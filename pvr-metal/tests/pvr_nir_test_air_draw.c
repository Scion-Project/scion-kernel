/* SPDX-License-Identifier: MIT-0 */
/* Vertex and fragment functions in AIR, all the way: mali-metal/shaders/<name>.ll says what each does. */
#include "pvr_nir_test_draw.h"
#include "pvr_nir_test_textures.h"

#define VERTICES        12u
#define INSTANCES       3u
#define WIDTH           16u
#define HEIGHT          8u
#define PIXELS          (WIDTH * HEIGHT)
#define STRIDE          24u     /* of a vertex: a place, two numbers nobody looks at, uv */

static struct run run;
static uint32_t results[VERTICES * INSTANCES * PVR_SIM_RESULTS];
static struct test_triangle triangle;
static uint32_t storage[PIXELS * 8u];
static struct pvr_fragment_state targets;
static struct run_area area;

/* -- vertices -- */

static const float *
air_vertex(unsigned i)
{
	return (const float *)(run.buffer[0] + i % VERTICES * STRIDE);
}

/* `uv`: which attribute that is */
static bool
air_vertices(nir_builder *b, unsigned uv)
{
	const uint32_t draw[4] = { 0, VERTICES, 0, INSTANCES };
	struct pvr_vertex_state state = { 0 };

	for (unsigned i = 0; i < sizeof(run.buffer[0]) / 4u; i++) {
		((float *)run.buffer[0])[i] = test_float(0.0f, 1.0f);
	}
	state.attribute[0] = (struct pvr_attribute){ .format = PIPE_FORMAT_R32G32_FLOAT, .stride = STRIDE };
	state.attribute[uv] = (struct pvr_attribute){ .format = PIPE_FORMAT_R32G32_FLOAT, .stride = STRIDE, .offset = 16 };
	return test_vertices(b, &state, &run, draw, results);
}

/* the words of vertex i that are not its position, those of `slot` */
static const uint32_t *
air_result(unsigned i, unsigned slot)
{
	for (unsigned k = 0; k < run.program.vertex.n_outputs; k++) {
		if (run.program.vertex.output[k].slot == slot) {
			return results + i * run.program.vertex.words + run.program.vertex.output[k].at;
		}
	}
	return results + i * run.program.vertex.words + PVR_POSITION_WORDS;     /* the first behind it */
}

static void
air_vertex_check(float x, float y, unsigned behind)
{
	for (unsigned i = 0; i < VERTICES * INSTANCES; i++) {
		const float *v = air_vertex(i);
		const uint32_t *pos = air_result(i, VARYING_SLOT_POS), *uv = pos + behind;
		const double want[4] = { (double)(v[0] + x), (double)(v[1] + y), 0.0, 1.0 };

		for (unsigned k = 0; k < 4; k++) {
			test_near(pos[k], want[k], 1e-6, "air: a position");
		}
		test_near(uv[0], (double)v[4], 0, "air: u");
		test_near(uv[1], (double)v[5], 0, "air: v");
	}
}

/* mm_tri_vs: a place and uv */
static void
air_tri(nir_builder *b)
{
	if (air_vertices(b, 1)) {
		air_vertex_check(0.0f, 0.0f, 4);
	}
}

/* mm_tint_vs, mm_hole_vs and with uv at attribute 2 mm_ahole_vs: moved by a constant */
static void
air_moved(nir_builder *b)
{
	bool hole = strstr(b->shader->info.name, "ahole") != NULL;

	((float *)run.buffer[1])[0] = 0.25f;
	((float *)run.buffer[1])[1] = -3.0f;
	if (air_vertices(b, hole ? 2 : 1)) {
		air_vertex_check(0.25f, -3.0f, run.program.vertex.words - 2u);
	}
}

/* mm_ptint_vs: by the second one of a row */
static void
air_moved_second(nir_builder *b)
{
	((float *)run.buffer[1])[2] = 0.5f;
	((float *)run.buffer[1])[3] = 7.0f;
	if (air_vertices(b, 1)) {
		air_vertex_check(0.5f, 7.0f, 4);
	}
}

/* mm_psiz_vs: a point's size */
static void
air_point(nir_builder *b)
{
	if (!air_vertices(b, 1)) {
		return;
	}
	air_vertex_check(0.0f, 0.0f, 4);
	for (unsigned i = 0; i < VERTICES * INSTANCES; i++) {
		test_near(air_result(i, VARYING_SLOT_PSIZ)[0], 8.0, 0, "air: a point's size");
	}
}

/* mm_clip_vs: two clip distances, x and y of the position */
static void
air_clip(nir_builder *b)
{
	if (!air_vertices(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < VERTICES * INSTANCES; i++) {
		const uint32_t *pos = air_result(i, VARYING_SLOT_POS), *clip = air_result(i, VARYING_SLOT_CLIP_DIST0);

		test_check(clip[0] == pos[0] && clip[1] == pos[1], "air: clip distances", clip[0], pos[0]);
	}
}

/* mm_vid_vs: a table by the vertex's number, a colour by the instance's */
static void
air_numbers(nir_builder *b)
{
	static const float table[4][4] = { { -1, -1, 0, 1 }, { 2, -2, 0, 2 }, { -0.5f, 0.5f, 0, 0.5f }, { 4, 4, 0, 4 } };

	if (!air_vertices(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < VERTICES * INSTANCES; i++) {
		const uint32_t *pos = air_result(i, VARYING_SLOT_POS);

		for (unsigned k = 0; k < 4; k++) {
			test_near(pos[k], (double)table[i % VERTICES % 4u][k], 0, "air: a table's position");
		}
		test_near(pos[4], i / VERTICES, 0, "air: the instance as a colour");
		test_near(pos[7], 1.0, 0, "air: alpha");
	}
}

/* mm_devbuf_vs: positions out of a buffer the shader reads itself */
static void
air_buffer(nir_builder *b)
{
	for (unsigned i = 0; i < 4 * VERTICES; i++) {
		((float *)run.buffer[2])[i] = test_float(-1.0f, 1.0f);
	}
	((float *)run.buffer[1])[2] = 0.75f;
	if (!air_vertices(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < VERTICES * INSTANCES; i++) {
		const uint32_t *pos = air_result(i, VARYING_SLOT_POS);

		test_near(pos[1], (double)((const float *)run.buffer[2])[4 * (i % VERTICES) + 1], 0, "air: a position out of a buffer");
		test_near(pos[6], 0.75, 0, "air: a constant as a colour");
	}
}

/* -- textures of both: a number for each texel, and no filter -- */

static void
air_image(unsigned n, enum glsl_sampler_dim dim)
{
	test_image(&run, n, dim, false, PVR_PIXEL_RGBA32_FLOAT, 1);
	for (unsigned i = 0; i < 2; i++) {
		run.sampler[i] = test_sampler(false);
	}
	for (unsigned i = 0; i < RUN_TEXELS; i += 4) {
		*(uint32_t *)(run.texels[n] + i) = fui(test_float(0.0f, 1.0f));
	}
}

/* false: too close to the next one to say */
static bool
air_texel(unsigned n, double u, double v, uint32_t z, const float **texel)
{
	double x = u * run.image[n].width, y = v * run.image[n].height;

	*texel = (const float *)test_texel(&run, n, 0, (uint32_t)x, (uint32_t)y, z, 0);
	return fabs(x - round(x)) > 1e-3 && fabs(y - round(y)) > 1e-3;
}

/* mm_vtex_vs: uv is what a texture has there */
static void
air_vertex_texture(nir_builder *b)
{
	const float *texel;

	air_image(0, GLSL_SAMPLER_DIM_2D);
	if (!air_vertices(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < VERTICES * INSTANCES; i++) {
		const float *v = air_vertex(i);

		if (air_texel(0, (double)v[4], (double)v[5], 0, &texel)) {
			test_near(air_result(i, VARYING_SLOT_POS)[4], (double)texel[0], 0, "air: a texture for a vertex");
			test_near(air_result(i, VARYING_SLOT_POS)[5], (double)texel[1], 0, "air: a texture for a vertex");
		}
	}
}

/* -- fragments: uv, or with four parts c, is the first of what vertices give -- */

static bool
air_fragments(nir_builder *b, unsigned n)
{
	memset(&targets, 0, sizeof(targets));
	area = (struct run_area){ .width = WIDTH, .height = HEIGHT, .pixel = storage };
	for (unsigned i = 0; i < n; i++) {
		area.pixel_words = test_target(&targets, i, PIPE_FORMAT_R32G32B32A32_FLOAT);
	}
	test_triangle(&triangle);
	for (unsigned i = 0; i < 12; i++) {
		triangle.value[VARYING_SLOT_VAR0][i / 3][i % 3] = test_float(0.0f, 1.0f);
	}
	return test_fragments(b, &targets, &run, &triangle, &area);
}

static double
air_input(unsigned i, unsigned part)
{
	return test_smooth(&triangle, triangle.value[VARYING_SLOT_VAR0][part], i % WIDTH, i / WIDTH);
}

static void
air_color_check(unsigned i, unsigned rt, const double want[4])
{
	for (unsigned k = 0; k < 4; k++) {
		test_near(storage[i * area.pixel_words + 4u * rt + k], want[k], fabs(want[k]) * 1e-5 + 1e-6, "air: a colour");
	}
}

/* mm_tri_fs, mm_tint_fs, mm_ptint_fs: a texture, times a colour of a buffer */
static void
air_texture(nir_builder *b)
{
	unsigned at = strstr(b->shader->info.name, "ptint") != NULL ? 8 : 0;
	bool tint = strstr(b->shader->info.name, "tint") != NULL;
	const float *texel;

	air_image(0, GLSL_SAMPLER_DIM_2D);
	for (unsigned k = 0; k < 12; k++) {
		((float *)run.buffer[0])[k] = (float)k + 1.5f;
	}
	if (!air_fragments(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		double want[4];

		if (air_texel(0, air_input(i, 0), air_input(i, 1), 0, &texel)) {
			for (unsigned k = 0; k < 4; k++) {
				want[k] = (double)texel[k] * (tint ? (double)(at + k) + 1.5 : 1.0);
			}
			air_color_check(i, 0, want);
		}
	}
}

/* mm_ctex_fs: two textures, one with a sampler the shader brings along: the driver has made it the second */
static void
air_two_textures(nir_builder *b)
{
	const float *one, *two;

	air_image(0, GLSL_SAMPLER_DIM_2D);
	air_image(1, GLSL_SAMPLER_DIM_2D);
	if (!air_fragments(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		if (air_texel(0, air_input(i, 0), air_input(i, 1), 0, &one) && air_texel(1, air_input(i, 0), air_input(i, 1), 0, &two)) {
			air_color_check(i, 0, (const double[4]){ (double)(one[0] + two[0]), (double)(one[1] + two[1]), (double)(one[2] + two[2]), (double)(one[3] + two[3]) });
		}
	}
}

/* mm_tex3d_fs: a texture with a depth, in its middle */
static void
air_deep_texture(nir_builder *b)
{
	const float *t;

	air_image(1, GLSL_SAMPLER_DIM_3D);
	if (!air_fragments(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		if (air_texel(1, air_input(i, 0), air_input(i, 1), 4, &t)) {
			air_color_check(i, 0, (const double[4]){ (double)t[0], (double)t[1], (double)t[2], (double)t[3] });
		}
	}
}

/* mm_txs_fs: a texture times the sides of another */
static void
air_sizes(nir_builder *b)
{
	const float *t;

	air_image(0, GLSL_SAMPLER_DIM_2D);
	test_image(&run, 1, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_RGBA8_UNORM, 4);
	if (!air_fragments(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		if (air_texel(0, air_input(i, 0), air_input(i, 1), 0, &t)) {
			air_color_check(i, 0, (const double[4]){ (double)t[0] * 32, (double)t[1] * 16, (double)t[2] * 4, (double)t[3] * 8 });
		}
	}
}

/* mm_sm_fs and mm_np_fs: a colour as it comes, over w or not */
static void
air_plain(nir_builder *b)
{
	bool linear = strstr(b->shader->info.name, "np_fs") != NULL;

	if (!air_fragments(b, 1)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		double want[4];

		for (unsigned k = 0; k < 4; k++) {
			want[k] = linear ? test_linear(triangle.value[VARYING_SLOT_VAR0][k], i % WIDTH + 0.5, i / WIDTH + 0.5) : air_input(i, k);
		}
		air_color_check(i, 0, want);
	}
}

/* mm_mrt_fs: two targets */
static void
air_two_targets(nir_builder *b)
{
	if (!air_fragments(b, 2)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		double u = air_input(i, 0), v = air_input(i, 1);

		air_color_check(i, 0, (const double[4]){ u, v, 0.25, 1.0 });
		air_color_check(i, 1, (const double[4]){ 0.25, v, u, 0.5 });
	}
}

/* mm_fetch_fs: what the second target has there */
static void
air_fetch(nir_builder *b)
{
	const double m[4] = { 0.5, 0.25, 0.125, 2.0 };

	for (unsigned i = 0; i < ARRAY_SIZE(storage); i++) {
		storage[i] = fui((float)m[i % 4u]);
	}
	if (!air_fragments(b, 2)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		air_color_check(i, 0, (const double[4]){ air_input(i, 0) * 2 + 0.5, air_input(i, 1) * 2 + 0.25, 0.125, 4.0 });
		air_color_check(i, 1, m);
	}
}

/* mm_devbuf_fs: a colour times the second of a buffer, and a 1 stored into another */
static void
air_stores(nir_builder *b)
{
	for (unsigned k = 0; k < 4; k++) {
		((float *)run.buffer[0])[4 + k] = (float)k - 0.5f;
	}
	if (!air_fragments(b, 1)) {
		return;
	}
	test_check(run.program.fragment.stores, "air: that it stores", 0, 1);
	test_check(((const uint32_t *)run.buffer[3])[0] == 1, "air: a store", ((const uint32_t *)run.buffer[3])[0], 1);
	for (unsigned i = 0; i < PIXELS; i++) {
		air_color_check(i, 0, (const double[4]){ air_input(i, 0) * -0.5, air_input(i, 1) * 0.5, air_input(i, 2) * 1.5, air_input(i, 3) * 2.5 });
	}
}

bool
test_air_draw(const char *file, nir_builder *b)
{
	static const struct { const char *name; void (*test)(nir_builder *b); } functions[] = {
		{ "mm_tri_vs", air_tri }, { "mm_tint_vs", air_moved }, { "mm_ptint_vs", air_moved_second }, { "mm_hole_vs", air_moved },
		{ "mm_ahole_vs", air_moved }, { "mm_psiz_vs", air_point }, { "mm_clip_vs", air_clip }, { "mm_vid_vs", air_numbers },
		{ "mm_devbuf_vs", air_buffer }, { "mm_vtex_vs", air_vertex_texture },
		{ "mm_tri_fs", air_texture }, { "mm_tint_fs", air_texture }, { "mm_ptint_fs", air_texture }, { "mm_ctex_fs", air_two_textures },
		{ "mm_tex3d_fs", air_deep_texture }, { "mm_txs_fs", air_sizes }, { "mm_sm_fs", air_plain }, { "mm_np_fs", air_plain },
		{ "mm_mrt_fs", air_two_targets }, { "mm_fetch_fs", air_fetch }, { "mm_devbuf_fs", air_stores },
	};

	memset(&run, 0, sizeof(run));
	for (unsigned i = 0; i < ARRAY_SIZE(functions); i++) {
		if (strstr(file, functions[i].name) != NULL) {
			b->shader->info.name = functions[i].name;
			functions[i].test(b);
			return true;
		}
	}
	return false;
}
