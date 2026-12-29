/* SPDX-License-Identifier: MIT-0 */
/* Images a shader writes: texels of every format against Mesa's own idea of them, atomics, and one shader that does both. */
#include "pvr_nir_test_textures.h"

#include "util/format/u_format.h"

#include <math.h>

#define SIDE            8u      /* of the group, and more than one texel of it beside the image */
#define ASKS            (SIDE * SIDE)

static struct run run;

/* -- formats -- */

const struct test_format test_formats[] = {
	{ PVR_PIXEL_A8_UNORM, PIPE_FORMAT_A8_UNORM }, { PVR_PIXEL_R8_UNORM, PIPE_FORMAT_R8_UNORM }, { PVR_PIXEL_R8_SNORM, PIPE_FORMAT_R8_SNORM },
	{ PVR_PIXEL_R8_SRGB, PIPE_FORMAT_R8_SRGB }, { PVR_PIXEL_RG8_SRGB, PIPE_FORMAT_R8G8_SRGB },
	{ PVR_PIXEL_R8_UINT, PIPE_FORMAT_R8_UINT }, { PVR_PIXEL_R8_SINT, PIPE_FORMAT_R8_SINT }, { PVR_PIXEL_R16_UNORM, PIPE_FORMAT_R16_UNORM },
	{ PVR_PIXEL_R16_SNORM, PIPE_FORMAT_R16_SNORM }, { PVR_PIXEL_R16_UINT, PIPE_FORMAT_R16_UINT }, { PVR_PIXEL_R16_SINT, PIPE_FORMAT_R16_SINT },
	{ PVR_PIXEL_R16_FLOAT, PIPE_FORMAT_R16_FLOAT }, { PVR_PIXEL_RG8_UNORM, PIPE_FORMAT_R8G8_UNORM }, { PVR_PIXEL_RG8_SNORM, PIPE_FORMAT_R8G8_SNORM },
	{ PVR_PIXEL_RG8_UINT, PIPE_FORMAT_R8G8_UINT }, { PVR_PIXEL_RG8_SINT, PIPE_FORMAT_R8G8_SINT }, { PVR_PIXEL_B5G6R5_UNORM, PIPE_FORMAT_B5G6R5_UNORM },
	{ PVR_PIXEL_B5G5R5A1_UNORM, PIPE_FORMAT_B5G5R5A1_UNORM }, { PVR_PIXEL_A1B5G5R5_UNORM, PIPE_FORMAT_A1B5G5R5_UNORM },
	{ PVR_PIXEL_A4B4G4R4_UNORM, PIPE_FORMAT_A4B4G4R4_UNORM },
	{ PVR_PIXEL_R32_UINT, PIPE_FORMAT_R32_UINT }, { PVR_PIXEL_R32_SINT, PIPE_FORMAT_R32_SINT }, { PVR_PIXEL_R32_FLOAT, PIPE_FORMAT_R32_FLOAT },
	{ PVR_PIXEL_RG16_UNORM, PIPE_FORMAT_R16G16_UNORM }, { PVR_PIXEL_RG16_SNORM, PIPE_FORMAT_R16G16_SNORM },
	{ PVR_PIXEL_RG16_UINT, PIPE_FORMAT_R16G16_UINT }, { PVR_PIXEL_RG16_SINT, PIPE_FORMAT_R16G16_SINT }, { PVR_PIXEL_RG16_FLOAT, PIPE_FORMAT_R16G16_FLOAT },
	{ PVR_PIXEL_RGBA8_UNORM, PIPE_FORMAT_R8G8B8A8_UNORM }, { PVR_PIXEL_RGBA8_SRGB, PIPE_FORMAT_R8G8B8A8_SRGB },
	{ PVR_PIXEL_RGBA8_SNORM, PIPE_FORMAT_R8G8B8A8_SNORM }, { PVR_PIXEL_RGBA8_UINT, PIPE_FORMAT_R8G8B8A8_UINT }, { PVR_PIXEL_RGBA8_SINT, PIPE_FORMAT_R8G8B8A8_SINT },
	{ PVR_PIXEL_BGRA8_UNORM, PIPE_FORMAT_B8G8R8A8_UNORM }, { PVR_PIXEL_BGRA8_SRGB, PIPE_FORMAT_B8G8R8A8_SRGB },
	{ PVR_PIXEL_RGB10A2_UNORM, PIPE_FORMAT_R10G10B10A2_UNORM }, { PVR_PIXEL_RGB10A2_UINT, PIPE_FORMAT_R10G10B10A2_UINT },
	{ PVR_PIXEL_BGR10A2_UNORM, PIPE_FORMAT_B10G10R10A2_UNORM }, { PVR_PIXEL_RG11B10_FLOAT, PIPE_FORMAT_R11G11B10_FLOAT },
	{ PVR_PIXEL_RG32_UINT, PIPE_FORMAT_R32G32_UINT }, { PVR_PIXEL_RG32_SINT, PIPE_FORMAT_R32G32_SINT }, { PVR_PIXEL_RG32_FLOAT, PIPE_FORMAT_R32G32_FLOAT },
	{ PVR_PIXEL_RGBA16_UNORM, PIPE_FORMAT_R16G16B16A16_UNORM }, { PVR_PIXEL_RGBA16_SNORM, PIPE_FORMAT_R16G16B16A16_SNORM },
	{ PVR_PIXEL_RGBA16_UINT, PIPE_FORMAT_R16G16B16A16_UINT }, { PVR_PIXEL_RGBA16_SINT, PIPE_FORMAT_R16G16B16A16_SINT },
	{ PVR_PIXEL_RGBA16_FLOAT, PIPE_FORMAT_R16G16B16A16_FLOAT }, { PVR_PIXEL_RGBA32_UINT, PIPE_FORMAT_R32G32B32A32_UINT },
	{ PVR_PIXEL_RGBA32_SINT, PIPE_FORMAT_R32G32B32A32_SINT }, { PVR_PIXEL_RGBA32_FLOAT, PIPE_FORMAT_R32G32B32A32_FLOAT },
};
const unsigned test_formats_n = ARRAY_SIZE(test_formats);

static nir_alu_type
format_type(enum pipe_format f)
{
	return util_format_is_pure_uint(f) ? nir_type_uint32 : util_format_is_pure_sint(f) ? nir_type_int32 : nir_type_float32;
}

static nir_def *
place(nir_builder *b)
{
	return nir_pad_vector(b, nir_trim_vector(b, nir_load_local_invocation_id(b), 2), 4);
}

static nir_def *
row(nir_builder *b)
{
	return nir_imul_imm(b, nir_load_local_invocation_index(b), 16);
}

/* one number a component: within what the format can say, and now and then beyond */
static uint32_t
format_number(nir_alu_type type, bool half)
{
	uint32_t number = (uint32_t)test_number(32);

	if (type != nir_type_float32) {
		return test_random() % 2 != 0 ? number : (number & 0x1ffu) - 128u;
	}
	/* with 16 bits only steps that those have */
	return fui((float)((int)(test_random() % 1500u) - 250) / (half ? 1024.0f : 1023.0f));
}

/* a unit of what is written may be rounded either way; the rest has to be the same */
static bool
format_near(const struct util_format_description *d, const uint8_t *got, const uint8_t *want)
{
	for (unsigned i = 0; i < d->nr_channels; i++) {
		const struct util_format_channel_description *c = &d->channel[i];
		uint64_t mask = c->size == 64 ? UINT64_MAX : (1ull << c->size) - 1u, a = 0, b = 0;

		memcpy(&a, got + c->shift / 32 * 4, MIN2(4, d->block.bits / 8));
		memcpy(&b, want + c->shift / 32 * 4, MIN2(4, d->block.bits / 8));
		a = a >> c->shift % 32 & mask;
		b = b >> c->shift % 32 & mask;
		if (a != b && !((c->normalized || c->type == UTIL_FORMAT_TYPE_FLOAT) && c->size < 32 && (a == b + 1u || a + 1u == b))) {
			return false;
		}
	}
	return true;
}

static void
test_format_store(enum pvr_pixel pixel, enum pipe_format format, bool half)
{
	const struct util_format_description *d = util_format_description(format);
	nir_alu_type type = format_type(format);
	nir_builder b = test_shader("texels stored", SIDE, SIDE, 1);
	nir_def *color = test_load(&b, 4, 32, 1, row(&b));
	uint8_t want[16];

	color = half ? nir_f2f16(&b, color) : color;
	nir_image_store(&b, nir_imm_int(&b, 3), place(&b), nir_imm_int(&b, 0), color, nir_imm_int(&b, 0), .image_dim = GLSL_SAMPLER_DIM_2D,
	    .src_type = half ? nir_type_float16 : type);
	test_image(&run, 3, GLSL_SAMPLER_DIM_2D, false, pixel, 1);
	run.image[3].width = 7;
	run.image[3].height = 5;
	memset(run.texels[3], 0xcc, sizeof(run.texels[3]));
	for (unsigned i = 0; i < 4 * ASKS; i++) {
		((uint32_t *)run.buffer[1])[i] = format_number(type, half);
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < ASKS; i++) {
		const uint8_t *got;

		if (i % SIDE >= 7 || i / SIDE >= 5) {
			continue;
		}
		got = test_texel(&run, 3, 0, i % SIDE, i / SIDE, 0, 0);
		util_format_pack_rgba(format, want, (const uint32_t *)run.buffer[1] + 4 * i, 1);
		test_check(format_near(d, got, want), util_format_name(format), got[0], want[0]);
		/* what is no texel is as it was: here behind the 5 x 7, which has room for 8 x 8 */
		memset(test_texel(&run, 3, 0, i % SIDE, i / SIDE, 0, 0), 0xcc, d->block.bits / 8);
	}
	for (unsigned i = 0; i < sizeof(run.texels[3]); i++) {
		if (run.texels[3][i] != 0xcc) {
			test_check(false, "a texel beside the image", i, run.texels[3][i]);
			break;
		}
	}
}

/* read as an image, or as a texture; `half`: into 16 bits */
static void
test_format_load(enum pvr_pixel pixel, enum pipe_format format, bool image, bool half)
{
	nir_alu_type type = format_type(format), to = half ? nir_type_float16 : type;
	nir_builder b = test_shader("texels read", SIDE, SIDE, 1);
	nir_def *got;

	if (image) {
		got = nir_image_load(&b, 4, half ? 16 : 32, nir_imm_int(&b, 3), place(&b), nir_imm_int(&b, 0), nir_imm_int(&b, 0),
		    .image_dim = GLSL_SAMPLER_DIM_2D, .dest_type = to);
	} else {
		nir_tex_instr *tex = test_tex(&b, nir_texop_txf, GLSL_SAMPLER_DIM_2D, false, to, 2);

		test_tex_src(tex, nir_tex_src_coord, nir_trim_vector(&b, place(&b), 2));
		test_tex_src(tex, nir_tex_src_lod, nir_imm_int(&b, 0));
		tex->texture_index = 3;
		got = test_tex_put(&b, tex);
	}
	test_store(&b, half ? nir_f2f32(&b, got) : got, 0, row(&b));
	test_image(&run, 3, GLSL_SAMPLER_DIM_2D, false, pixel, 1);
	for (unsigned i = 0; i < sizeof(run.texels[3]); i++) {
		run.texels[3][i] = (uint8_t)test_random();
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 4 * ASKS; i++) {
		uint32_t texel[4], word = ((const uint32_t *)run.buffer[0])[i];
		float want, is = uif(word);

		util_format_unpack_rgba(format, texel, test_texel(&run, 3, 0, i / 4 % SIDE, i / 4 / SIDE, 0, 0), 1);
		want = uif(texel[i % 4]);
		test_check(type == nir_type_float32 ? (isnan(want) && isnan(is)) || want == is || fabsf(want - is) < (half ? 1e-3f : 1e-6f) * fmaxf(1.0f, fabsf(want)) ||
		    (half && fabsf(want) > 65000.0f) : texel[i % 4] == word, util_format_name(format), word, texel[i % 4]);
	}
}

/* -- other shapes, and both ways in one shader -- */

/* every texel of an image is written, seen by the others behind a barrier, and written again where they came from */
static void
test_both_ways(enum glsl_sampler_dim dim, bool array, unsigned size)
{
	nir_builder b = test_shader("written and read", size, 1, 1);
	nir_def *i = nir_load_local_invocation_index(&b), *axis[3], *next[3], *got, *at, *from;
	unsigned axes = (dim == GLSL_SAMPLER_DIM_1D ? 1 : dim == GLSL_SAMPLER_DIM_2D ? 2 : 3) + array;

	nir_def *other = nir_umod_imm(&b, nir_iadd_imm(&b, i, 3), size);
	for (unsigned k = 0; k < 3; k++) {
		axis[k] = nir_iand_imm(&b, nir_ushr_imm(&b, i, 2 * k), 3);
		next[k] = nir_iand_imm(&b, nir_ushr_imm(&b, other, 2 * k), 3);
	}
	/* the last axis has all that is left */
	axis[axes - 1] = nir_ushr_imm(&b, i, 2 * (axes - 1));
	next[axes - 1] = nir_ushr_imm(&b, other, 2 * (axes - 1));
	at = nir_pad_vector(&b, nir_vec(&b, axis, axes), 4);
	from = nir_pad_vector(&b, nir_vec(&b, next, axes), 4);
	nir_image_store(&b, nir_imm_int(&b, 1), at, nir_imm_int(&b, 0), nir_replicate(&b, nir_iadd_imm(&b, i, 5), 4), nir_imm_int(&b, 0),
	    .image_dim = dim, .image_array = array, .src_type = nir_type_uint32);
	nir_barrier(&b, .execution_scope = SCOPE_WORKGROUP, .memory_scope = SCOPE_WORKGROUP, .memory_semantics = NIR_MEMORY_ACQ_REL,
	    .memory_modes = nir_var_image);
	got = nir_image_load(&b, 1, 32, nir_imm_int(&b, 1), from, nir_imm_int(&b, 0), nir_imm_int(&b, 0), .image_dim = dim, .image_array = array,
	    .dest_type = nir_type_uint32);
	test_store(&b, got, 0, nir_imul_imm(&b, i, 4));
	test_image(&run, 1, dim, array, PVR_PIXEL_R32_UINT, 1);
	run.image[1].width = axes == 1 ? size : 32;
	run.image[1].layers = array ? 64 : 1;
	if (dim == GLSL_SAMPLER_DIM_2D && !array) {
		run.image[1].height = 64;
	}
	if (dim == GLSL_SAMPLER_DIM_3D) {
		run.image[1].depth = 16;
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned k = 0; k < size; k++) {
		uint32_t is = ((const uint32_t *)run.buffer[0])[k];

		test_check(is == (k + 3) % size + 5, "written and read", is, (k + 3) % size + 5);
	}
}

/* every instance adds to one of eight texels, each of them its own bit; those beside the image get 0 and do nothing */
static void
test_image_atomics(enum glsl_sampler_dim dim, bool array)
{
	nir_builder b = test_shader("atomics on an image", ASKS, 1, 1);
	nir_def *i = nir_load_local_invocation_index(&b), *zero = nir_imm_int(&b, 0), *far = nir_ishl_imm(&b, nir_iand_imm(&b, i, 1), 6);
	nir_def *x = nir_iadd(&b, nir_iand_imm(&b, nir_ushr_imm(&b, i, 1), 7), far), *last = array || dim == GLSL_SAMPLER_DIM_3D ? nir_imm_int(&b, 2) : zero;
	nir_def *at = dim == GLSL_SAMPLER_DIM_1D ? nir_vec4(&b, x, last, zero, zero) : nir_vec4(&b, x, nir_imm_int(&b, 3), last, zero);
	nir_def *bit = nir_ishl(&b, nir_imm_int(&b, 1), nir_ushr_imm(&b, i, 4)), *was, *old;
	uint32_t seen[8] = { 0 };

	was = nir_image_atomic(&b, 32, nir_imm_int(&b, 0), at, zero, bit, .image_dim = dim, .image_array = array, .format = PIPE_FORMAT_R32_UINT, .atomic_op = nir_atomic_op_iadd);
	test_store(&b, was, 0, nir_imul_imm(&b, i, 8));
	/* nothing there is 999, so this changes none; and one that does, further on */
	old = nir_image_atomic_swap(&b, 32, nir_imm_int(&b, 0), at, zero, nir_imm_int(&b, 999), nir_imm_int(&b, 7), .image_dim = dim,
	    .image_array = array, .format = PIPE_FORMAT_R32_UINT, .atomic_op = nir_atomic_op_cmpxchg);
	test_store(&b, old, 0, nir_iadd_imm(&b, nir_imul_imm(&b, i, 8), 4));
	nir_image_atomic_swap(&b, 32, nir_imm_int(&b, 0), nir_iadd(&b, at, nir_imm_ivec4(&b, 8, 0, 0, 0)), zero, nir_imm_int(&b, 40), i,
	    .image_dim = dim, .image_array = array, .format = PIPE_FORMAT_R32_UINT, .atomic_op = nir_atomic_op_cmpxchg);
	test_image(&run, 0, dim, array, PVR_PIXEL_R32_UINT, 1);
	memset(run.texels[0], 0, sizeof(run.texels[0]));
	for (uint32_t k = 0; k < 8; k++) {
		*(uint32_t *)test_texel(&run, 0, 0, 8 + k, dim == GLSL_SAMPLER_DIM_1D ? 0 : 3, dim == GLSL_SAMPLER_DIM_3D ? 2 : 0, array ? 2 : 0) = 40;
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned k = 0; k < ASKS; k++) {
		const uint32_t *got = (const uint32_t *)run.buffer[0] + 2 * k;

		if (k % 2 != 0) {
			test_check(got[0] == 0 && got[1] == 0, "an atomic beside the image", got[0], 0);
		} else {
			test_check(got[0] == seen[k / 2 % 8], "an atomic on a texel", got[0], seen[k / 2 % 8]);
			seen[k / 2 % 8] |= 1u << (k >> 4);
			test_check(got[1] == 15, "an exchange that compares", got[1], 15);
		}
	}
	for (uint32_t k = 0; k < 8; k++) {
		uint32_t y = dim == GLSL_SAMPLER_DIM_1D ? 0 : 3, z = dim == GLSL_SAMPLER_DIM_3D ? 2 : 0, layer = array ? 2 : 0;
		uint32_t near = *(uint32_t *)test_texel(&run, 0, 0, k, y, z, layer), next = *(uint32_t *)test_texel(&run, 0, 0, 8 + k, y, z, layer);

		test_check(near == 15, "a texel added to", near, 15);
		test_check(next == 2 * k, "a texel exchanged", next, 2 * k);
	}
}

/*
 * A level for each instance, some of them of levels there are none of. Metal's blurs write all levels of one texture; the
 * level comes with the dispatch there and is the same for all, which is easier than this.
 */
static void
test_levels_stored(enum glsl_sampler_dim dim, bool array)
{
	enum { LEVELS = 4, FIRST = 1 };
	nir_builder b = test_shader("levels stored to", ASKS, 1, 1);
	nir_def *i = nir_load_local_invocation_index(&b), *zero = nir_imm_int(&b, 0), *x = nir_ushr_imm(&b, i, 3);
	nir_def *level = test_load(&b, 1, 32, 1, nir_imul_imm(&b, i, 4)), *two = nir_imm_int(&b, array ? 2 : 0);
	nir_def *at = dim == GLSL_SAMPLER_DIM_1D ? nir_vec4(&b, x, two, zero, zero) : nir_vec4(&b, x, zero, two, zero);
	uint32_t *asks = (uint32_t *)run.buffer[1];

	nir_image_store(&b, nir_imm_int(&b, 2), at, zero, nir_replicate(&b, nir_iadd_imm(&b, i, 5), 4), level, .image_dim = dim,
	    .image_array = array, .src_type = nir_type_uint32);
	/* one that is known now is not the first either */
	nir_image_store(&b, nir_imm_int(&b, 2), nir_iadd(&b, at, nir_imm_ivec4(&b, 8, 0, 0, 0)), zero, nir_replicate(&b, i, 4),
	    nir_imm_int(&b, 1), .image_dim = dim, .image_array = array, .src_type = nir_type_uint32);
	test_image(&run, 2, dim, array, PVR_PIXEL_R32_UINT, FIRST + LEVELS);
	run.image[2].width = 128;
	run.image[2].first_level = FIRST;
	run.image[2].level_count = LEVELS;
	memset(run.texels[2], 0xff, sizeof(run.texels[2]));
	for (uint32_t k = 0; k < ASKS; k++) {
		asks[k] = k % 8 == 6 ? UINT32_MAX : (k * 5u) % 8u;
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (uint32_t k = 0; k < ASKS; k++) {
		if (asks[k] < LEVELS) {
			uint32_t *texel = (uint32_t *)test_texel(&run, 2, FIRST + asks[k], k / 8, 0, 0, array ? 2 : 0);

			test_check(*texel == k + 5, "a texel of a level", *texel, k + 5);
			*texel = UINT32_MAX;
		}
		if (k / 8 < 8 && k % 8 == 0) {
			uint32_t *texel = (uint32_t *)test_texel(&run, 2, FIRST + 1, 8 + k / 8, 0, 0, array ? 2 : 0);

			test_check(*texel / 8 == k / 8, "a texel of level 1", *texel, k);
			*texel = UINT32_MAX;
		}
	}
	for (unsigned k = 0; k < sizeof(run.texels[2]) / 4; k++) {
		if (((const uint32_t *)run.texels[2])[k] != UINT32_MAX) {
			test_check(false, "a texel of another level", k, ((const uint32_t *)run.texels[2])[k]);
			break;
		}
	}
}

/* one store right after the other, and what is beside one image is not beside the other */
static void
test_two_images(void)
{
	nir_builder b = test_shader("two images", ASKS, 1, 1);
	nir_def *i = nir_load_local_invocation_index(&b), *zero = nir_imm_int(&b, 0);

	for (unsigned n = 0; n < 3; n++) {
		/* a comparison with the store in front still on its way; 32 texels wide each, and 0, 20 and 40 missing */
		nir_def *color = nir_bcsel(&b, nir_ult_imm(&b, i, 30 + n), i, nir_ixor(&b, i, nir_imm_int(&b, 256)));
		nir_def *x = nir_iadd_imm(&b, i, -20 * (int)n);

		nir_image_store(&b, nir_imm_int(&b, n), nir_vec4(&b, x, nir_imm_int(&b, 2), zero, zero), zero, nir_replicate(&b, color, 4), zero,
		    .image_dim = GLSL_SAMPLER_DIM_2D, .src_type = nir_type_uint32);
		test_image(&run, n, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_R32_UINT, 1);
		memset(run.texels[n], 0xff, sizeof(run.texels[n]));
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (uint32_t k = 0; k < 3 * 32; k++) {
		uint32_t got = *(uint32_t *)test_texel(&run, k / 32, 0, k % 32, 2, 0, 0), want = k % 32 + 20 * (k / 32);

		want = want < 30 + k / 32 ? want : want < ASKS ? want ^ 256u : UINT32_MAX;
		test_check(got == want, "one of two images", got, want);
	}
}

/* a texture buffer of a bit less than three rows: read as a texture and as an image, stored to and added to; what is behind
 * its last texel is read as 0 and left alone */
static void
test_buffer(void)
{
	enum { TEXELS = 3 * PVR_TEXTURE_BUFFER_ROW - 100 };
	nir_builder b = test_shader("a texture buffer", ASKS, 1, 1);
	nir_def *i = nir_load_local_invocation_index(&b), *zero = nir_imm_int(&b, 0), *one = nir_imm_int(&b, 1), *two = nir_imm_int(&b, 2);
	nir_def *at = test_load(&b, 1, 32, 1, nir_imul_imm(&b, i, 4)), *place = nir_vec4(&b, at, zero, zero, zero), *word[4];
	nir_tex_instr *look = test_tex(&b, nir_texop_txf, GLSL_SAMPLER_DIM_BUF, false, nir_type_uint32, 1);
	nir_tex_instr *size = test_tex(&b, nir_texop_txs, GLSL_SAMPLER_DIM_BUF, false, nir_type_uint32, 0);
	uint32_t *asks = (uint32_t *)run.buffer[1], *texels[3];

	test_tex_src(look, nir_tex_src_coord, at);
	word[0] = nir_channel(&b, test_tex_put(&b, look), 0);
	word[1] = nir_image_load(&b, 1, 32, zero, place, zero, zero, .image_dim = GLSL_SAMPLER_DIM_BUF, .dest_type = nir_type_uint32);
	word[2] = nir_channel(&b, test_tex_put(&b, size), 0);
	word[3] = nir_image_size(&b, 1, 32, one, zero, .image_dim = GLSL_SAMPLER_DIM_BUF);
	nir_image_store(&b, one, place, zero, nir_replicate(&b, nir_iadd_imm(&b, i, 1000), 4), zero, .image_dim = GLSL_SAMPLER_DIM_BUF,
	    .src_type = nir_type_uint32);
	nir_image_atomic(&b, 32, two, place, zero, nir_iadd_imm(&b, i, 1), .image_dim = GLSL_SAMPLER_DIM_BUF, .atomic_op = nir_atomic_op_iadd,
	    .format = PIPE_FORMAT_R32_UINT);
	test_store(&b, nir_vec(&b, word, 4), 0, nir_imul_imm(&b, i, 16));
	for (unsigned n = 0; n < 3; n++) {
		test_image(&run, n, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_R32_UINT, 1);
		run.image[n].type = PVR_IMAGE_LINEAR;
		run.image[n].width = run.image[n].stride = PVR_TEXTURE_BUFFER_ROW;
		run.image[n].height = 3;
		run.in_a_row[n] = TEXELS;
		texels[n] = (uint32_t *)run.texels[n];
		for (uint32_t k = 0; k < 3 * PVR_TEXTURE_BUFFER_ROW; k++) {
			texels[n][k] = n == 0 ? k * 7u + 3u : 0;
		}
	}
	/* no two the same; every fourth is behind the end */
	for (uint32_t k = 0; k < ASKS; k++) {
		asks[k] = k % 4 != 3 ? k * (TEXELS / ASKS) + test_random() % (TEXELS / ASKS) : k % 8 == 3 ? TEXELS + k % 100 : 0u - k;
	}
	asks[0] = TEXELS - 1;
	asks[1] = PVR_TEXTURE_BUFFER_ROW - 1;
	if (test_run(&b, &run)) {
		for (uint32_t k = 0; k < ASKS; k++) {
			const uint32_t *got = (const uint32_t *)run.buffer[0] + 4 * k;
			bool there = asks[k] < TEXELS;

			test_check(got[0] == (there ? asks[k] * 7u + 3u : 0), "a texel of a texture buffer", got[0], asks[k]);
			test_check(got[1] == got[0], "... as an image's", got[1], got[0]);
			test_check(got[2] == TEXELS && got[3] == TEXELS, "how many texels it has", got[2], TEXELS);
			if (there) {
				test_check(texels[1][asks[k]] == k + 1000, "a texel stored", texels[1][asks[k]], k + 1000);
				test_check(texels[2][asks[k]] == k + 1, "a texel added to", texels[2][asks[k]], k + 1);
			}
		}
		for (uint32_t k = TEXELS; k < 3 * PVR_TEXTURE_BUFFER_ROW; k++) {
			test_check(texels[1][k] == 0 && texels[2][k] == 0, "behind a texture buffer", k, texels[1][k]);
		}
	}
	memset(run.in_a_row, 0, sizeof(run.in_a_row));
}

void
test_images(void)
{
	static const enum glsl_sampler_dim dims[] = { GLSL_SAMPLER_DIM_1D, GLSL_SAMPLER_DIM_2D, GLSL_SAMPLER_DIM_3D };

	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	for (unsigned i = 0; i < test_formats_n; i++) {
		bool floats = format_type(test_formats[i].format) == nir_type_float32;

		if (pvr_pixel_info(test_formats[i].pixel)->pack == PVR_PACK_NONE) {
			test_format_load(test_formats[i].pixel, test_formats[i].format, i % 2 != 0, false);
			test_format_load(test_formats[i].pixel, test_formats[i].format, i % 2 == 0, true);
			continue;
		}
		test_format_store(test_formats[i].pixel, test_formats[i].format, false);
		test_format_load(test_formats[i].pixel, test_formats[i].format, i % 2 != 0, false);
		if (floats) {
			test_format_store(test_formats[i].pixel, test_formats[i].format, true);
			test_format_load(test_formats[i].pixel, test_formats[i].format, i % 2 == 0, true);
		}
	}
	test_two_images();
	for (unsigned n = 0; n < 5; n++) {
		test_levels_stored(dims[n % 3], n >= 3);
	}
	test_buffer();
	for (unsigned n = 0; n < 5; n++) {
		test_both_ways(dims[n % 3], n >= 3, 64);
		test_both_ways(dims[n % 3], n >= 3, 192);
		test_image_atomics(dims[n % 3], n >= 3);
	}
}
