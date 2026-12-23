/* SPDX-License-Identifier: MIT-0 */
/*
 * The driver's own functions (driver/compile/pvr_builtin.h), made by the compiler and run on the simulated core. Every
 * conversion of a held format has to give what native-metal's arithmetic for the CPU gives (mm_conv_emulate), bit for bit.
 */
#include "driver_test.h"

#include "mm_log.h"
#include "pvr_formats.h"
#include "pvr_render_state.h"

#include "held/conv.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "held/ycbcr.h"
#pragma GCC diagnostic pop
#include "mm_objects.h"
#include "pvr_nir_run.h"

#include "util/format/u_format.h"

#include <stdio.h>
#include <string.h>

#define PLANE_STRIDE    64u             /* texels from one row of a plane to the next */
#define PLANE_ROWS      16u
#define TARGETS_MOST    2u
#define PIXEL_WORDS     4u
#define AREA_MOST       (16u * 8u)

enum { MTL_R8 = 13, MTL_R16 = 23, MTL_RG8 = 33, MTL_R32 = 53, MTL_RG16 = 63, MTL_BGRA8_UNORM = 80, MTL_RGBA16 = 113, MTL_FLOAT2 = 29 };

static struct run run;

/* -- compiling -- */

static bool
builtin_fragment(struct test_gpu *t, const struct mm_pipeline_desc *desc, struct pvr_compiled *out)
{
	const struct pvr_source source = { .builtin = { .kind = desc->fs, .conv = desc->conv, .solid = desc->solid_color } };
	struct pvr_fragment_state state;
	struct mm_pipeline laid = { 0 };

	return pvr_render_targets(desc, &laid, &state) && pvr_compile_fragment(t->device, &source, NULL, &state, out);
}

static bool
builtin_run(const struct pvr_compiled *from, uint32_t width, uint32_t height, const uint32_t (*coefficient)[3], uint32_t *pixel, unsigned words)
{
	const struct run_area area = { .width = width, .height = height, .coefficient = coefficient, .pixel = pixel, .pixel_words = words };
	bool good;

	run.program = from->program;
	good = run_fragments(&run, &area);
	test_check(good, run.wrong != NULL ? run.wrong : "a function of the driver's own runs", 0);
	return good;
}

/* -- conversions -- */

/* what a plane is for both: an image in rows, and bytes */
static struct mm_conv_plane
plane_make(unsigned n, uint64_t mtl, uint32_t width, uint32_t height)
{
	const enum pipe_format format = mm_pipe_format(mtl);
	const unsigned bytes = util_format_get_blocksize(format);

	run.image[n] = (struct pvr_image){ .type = PVR_IMAGE_LINEAR, .pixel = pvr_format_find(mtl)->pixel, .layers = 1, .levels = 1, .width = width,
		.height = height, .depth = 1, .level_count = 1, .swizzle = { 0, 1, 2, 3 }, .stride = PLANE_STRIDE, .address = RUN_TEXEL_ADDRESS(n) };
	for (size_t i = 0; i < PLANE_STRIDE * PLANE_ROWS * bytes; i++) {
		run.texels[n][i] = (uint8_t)test_random();
	}
	return (struct mm_conv_plane){ .bytes = run.texels[n], .pitch = PLANE_STRIDE * bytes, .w = width, .h = height,
		.channels = (uint8_t)util_format_get_nr_components(format), .size = (uint8_t)(bytes / util_format_get_nr_components(format)) };
}

/* the tables, in the texture they are in for every conversion */
static struct mm_conv_plane
atlas_make(void)
{
	const struct mm_conv_plane plane = { .bytes = run.texels[0], .pitch = MM_CONV_LUT_W * 2, .w = MM_CONV_LUT_W, .h = MM_CONV_LUT_H, .channels = 1, .size = 2 };

	_Static_assert(MM_CONV_LUT_W * MM_CONV_LUT_H * 2 <= RUN_TEXELS, "room for the tables");
	run.image[0] = (struct pvr_image){ .type = PVR_IMAGE_LINEAR, .pixel = pvr_format_find(MTL_R16)->pixel, .layers = 1, .levels = 1, .width = MM_CONV_LUT_W,
		.height = MM_CONV_LUT_H, .depth = 1, .level_count = 1, .swizzle = { 0, 1, 2, 3 }, .stride = MM_CONV_LUT_W, .address = RUN_TEXEL_ADDRESS(0) };
	return plane;
}

/* what a pass of the conversion reads and writes, as native-metal has it (held/convert_gpu.c); 0: nothing */
struct conversion {
	struct mm_conv_key key;
	uint64_t from[2];
	uint32_t from_side[2][2];
	uint32_t side[2], last[2];      /* of the target; the chroma's last column and row */
};

static void
test_conversion(struct test_gpu *t, const struct conversion *c)
{
	uint32_t want[TARGETS_MOST][AREA_MOST * 2], got[AREA_MOST * PIXEL_WORDS * TARGETS_MOST], push[4] = { c->last[0], c->last[1] };
	struct mm_pipeline_desc desc = { .fs = MM_FS_CONVERT, .conv = &c->key };
	struct mm_conv_plane from[3] = { atlas_make() }, to[TARGETS_MOST] = { 0 };
	struct pvr_compiled compiled;
	const unsigned n = mm_conv_targets(&c->key, desc.color_formats);
	unsigned words = 0;

	for (unsigned i = 0; i < 2; i++) {
		from[i + 1] = c->from[i] != 0 ? plane_make(i + 1, c->from[i], c->from_side[i][0], c->from_side[i][1]) : (struct mm_conv_plane){ 0 };
	}
	for (unsigned i = 0; i < n; i++) {
		const enum pipe_format format = mm_pipe_format(desc.color_formats[i]);
		const unsigned bytes = util_format_get_blocksize(format), parts = util_format_get_nr_components(format);

		to[i] = (struct mm_conv_plane){ .bytes = (uint8_t *)want[i], .pitch = c->side[0] * bytes, .w = c->side[0], .h = c->side[1],
			.channels = (uint8_t)parts, .size = (uint8_t)(bytes / parts) };
		words += (bytes + 3) / 4;
	}
	test_check(mm_conv_emulate(&c->key, from, to, push) == 0, "a conversion that reads beside a texture", c->key.kind);
	memcpy(run.blend, push, sizeof(push));
	if (!builtin_fragment(t, &desc, &compiled)) {
		test_check(false, "a conversion is compiled", c->key.kind);
		return;
	}
	if (builtin_run(&compiled, c->side[0], c->side[1], NULL, got, words)) {
		for (unsigned i = 0, at = 0; i < n; i++) {
			const unsigned bytes = to[i].channels * to[i].size;

			for (unsigned p = 0; p < c->side[0] * c->side[1]; p++) {
				test_check(memcmp(got + p * words + at, to[i].bytes + p * bytes, bytes) == 0, "a pixel of a conversion", c->key.kind * 1000 + p);
			}
			at += (bytes + 3) / 4;
		}
	}
	pvr_program_end(&compiled.program);
}

/* 10 bits a colour: words of three, of one or two, with an alpha plane of its own, or 16 bits each */
static void
test_wide(struct test_gpu *t)
{
	static const struct mm_conv_key keys[] = { { .bpp = 4 }, { .bpp = 4, .alpha = 1 }, { .bpp = 8 }, { .bpp = 2, .x6 = 1 }, { .bpp = 4, .x6 = 1 } };

	for (unsigned i = 0; i < 2 * sizeof(keys) / sizeof(keys[0]); i++) {
		struct conversion c = { .key = keys[i / 2], .side = { 16, 8 }, .from = { MTL_RGBA16 }, .from_side = { { 16, 8 }, { 16, 8 } } };
		uint64_t planes[2];

		c.key.srgb = i % 2;
		c.key.kind = MM_CONV_XR_STORE;
		mm_conv_targets(&c.key, planes);
		test_conversion(t, &c);
		c.key.kind = MM_CONV_XR_LOAD;
		memcpy(c.from, planes, sizeof(planes));
		test_conversion(t, &c);
	}
}

static void
test_video(struct test_gpu *t, const struct mo_ycc *y, uint32_t width, uint32_t height)
{
	const uint32_t cw = (uint32_t)mo_ycc_cw(y, width), ch = (uint32_t)mo_ycc_ch(y, height);
	struct conversion c = { .key = { .kind = MM_CONV_YCC_LOAD, .bits = y->bits, .unit = y->unit, .packed = y->packed, .sx = y->sx, .sy = y->sy, .out = y->out,
		.video = y->video, .matrix = y->matrix }, .side = { width, height }, .last = { cw - 1, ch - 1 },
		.from = { y->packed ? MTL_R32 : y->unit == 2 ? MTL_R16 : MTL_R8, y->packed ? MTL_R32 : y->unit == 2 ? MTL_RG16 : MTL_RG8 },
		.from_side = { { y->packed ? (width + 2) / 3 : width, height }, { y->packed ? (2 * cw + 2) / 3 : cw, ch } } };

	test_conversion(t, &c);
	if (!mo_ycc_renders(y, width, height)) {
		return;
	}
	c.from[0] = MTL_RGBA16;
	c.from[1] = 0;
	c.from_side[0][0] = width;
	c.from_side[0][1] = height;
	c.key.kind = y->sx || y->sy ? MM_CONV_YCC_STORE_LUMA : MM_CONV_YCC_STORE_444;
	test_conversion(t, &c);
	if (c.key.kind == MM_CONV_YCC_STORE_LUMA && cw % 2 == 0 && ch % 2 == 0) {
		c.key.kind = MM_CONV_YCC_STORE_CHROMA;
		c.side[0] = cw;
		c.side[1] = ch;
		test_conversion(t, &c);
	}
}

static void
test_videos(struct test_gpu *t)
{
	for (unsigned format = 500; format <= 545; format++) {
		struct mo_ycc y;

		if (!mo_ycc_format(format, &y)) {
			continue;
		}
		y.video = format % 2;
		y.matrix = (uint8_t)(format % 3);
		test_video(t, &y, 16, 8);
		y.video = !y.video;
		test_video(t, &y, 14, 6);
	}
}

/* -- what blits are drawn with -- */

static void
test_solid(struct test_gpu *t)
{
	struct mm_pipeline_desc desc = { .fs = MM_FS_SOLID, .solid_color = { 1, 0.2f, 0.4f, 0.6f }, .color_formats = { MTL_BGRA8_UNORM } };
	struct pvr_compiled compiled;
	uint32_t got[4] = { 0 };

	test_check(builtin_fragment(t, &desc, &compiled) && builtin_run(&compiled, 2, 2, NULL, got, 1), "one colour", 0);
	test_check(got[0] == got[3] && got[0] == 0x996633ffu, "that colour", got[0]);
	pvr_program_end(&compiled.program);
}

/* a texture as large as the picture, texel for pixel: what a copy is */
static void
test_textured(struct test_gpu *t)
{
	const struct mm_pipeline_desc desc = { .fs = MM_FS_TEXTURED, .color_formats = { MTL_RGBA16 + 2 } };
	const uint32_t zero = 0, one = 0x3f800000, wide = 0x3d800000 /* 1/16 */, high = 0x3e000000 /* 1/8 */;
	uint32_t coefficient[8][3], got[AREA_MOST * 2];
	struct pvr_compiled compiled;

	plane_make(0, MTL_RGBA16, 16, 8);
	run.image[0].pixel = pvr_format_find(MTL_RGBA16 + 2)->pixel;
	for (unsigned i = 0; i < PLANE_STRIDE * PLANE_ROWS * 4; i++) {
		((uint16_t *)run.texels[0])[i] &= 0x3bffu;      /* numbers under one */
	}
	run.sampler[0] = (struct pvr_sampler){ .anisotropy = 1 };
	test_check(builtin_fragment(t, &desc, &compiled), "a picture of a texture", 0);
	for (unsigned i = 0; i < compiled.program.fragment.n_inputs; i++) {
		const struct pvr_input *in = &compiled.program.fragment.input[i];
		uint32_t (*c)[3] = &coefficient[in->at];

		if (in->kind == PVR_INPUT_OVER_W) {
			memcpy(c[0], (const uint32_t[3]){ [PVR_PLANE_AT] = one }, sizeof(c[0]));
		} else {
			memcpy(c[0], (const uint32_t[3]){ [PVR_PLANE_X] = wide, [PVR_PLANE_Y] = zero }, sizeof(c[0]));
			memcpy(c[1], (const uint32_t[3]){ [PVR_PLANE_X] = zero, [PVR_PLANE_Y] = high }, sizeof(c[1]));
		}
	}
	if (builtin_run(&compiled, 16, 8, (const uint32_t (*)[3])coefficient, got, 2)) {
		for (unsigned p = 0; p < AREA_MOST; p++) {
			test_check(memcmp(got + 2 * p, run.texels[0] + (p / 16 * PLANE_STRIDE + p % 16) * 8, 8) == 0, "a texel of a copy", p);
		}
	}
	pvr_program_end(&compiled.program);
}

/* a corner: where it is, and its place in the texture for the function above */
static void
test_corner(struct test_gpu *t)
{
	static const float corners[8] = { -1, 1, 0.25f, 0.5f, 1, -1, 0.75f, 1 };
	const struct pvr_source source = { .builtin = { .kind = MM_VS_POS_UV } };
	const struct mm_pipeline_desc desc = { .fs = MM_FS_TEXTURED, .color_formats = { MTL_RGBA16 + 2 }, .attribute_count = 2,
		.attributes = { { MTL_FLOAT2, 0, 0 }, { MTL_FLOAT2, 8, 0 } }, .buffer_stride = { 16 } };
	struct pvr_compiled vertex, fragment;
	struct pvr_vertex_state attributes;
	struct mm_pipeline laid = { 0 };
	float got[2][8] = { { 0 } };
	const float *in;

	test_check(builtin_fragment(t, &desc, &fragment) && pvr_render_attributes(&desc, &laid, &attributes), "a corner's state", 0);
	attributes.fragment = &fragment.program.fragment;
	test_check(pvr_compile_vertex(t->device, &source, &attributes, &vertex), "a corner", 0);
	run.program = vertex.program;
	memcpy(run.buffer[laid.slot_at[0] % RUN_BUFFERS], corners, sizeof(corners));
	test_check(vertex.program.vertex.words == 6 && run_vertices(&run, 0, 2, 0, 1, (uint32_t *)got), run.wrong != NULL ? run.wrong : "two corners", vertex.program.vertex.words);
	in = (const float *)got;
	for (unsigned v = 0; v < 2; v++) {
		const float want[6] = { corners[4 * v], corners[4 * v + 1], 0, 1, corners[4 * v + 2], corners[4 * v + 3] };

		test_check(memcmp(in + 6 * v, want, sizeof(want)) == 0, "a corner's words", v);
	}
	pvr_program_end(&vertex.program);
	pvr_program_end(&fragment.program);
}

/* one of them with a function of Apple's kind: nothing says which varying is which */
static void
test_mixed(struct test_gpu *t)
{
	struct mm_air_library *library;
	struct mm_air_function *function = test_function("mm_tint_vs", &library);
	const struct mm_pipeline_desc desc = { .vs_air = function, .fs = MM_FS_TEXTURED, .color_formats = { MTL_BGRA8_UNORM }, .attribute_count = 2,
		.attributes = { { MTL_FLOAT2, 0, 0 }, { MTL_FLOAT2, 8, 0 } }, .buffer_stride = { 16 } };

	test_check(mm_pipeline_new(t->device, &desc) == NULL && strstr(mm_last_error(), "one function of its own") != NULL, "half a pipeline of the driver's own", 0);
	mm_air_function_destroy(function);
	mm_air_library_destroy(library);
}

void
test_builtins(const char *cache)
{
	struct test_gpu t = test_open();

	mm_device_set_cache(t.device, cache);
	mm_conv_lut_fill((uint16_t *)run.texels[0]);
	test_wide(&t);
	test_videos(&t);
	test_solid(&t);
	test_textured(&t);
	test_corner(&t);
	test_mixed(&t);
	test_close(&t);
}
