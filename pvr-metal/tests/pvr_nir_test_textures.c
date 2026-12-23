/* SPDX-License-Identifier: MIT-0 */
/*
 * Textures looked at. The images are slopes: what a texel has grows evenly with its middle's place, its layer and its
 * level, so what a filter has to give between them is known without filtering anything.
 */
#include "pvr_nir_test_textures.h"

#include <math.h>

#define ASKS            64u     /* instances, each with a place of its own */
#define ASK_WORDS       8u      /* u, v, w, layer, level, and three more */

static struct run run;

/* how much a component grows along u, v and w, and with a layer and a level */
static const float slopes[4][5] = { { 8, 1, 2, 16, 32 }, { 1, 8, -2, -16, 64 }, { -4, 2, 8, 4, -32 }, { 2, -4, 4, 8, 16 } };

static float
slope_at(unsigned part, const float at[3], float layer, float level)
{
	const float *s = slopes[part];

	return s[0] * at[0] + s[1] * at[1] + s[2] * at[2] + s[3] * layer + s[4] * level;
}

static unsigned
shape_axes(enum glsl_sampler_dim dim)
{
	return dim == GLSL_SAMPLER_DIM_1D || dim == GLSL_SAMPLER_DIM_BUF ? 1 : dim == GLSL_SAMPLER_DIM_2D ? 2 : 3;
}

uint8_t *
test_texel(struct run *r, unsigned n, uint32_t level, uint32_t x, uint32_t y, uint32_t z, uint32_t layer)
{
	const struct pvr_image *i = &r->image[n];
	struct pvr_layout l;

	if (!pvr_layout_make(&l, i->pixel, (struct pvr_size){ i->width, i->height, i->depth }, i->type == PVR_IMAGE_3D, i->levels)) {
		abort();
	}
	return r->texels[n] + layer * l.layer + pvr_layout_texel(&l, level, x, y, z);
}

uint8_t *
test_sample(struct run *r, unsigned n, uint32_t x, uint32_t y, uint32_t sample)
{
	const struct pvr_image *i = &r->image[n];
	struct pvr_layout l;

	if (i->samples_log2 == 0) {
		return test_texel(r, n, 0, x, y, 0, 0);
	}
	if (!pvr_layout_make(&l, i->pixel, (struct pvr_size){ i->width * 2u, i->height << (i->samples_log2 - 1u), 1 }, false, 1)) {
		abort();
	}
	return r->texels[n] + pvr_layout_texel(&l, 0, 2u * x + (sample & 1u), (y << (i->samples_log2 - 1u)) + (sample >> 1), 0);
}

void
test_image(struct run *r, unsigned n, enum glsl_sampler_dim dim, bool array, enum pvr_pixel pixel, uint32_t levels)
{
	static const enum pvr_image_type types[] = { [GLSL_SAMPLER_DIM_1D] = PVR_IMAGE_1D, [GLSL_SAMPLER_DIM_2D] = PVR_IMAGE_2D,
	    [GLSL_SAMPLER_DIM_3D] = PVR_IMAGE_3D, [GLSL_SAMPLER_DIM_CUBE] = PVR_IMAGE_CUBE };
	unsigned axes = shape_axes(dim);

	r->image[n] = (struct pvr_image){ .type = types[dim], .pixel = pixel, .array = array, .layers = array ? 3 : 1, .levels = levels,
	    .width = 32, .height = axes > 1 ? 16 : 1, .depth = axes > 2 ? 8 : 1, .level_count = levels, .swizzle = { 0, 1, 2, 3 },
	    .address = RUN_TEXEL_ADDRESS(n) };
	if (dim == GLSL_SAMPLER_DIM_CUBE) {
		r->image[n].width = r->image[n].height = 8;
		r->image[n].depth = 1;
	}
}

/* every texel of an image of floats, a component at a time */
static void
slope_fill(unsigned n)
{
	const struct pvr_image *i = &run.image[n];

	for (uint32_t layer = 0; layer < i->layers; layer++) {
		for (uint32_t level = 0; level < i->levels; level++) {
			uint32_t w = pvr_level_side(i->width, level), h = pvr_level_side(i->height, level), d = pvr_level_side(i->depth, level);

			for (uint32_t at = 0; at < w * h * d; at++) {
				uint32_t x = at % w, y = at / w % h, z = at / w / h;
				const float middle[3] = { ((float)x + 0.5f) / (float)w, ((float)y + 0.5f) / (float)h, ((float)z + 0.5f) / (float)d };
				float texel[4];

				for (unsigned k = 0; k < 4; k++) {
					texel[k] = slope_at(k, middle, (float)layer, (float)level);
				}
				memcpy(test_texel(&run, n, level, x, y, z, layer), texel, pvr_pixel_info(i->pixel)->bytes);
			}
		}
	}
}

struct pvr_sampler
test_sampler(bool linear)
{
	return (struct pvr_sampler){ .mag_linear = linear, .min_linear = linear, .mip_linear = linear, .anisotropy = 1, .most_level = 15.0f,
	    .address = { PVR_ADDRESS_CLAMP, PVR_ADDRESS_CLAMP, PVR_ADDRESS_CLAMP }, .compare = PVR_SAMPLER_LESS };
}

/* a number between two, by steps small enough that filters of a few bits would do */
static float
some(float least, float most)
{
	return least + (most - least) * (float)(test_random() % 1025u) / 1024.0f;
}

/* -- a shader with one look -- */

enum look_how { LOOK_PLAIN, LOOK_LEVEL, LOOK_LEVEL_ALL, LOOK_BIAS, LOOK_SLOPES };

struct look {
	enum glsl_sampler_dim dim;
	bool array;
	enum look_how how;
	bool least;             /* and a level it does not go below */
	bool offset;            /* 2, -3, 1 texels on */
	unsigned bits;          /* of the result, and with 16 of the level and what else there is */
	unsigned parts;         /* the shader looks at so many of the four */
};

static const int look_offset[3] = { 2, -3, 1 };

static nir_def *
look_word(nir_builder *b, unsigned first, unsigned words)
{
	nir_def *at = nir_iadd_imm(b, nir_imul_imm(b, nir_load_local_invocation_index(b), ASK_WORDS * 4u), first * 4u);

	return test_load(b, words, 32, 1, at);
}

void
test_tex_src(nir_tex_instr *tex, nir_tex_src_type type, nir_def *def)
{
	for (unsigned i = 0; i < tex->num_srcs; i++) {
		if (tex->src[i].src.ssa == NULL) {
			tex->src[i] = nir_tex_src_for_ssa(type, def);
			return;
		}
	}
	abort();
}

nir_tex_instr *
test_tex(nir_builder *b, nir_texop op, enum glsl_sampler_dim dim, bool array, nir_alu_type type, unsigned sources)
{
	nir_tex_instr *tex = nir_tex_instr_create(b->shader, sources);

	tex->op = op;
	tex->sampler_dim = dim;
	tex->is_array = array;
	tex->coord_components = shape_axes(dim) + array;
	tex->dest_type = type;
	return tex;
}

nir_def *
test_tex_put(nir_builder *b, nir_tex_instr *tex)
{
	nir_def_init(&tex->instr, &tex->def, nir_tex_instr_dest_size(tex), nir_alu_type_get_type_size(tex->dest_type));
	nir_builder_instr_insert(b, &tex->instr);
	return &tex->def;
}

static nir_def *
look_layered(nir_builder *b, nir_def *at, bool array)
{
	return array ? nir_pad_vector(b, nir_vec4(b, nir_channel(b, at, 0), at->num_components > 1 ? nir_channel(b, at, 1) : look_word(b, 3, 1),
	    at->num_components > 2 ? nir_channel(b, at, 2) : look_word(b, 3, 1), look_word(b, 3, 1)), 4) : at;
}

/* the level, with 1 and 2 behind it the slopes: one texel of that level to the right, half of one down */
static void
look_source(nir_builder *b, nir_tex_instr *tex, const struct look *l)
{
	unsigned axes = shape_axes(l->dim);
	nir_def *level = look_word(b, 4, 1), *right[3], *down[3];

	switch (l->how) {
	case LOOK_LEVEL: test_tex_src(tex, nir_tex_src_lod, nir_f2fN(b, level, l->bits)); break;
	case LOOK_LEVEL_ALL: test_tex_src(tex, nir_tex_src_lod, nir_imm_floatN_t(b, 1.5, l->bits)); break;
	case LOOK_BIAS: test_tex_src(tex, nir_tex_src_bias, nir_f2fN(b, level, l->bits)); break;
	case LOOK_SLOPES:
		for (unsigned i = 0; i < 3; i++) {
			right[i] = i == 0 ? look_word(b, 5, 1) : nir_imm_float(b, 0.0f);
			down[i] = i == 1 ? look_word(b, 6, 1) : nir_imm_float(b, 0.0f);
		}
		test_tex_src(tex, nir_tex_src_ddx, nir_vec(b, right, axes));
		test_tex_src(tex, nir_tex_src_ddy, nir_vec(b, down, axes));
		break;
	default: break;
	}
	if (l->least) {
		test_tex_src(tex, nir_tex_src_min_lod, look_word(b, 7, 1));
	}
	if (l->offset) {
		nir_def *offset[3];

		for (unsigned i = 0; i < 3; i++) {
			offset[i] = nir_imm_int(b, look_offset[i]);
		}
		test_tex_src(tex, nir_tex_src_offset, nir_vec(b, offset, axes));
	}
}

static float
look_level(const struct look *l, const float *ask, unsigned levels)
{
	float level = l->how == LOOK_PLAIN ? 0.0f : l->how == LOOK_LEVEL_ALL ? 1.5f : ask[4];

	level = l->least ? fmaxf(level, ask[7]) : level;
	return fminf(fmaxf(level, 0.0f), (float)(levels - 1u));
}

static void
look_ask(const struct look *l, float *ask)
{
	float edge = l->offset ? 0.5f : 0.25f;

	for (unsigned i = 0; i < 3; i++) {
		ask[i] = some(edge, 0.75f);
	}
	ask[3] = l->array ? (float)(test_random() % 3u) : 0.0f;
	ask[4] = l->how == LOOK_SLOPES ? some(0.0f, 2.5f) : some(-1.0f, 3.0f);
	ask[5] = exp2f(ask[4]) / 32.0f;
	ask[6] = exp2f(ask[4] - 1.0f) / 16.0f;
	ask[7] = some(0.0f, 2.0f);
}

static void
look_check(const struct look *l, unsigned levels)
{
	unsigned axes = shape_axes(l->dim);

	for (unsigned i = 0; i < ASKS; i++) {
		const float *ask = (const float *)run.buffer[1] + ASK_WORDS * i, *got = (const float *)run.buffer[0] + 4u * i;
		float at[3] = { 0.5f, 0.5f, 0.5f }, level = look_level(l, ask, levels);

		for (unsigned k = 0; k < axes; k++) {
			at[k] = ask[k] + (l->offset ? (float)look_offset[k] / (float)(32u >> k) : 0.0f);
		}
		for (unsigned k = 0; k < l->parts; k++) {
			float want = slope_at(k, at, ask[3], level);

			test_check(fabsf(got[k] - want) < (l->bits == 16 ? 0.15f : 0.002f), "a texture filtered", fui(got[k]), fui(want));
		}
	}
}

static void
look_test(const struct look *l)
{
	static const nir_texop ops[] = { nir_texop_tex, nir_texop_txl, nir_texop_txl, nir_texop_txb, nir_texop_txd };
	/* with an offset on the largest level only: three texels are too many for the others */
	unsigned levels = l->offset ? 1 : 3, axes = shape_axes(l->dim);
	nir_builder b = test_shader("a look", ASKS, 1, 1);
	nir_tex_instr *tex = test_tex(&b, ops[l->how], l->dim, l->array, nir_type_float | l->bits,
	    1u + (l->how == LOOK_SLOPES ? 2u : l->how != LOOK_PLAIN) + l->least + l->offset);
	nir_def *at = look_word(&b, 0, axes), *got;

	test_tex_src(tex, nir_tex_src_coord, nir_trim_vector(&b, look_layered(&b, at, l->array), axes + l->array));
	look_source(&b, tex, l);
	tex->texture_index = 2;
	tex->sampler_index = 1;
	got = nir_f2f32(&b, nir_trim_vector(&b, test_tex_put(&b, tex), l->parts));
	test_store(&b, got, 0, nir_imul_imm(&b, nir_load_local_invocation_index(&b), 16));
	test_image(&run, 2, l->dim, l->array, PVR_PIXEL_RGBA32_FLOAT, levels);
	run.sampler[1] = test_sampler(true);
	slope_fill(2);
	for (unsigned i = 0; i < ASKS; i++) {
		look_ask(l, (float *)run.buffer[1] + ASK_WORDS * i);
	}
	if (test_run(&b, &run)) {
		look_check(l, levels);
	}
}

static void
test_looks(void)
{
	static const enum glsl_sampler_dim dims[] = { GLSL_SAMPLER_DIM_1D, GLSL_SAMPLER_DIM_2D, GLSL_SAMPLER_DIM_3D };

	for (unsigned n = 0; n < ARRAY_SIZE(dims) * 2u * 5u * 4u; n++) {
		struct look l = { .dim = dims[n % 3], .array = n / 3 % 2 != 0, .how = (enum look_how)(n / 6 % 5), .least = n / 30 % 2 != 0,
		    .offset = n / 60 != 0, .bits = n % 7 == 3 ? 16 : 32, .parts = 1u + n % 4 };

		if (l.dim != GLSL_SAMPLER_DIM_3D || !l.array) {
			look_test(&l);
		}
	}
}

/* -- four texels at once, and comparisons -- */

static void
test_gather(unsigned part, bool array, bool offset, bool compares)
{
	nir_builder b = test_shader("four texels", ASKS, 1, 1);
	nir_tex_instr *tex = test_tex(&b, nir_texop_tg4, GLSL_SAMPLER_DIM_2D, array, nir_type_float32, 1u + offset + compares);

	test_tex_src(tex, nir_tex_src_coord, nir_trim_vector(&b, look_layered(&b, look_word(&b, 0, 2), array), 2u + array));
	if (compares) {
		test_tex_src(tex, nir_tex_src_comparator, look_word(&b, 4, 1));
		tex->is_shadow = true;
	}
	if (offset) {
		test_tex_src(tex, nir_tex_src_offset, nir_imm_ivec2(&b, look_offset[0], look_offset[1]));
	}
	tex->component = part;
	test_store(&b, test_tex_put(&b, tex), 0, nir_imul_imm(&b, nir_load_local_invocation_index(&b), 16));
	test_image(&run, 0, GLSL_SAMPLER_DIM_2D, array, compares ? PVR_PIXEL_DEPTH32_FLOAT : PVR_PIXEL_RGBA32_FLOAT, 1);
	run.sampler[0] = test_sampler(true);
	slope_fill(0);
	for (unsigned i = 0; i < ASKS; i++) {
		float *ask = (float *)run.buffer[1] + ASK_WORDS * i;

		look_ask(&(struct look){ .array = array, .offset = offset }, ask);
		ask[4] = slope_at(0, ask, ask[3], 0.0f);
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 4u * ASKS; i++) {
		static const uint8_t order[4][2] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
		const float *ask = (const float *)run.buffer[1] + ASK_WORDS * (i / 4), *got = (const float *)run.buffer[0] + i;
		int x = (int)floorf(ask[0] * 32.0f - 0.5f) + order[i % 4][0] + (offset ? look_offset[0] : 0);
		int y = (int)floorf(ask[1] * 16.0f - 0.5f) + order[i % 4][1] + (offset ? look_offset[1] : 0);
		float want;

		memcpy(&want, test_texel(&run, 0, 0, (uint32_t)x, (uint32_t)y, 0, (uint32_t)ask[3]) + 4u * part, 4);
		want = compares ? (ask[4] < want ? 1.0f : 0.0f) : want;
		test_check(*got == want, "one of four texels", fui(*got), fui(want));
	}
}

/* a depth against a number, at the nearest texel */
static void
test_compare(bool level)
{
	nir_builder b = test_shader("a comparison", ASKS, 1, 1);
	nir_tex_instr *tex = test_tex(&b, level ? nir_texop_txl : nir_texop_tex, GLSL_SAMPLER_DIM_2D, false, nir_type_float32, 2u + level);

	test_tex_src(tex, nir_tex_src_coord, look_word(&b, 0, 2));
	test_tex_src(tex, nir_tex_src_comparator, look_word(&b, 4, 1));
	if (level) {
		test_tex_src(tex, nir_tex_src_lod, look_word(&b, 5, 1));
	}
	tex->is_shadow = tex->is_new_style_shadow = true;
	test_store(&b, test_tex_put(&b, tex), 0, nir_imul_imm(&b, nir_load_local_invocation_index(&b), 4));
	test_image(&run, 0, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_DEPTH32_FLOAT, 3);
	run.sampler[0] = test_sampler(false);
	slope_fill(0);
	for (unsigned i = 0; i < ASKS; i++) {
		float *ask = (float *)run.buffer[1] + ASK_WORDS * i;

		look_ask(&(struct look){ .how = LOOK_LEVEL }, ask);
		ask[5] = level ? (float)(i % 3) : 0.0f;
		ask[4] = slope_at(0, ask, 0.0f, ask[5]);
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < ASKS; i++) {
		const float *ask = (const float *)run.buffer[1] + ASK_WORDS * i, got = ((const float *)run.buffer[0])[i];
		uint32_t at = (uint32_t)ask[5];
		float texel;

		memcpy(&texel, test_texel(&run, 0, at, (uint32_t)(ask[0] * (float)(32u >> at)), (uint32_t)(ask[1] * (float)(16u >> at)), 0, 0), 4);
		test_check(got == (ask[4] < texel ? 1.0f : 0.0f), "a comparison", fui(got), ask[4] < texel);
	}
}

/* -- cubes -- */

/* the side is the number of the axis that is longest, the ones below 0 behind the others. Of two as long it is the later one,
 * as in the simulator; what the core does there was not measured. */
static unsigned
cube_side(const float way[3])
{
	unsigned most = fabsf(way[1]) >= fabsf(way[0]) ? 1 : 0;

	most = fabsf(way[2]) >= fabsf(way[most]) ? 2 : most;
	return 2u * most + (way[most] < 0.0f);
}

/* every side and level of one number; `slopes`: a level worked out of how fast the way turns */
static void
test_cube(bool array, bool by_slopes)
{
	nir_builder b = test_shader("a cube", ASKS, 1, 1);
	nir_tex_instr *tex = test_tex(&b, by_slopes ? nir_texop_txd : nir_texop_txl, GLSL_SAMPLER_DIM_CUBE, array, nir_type_float32, by_slopes ? 3 : 2);

	test_tex_src(tex, nir_tex_src_coord, nir_trim_vector(&b, look_layered(&b, look_word(&b, 0, 3), array), 3u + array));
	if (by_slopes) {
		test_tex_src(tex, nir_tex_src_ddx, nir_imm_vec3(&b, 0.0f, 0.0f, 0.0f));
		test_tex_src(tex, nir_tex_src_ddy, nir_imm_vec3(&b, 0.0f, 0.0f, 0.0f));
	} else {
		test_tex_src(tex, nir_tex_src_lod, look_word(&b, 4, 1));
	}
	test_store(&b, nir_channel(&b, test_tex_put(&b, tex), 0), 0, nir_imul_imm(&b, nir_load_local_invocation_index(&b), 4));
	test_image(&run, 0, GLSL_SAMPLER_DIM_CUBE, array, PVR_PIXEL_R32_FLOAT, 3);
	run.sampler[0] = test_sampler(false);
	run.sampler[0].mip_linear = true;
	for (uint32_t side = 0; side < 6u * run.image[0].layers; side++) {
		for (uint32_t i = 0; i < 64u + 16u + 4u; i++) {
			uint32_t level = i < 64 ? 0 : i < 80 ? 1 : 2, at = i - (level == 0 ? 0 : level == 1 ? 64 : 80);

			memcpy(test_texel(&run, 0, level, at % (8u >> level), at / (8u >> level), 0, side), &(float){ (float)(100u * side + 10u * level) }, 4);
		}
	}
	for (unsigned i = 0; i < ASKS; i++) {
		float *ask = (float *)run.buffer[1] + ASK_WORDS * i;

		look_ask(&(struct look){ .array = array, .how = LOOK_LEVEL }, ask);
		for (unsigned k = 0; k < 3; k++) {
			ask[k] = some(-3.0f, 3.0f);
		}
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < ASKS; i++) {
		const float *ask = (const float *)run.buffer[1] + ASK_WORDS * i, got = ((const float *)run.buffer[0])[i];
		float level = by_slopes ? 0.0f : fminf(fmaxf(ask[4], 0.0f), 2.0f), want = 100.0f * (6.0f * ask[3] + (float)cube_side(ask)) + 10.0f * level;

		test_check(fabsf(got - want) < 0.01f, "a cube", fui(got), fui(want));
	}
}

/* -- texels by their number, and sizes -- */

static uint32_t
texel_name(uint32_t level, uint32_t x, uint32_t y, uint32_t z, uint32_t layer)
{
	return 1u + x + 100u * y + 10000u * z + 1000000u * layer + 10000000u * level;
}

static void
name_fill(unsigned n)
{
	const struct pvr_image *i = &run.image[n];

	for (uint32_t level = 0; level < i->levels; level++) {
		uint32_t w = pvr_level_side(i->width, level), h = pvr_level_side(i->height, level), d = pvr_level_side(i->depth, level);

		for (uint32_t at = 0; at < w * h * d * i->layers; at++) {
			uint32_t x = at % w, y = at / w % h, z = at / w / h % d, layer = at / w / h / d;

			memcpy(test_texel(&run, n, level, x, y, z, layer), &(uint32_t){ texel_name(level, x, y, z, layer) }, 4);
		}
	}
}

/* 32-bit coordinates, or 16-bit ones as a shader can have them too; the result of 16 bits is the lower half */
static void
test_fetch(enum glsl_sampler_dim dim, bool array, bool offset, unsigned bits)
{
	unsigned axes = shape_axes(dim);
	nir_builder b = test_shader("texels", ASKS, 1, 1);
	nir_tex_instr *tex = test_tex(&b, nir_texop_txf, dim, array, nir_type_uint | bits, 2u + offset);
	nir_def *step[3] = { nir_imm_int(&b, 2), nir_imm_int(&b, -3), nir_imm_int(&b, 1) }, *got;

	test_tex_src(tex, nir_tex_src_coord, nir_u2uN(&b, look_word(&b, 0, axes + array), bits));
	test_tex_src(tex, nir_tex_src_lod, look_word(&b, 4, 1));
	if (offset) {
		test_tex_src(tex, nir_tex_src_offset, nir_vec(&b, step, axes));
	}
	got = nir_u2u32(&b, nir_channel(&b, test_tex_put(&b, tex), 0));
	test_store(&b, got, 0, nir_imul_imm(&b, nir_load_local_invocation_index(&b), 4));
	test_image(&run, 0, dim, array, PVR_PIXEL_R32_UINT, 3);
	name_fill(0);
	for (unsigned i = 0; i < ASKS; i++) {
		uint32_t *ask = (uint32_t *)run.buffer[1] + ASK_WORDS * i, level = test_random() % 3u;
		const uint32_t side[3] = { 32u >> level, axes > 1 ? 16u >> level : 1u, axes > 2 ? 8u >> level : 1u };

		for (unsigned k = 0; k < axes; k++) {
			ask[k] = test_random() % side[k] - (offset ? (uint32_t)look_offset[k] : 0);
		}
		if (array) {
			ask[axes] = test_random() % 3u;
		}
		/* one a side too far now and then */
		ask[i % axes] += i % 8 == 7 ? 64u : 0;
		/* and levels there are none of: the last one */
		ask[4] = level == 2 && i % 4 == 1 ? 2u | i * 0x9e3779b9u : level;
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < ASKS; i++) {
		const uint32_t *ask = (const uint32_t *)run.buffer[1] + ASK_WORDS * i, got = ((const uint32_t *)run.buffer[0])[i];
		uint32_t at[3] = { 0 }, want;

		for (unsigned k = 0; k < axes; k++) {
			at[k] = ask[k] + (offset ? (uint32_t)look_offset[k] : 0);
		}
		want = i % 8 == 7 ? 0 : texel_name(ask[4] < 2 ? ask[4] : 2, at[0], at[1], at[2], array ? ask[axes] : 0);
		test_check(got == (bits == 16 ? want & 0xffffu : want), "a texel", got, want);
	}
}

/* how large, how many layers, levels and samples: of a texture and of an image */
static void
test_sizes(enum glsl_sampler_dim dim, bool array)
{
	unsigned parts = (dim == GLSL_SAMPLER_DIM_CUBE ? 2 : shape_axes(dim)) + array;
	nir_builder b = test_shader("sizes", 3, 1, 1);
	nir_def *level = nir_load_local_invocation_index(&b), *out = nir_imul_imm(&b, level, 64);
	nir_tex_instr *size = test_tex(&b, nir_texop_txs, dim, array, nir_type_uint32, 1), *levels = test_tex(&b, nir_texop_query_levels, dim, array, nir_type_uint32, 0);

	test_tex_src(size, nir_tex_src_lod, level);
	size->texture_index = levels->texture_index = 1;
	test_store(&b, nir_pad_vector_imm_int(&b, test_tex_put(&b, size), 77, 4), 0, out);
	test_store(&b, test_tex_put(&b, levels), 0, nir_iadd_imm(&b, out, 16));
	if (dim != GLSL_SAMPLER_DIM_CUBE) {
		test_store(&b, nir_pad_vector_imm_int(&b, nir_image_size(&b, parts, 32, nir_imm_int(&b, 1), nir_imm_int(&b, 0), .image_dim = dim,
		    .image_array = array), 78, 4), 0, nir_iadd_imm(&b, out, 32));
		test_store(&b, nir_image_samples(&b, 32, nir_imm_int(&b, 1), .image_dim = dim, .image_array = array), 0, nir_iadd_imm(&b, out, 48));
	}
	test_image(&run, 1, dim, array, PVR_PIXEL_RGBA8_UNORM, 4);
	run.image[1].first_level = 1;
	run.image[1].level_count = 2;
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 3; i++) {
		const uint32_t *got = (const uint32_t *)run.buffer[0] + 16u * i;
		const uint32_t full[3] = { run.image[1].width, run.image[1].height, run.image[1].depth };

		for (unsigned k = 0; k < 4; k++) {
			bool layer = array && k + 1u == parts;
			uint32_t want = k >= parts ? 77 : layer ? 3 : pvr_level_side(full[k], i + 1u);

			test_check(got[k] == want, "a size", got[k], want);
			want = k >= parts ? 78 : layer ? 3 : pvr_level_side(full[k], 1);
			test_check(dim == GLSL_SAMPLER_DIM_CUBE || got[8 + k] == want, "an image's size", got[8 + k], want);
		}
		test_check(got[4] == 2, "levels", got[4], 2);
		test_check(dim == GLSL_SAMPLER_DIM_CUBE || got[12] == 1, "samples", got[12], 1);
	}
}

void
test_textures(void)
{
	static const enum glsl_sampler_dim dims[] = { GLSL_SAMPLER_DIM_1D, GLSL_SAMPLER_DIM_2D, GLSL_SAMPLER_DIM_CUBE, GLSL_SAMPLER_DIM_3D };

	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	test_looks();
	for (unsigned n = 0; n < 16; n++) {
		test_gather(n % 4, n / 4 % 2 != 0, n / 8 != 0, false);
	}
	for (unsigned n = 0; n < 4; n++) {
		test_gather(0, n % 2 != 0, n / 2 != 0, true);
		test_cube(n % 2 != 0, n / 2 != 0);
	}
	test_compare(false);
	test_compare(true);
	for (unsigned n = 0; n < 7; n++) {
		enum glsl_sampler_dim dim = dims[n % 4];

		test_sizes(dim, n >= 4);
		if (dim != GLSL_SAMPLER_DIM_CUBE) {
			test_fetch(dim, n >= 4, false, 32);
			test_fetch(dim, n >= 4, true, 32);
			test_fetch(dim, n >= 4, false, 16);
		}
	}
}
