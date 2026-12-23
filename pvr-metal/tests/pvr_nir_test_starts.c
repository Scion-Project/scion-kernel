/* SPDX-License-Identifier: MIT-0 */
/*
 * The shader for the start of a tile (compiler/graphics/pvr_start.h): one to four targets of any format, each loaded, given
 * a colour or left alone. And what the end of a tile is told of each format (stream/pvr_pixel_store.h) is how the compiler
 * has it in the pixel.
 */
#include "pvr_nir_test_draw.h"
#include "pvr_nir_test_textures.h"

#include "pvr_pixel_store.h"
#include "pvr_start.h"
#include "pvr_storage.h"

#include "util/format/u_format.h"

#define WIDTH   16u
#define HEIGHT  8u
#define PIXELS  (WIDTH * HEIGHT)
#define TARGETS 4u
#define SAMPLES 8u              /* as many as a pixel can have */
#define BEFORE  0x5a5a5a5au

static struct run run;

/* random texels, floats among them that are numbers */
static void
start_fill(unsigned n, enum pipe_format format, uint32_t samples_log2)
{
	const bool numbers = util_format_is_pure_integer(format);

	test_image(&run, n, GLSL_SAMPLER_DIM_2D, false, test_formats[0].pixel, 1);
	for (unsigned i = 0; i < test_formats_n; i++) {
		run.image[n].pixel = test_formats[i].format == format ? test_formats[i].pixel : run.image[n].pixel;
	}
	run.image[n].samples_log2 = samples_log2;
	for (unsigned i = 0; i < PIXELS << samples_log2; i++) {
		const unsigned at = i >> samples_log2;
		uint32_t color[4];

		for (unsigned k = 0; k < 4; k++) {
			color[k] = numbers ? (uint32_t)test_number(32) : fui(test_float(0, 1));
		}
		util_format_pack_rgba(format, test_sample(&run, n, at % WIDTH, at / WIDTH, i - (at << samples_log2)), color, 1);
	}
}

/* what a pixel has to have: as the image has it, bit by bit, or as the storage has colours */
static void
start_look(enum pipe_format format, const uint32_t *got, const uint8_t *texel, const char *what)
{
	uint32_t want[4], words[4] = { 0 };
	float is[4];

	util_format_unpack_rgba(format, want, texel, 1);
	if (util_format_is_pure_integer(format)) {
		memcpy(words, got, util_format_get_blocksize(format));
		test_check(memcmp(words, texel, util_format_get_blocksize(format)) == 0, what, got[0], texel[0]);
		return;
	}
	test_storage_get(format, got, is);
	for (unsigned k = 0; k < 4; k++) {
		if (test_storage_has(format, k)) {
			test_near(fui(is[k]), (double)uif(want[k]), 5e-3, what);
		}
	}
}

static void
start_test(void)
{
	static uint32_t storage[PIXELS * SAMPLES * 16];
	struct pvr_start_state state = { .samples_log2 = (uint8_t)(test_random() % 4) };
	const unsigned samples = 1u << state.samples_log2;
	struct run_area area = { .width = WIDTH, .height = HEIGHT, .samples = samples > 1 ? samples : 0 };
	uint32_t coefficient[128][3];
	const unsigned n = 1 + test_random() % TARGETS;
	unsigned words = 0, gives = 0;

	for (unsigned rt = 0; rt < n; rt++) {
		const enum pipe_format format = test_formats[test_random() % test_formats_n].format;
		uint32_t *color = (uint32_t *)run.buffer[PVR_START_COLORS % RUN_BUFFERS] + 4 * rt;

		state.target[rt].format = format;
		state.target[rt].at = (uint8_t)words;
		state.target[rt].begins = (enum pvr_begins)(test_random() % 3);
		words += pvr_storage_words(format);
		gives += state.target[rt].begins != PVR_BEGINS_ANYHOW;
		start_fill(rt, format, state.samples_log2);
		/* the colour given is the first texel's */
		util_format_unpack_rgba(format, color, test_sample(&run, rt, 0, 0, 0), 1);
	}
	memset(storage, 0x5a, sizeof(storage));
	memset(coefficient, 0x7f, sizeof(coefficient));
	area.pixel = storage;
	area.pixel_words = words;
	area.coefficient = coefficient;
	if (!pvr_start_compile(&state, &run.program)) {
		test_check(gives == 0 && run.program.wrong != NULL, "start: compiled", gives, 0);
		return;
	}
	test_check(gives != 0 && run.program.scratch_bytes == 0 && !run.program.fragment.reads_pixel, "start: what it is", gives, 0);
	/* nobody works out coefficients for it: it has no triangle */
	test_check(run.program.fragment.n_inputs == 0, "start: inputs", run.program.fragment.n_inputs, 0);
	test_check(run_fragments(&run, &area), run.wrong != NULL ? run.wrong : "start: run", 0, 1);
	for (unsigned i = 0; i < PIXELS * samples; i++) {
		const unsigned at = i / samples;

		for (unsigned rt = 0; rt < n; rt++) {
			const enum pipe_format format = state.target[rt].format;
			const uint32_t *got = storage + i * words + state.target[rt].at;
			const bool loads = state.target[rt].begins == PVR_BEGINS_TEXTURE;

			if (state.target[rt].begins == PVR_BEGINS_ANYHOW) {
				test_check(got[0] == BEFORE, "start: a target left alone", got[0], BEFORE);
				continue;
			}
			start_look(format, got, test_sample(&run, rt, loads ? at % WIDTH : 0, loads ? at / WIDTH : 0, loads ? i % samples : 0),
			    util_format_name(format));
		}
	}
	pvr_program_end(&run.program);
	for (unsigned rt = 0; rt < TARGETS; rt++) {
		run.image[rt] = (struct pvr_image){ 0 };
	}
}

/* -- the end -- */

static void
store_test(enum pvr_pixel pixel, enum pipe_format format)
{
	const struct util_format_description *d = util_format_description(format);
	struct pvr_storage storage = { 0 };
	struct pvr_store store = { 0 };
	const bool can = pvr_storage_find(format, &storage);
	const unsigned words = pvr_pixel_store(pixel, &store);

	test_check(words == (can ? storage.words : 0u), "the end of a tile: words", words, storage.words);
	if (!can || words == 0) {
		return;
	}
	test_check(store.halves == (storage.parts != 0 && storage.format == PVR_PIXEL_HALVES), util_format_name(format), store.halves, storage.format);
	test_check(store.normalised == (storage.parts != 0 && util_format_is_unorm(format)), util_format_name(format), store.normalised, 2);
	test_check((store.srgb != 0) == util_format_is_srgb(format), util_format_name(format), store.srgb, 3);
	for (unsigned i = 0; i < 4; i++) {
		unsigned want = 5;

		if (storage.parts == 0) {
			want = i < (util_format_get_blocksize(format) + 3) / 4 ? i : 5;
		} else if (i < d->nr_channels) {
			for (unsigned k = 4; k-- != 0;) {
				want = d->swizzle[k] == i ? k : want;
			}
			want = util_format_is_alpha(format) ? 0 : want;
		}
		test_check(store.swizzle[i] == want, util_format_name(format), store.swizzle[i], want);
	}
}

void
test_starts(void)
{
	for (unsigned i = 0; i < 300; i++) {
		start_test();
	}
	for (unsigned i = 0; i < test_formats_n; i++) {
		store_test(test_formats[i].pixel, test_formats[i].format);
	}
}
