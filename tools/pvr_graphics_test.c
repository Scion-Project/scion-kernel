/* SPDX-License-Identifier: MIT-0 */
/*
 * What a PowerVR 71.x core is told of a picture (drivers/gpu/pvr/program): lists of draws, states, the small programs
 * that start shaders, the shader at a tile's end and the commands of both jobs, compared with those the stock driver
 * made for the same pictures (tools/pvr_graphics_words.h). What was never measured in one piece is looked at field by
 * field. Run by tools/pvr-graphics-test.sh.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "hakios.pvr_launch.h"
#include "hakios.pvr_pass.h"
#include "hakios.pvr_ppp.h"
#include "hakios.pvr_vdm.h"
#include "pvr_graphics_words.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static unsigned checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("pvr_graphics_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static void
same(const char *what, const uint32_t *got, uint32_t n_got, const uint32_t *want, uint32_t n)
{
	checks++;
	if (n_got == n && memcmp(got, want, n * 4) == 0) {
		return;
	}
	failed++;
	printf("pvr_graphics_test: FAILED: %s: %u words, not %u\n", what, n_got, n);
	for (uint32_t i = 0; i < n && i < n_got; i++) {
		if (got[i] != want[i]) {
			printf("  word 0x%x is %x, not %x\n", i, got[i], want[i]);
		}
	}
}

static void
test_states(void)
{
	uint32_t w[PVR_PPP_WORDS_MOST];

	for (uint32_t i = 0; i < COUNT(ppp_rows); i++) {
		const uint32_t n = pvr_ppp_block(w, &ppp_rows[i].state);
		char name[32];

		snprintf(name, sizeof(name), "state %u", i);
		same(name, w, n, ppp_rows[i].w, ppp_rows[i].n);
	}
	/* a shader that stores to memory itself runs for hidden fragments too */
	struct pvr_ppp early = ppp_rows[0].state;

	pvr_ppp_block(w, &early);
	CHECK(w[1] == ppp_rows[0].w[1] && w[1] != 0x2ff10000);
	early.stores_early = true;
	pvr_ppp_block(w, &early);
	CHECK(w[1] == 0x2ff10000);
	pvr_ppp_end(w, 4, 3);
	CHECK(w[0] == 0x2000000 && w[1] == 0xc0002 && w[2] == 0);
}

static uint32_t
list_make(uint32_t *w, const struct list_setting *s)
{
	uint32_t *p = w;

	if (s->registers != 0) {
		p = pvr_vdm_shared(p, &s->shared, s->registers);
	}
	p = pvr_vdm_rectangles(p, &s->scissor, &s->viewport);
	if (s->bias[0] != 0) {
		p = pvr_vdm_bias(p, s->bias[0], s->bias[1], s->bias[2]);
	}
	p = pvr_vdm_samples(p, 1);
	p = pvr_vdm_state(p, s->state, 23);
	p = pvr_vdm_vertices(p, &s->vertex, s->outputs, s->inputs);
	p = pvr_vdm_primitive(p, s->kind, s->numbered, s->restart);
	p = pvr_vdm_draw(p, s->kind, s->indexed ? PVR_LINK_INDEXED : PVR_LINK_PLAIN, s->link, s->numbers);
	p = pvr_vdm_end(p, s->end);
	return (uint32_t)(p - w);
}

static void
test_lists(void)
{
	uint32_t w[PVR_VDM_DRAW_WORDS + 2];
	uint32_t *p;

	for (uint32_t i = 0; i < COUNT(list_rows); i++) {
		const uint32_t n = list_make(w, &list_rows[i].s);

		CHECK(n <= PVR_VDM_DRAW_WORDS);
		same(list_rows[i].name, w, n, list_rows[i].w, list_rows[i].n);
	}
	/* addresses our own heaps have, and not only those of the stock driver's */
	p = pvr_vdm_state(w, 0xb923456780ull, 25);
	CHECK(p == w + 2 && w[0] == 0x48d159e0 && w[1] == (0x01000000 | 25 << 14 | 0x2e));
	p = pvr_vdm_draw(w, PVR_LINES, PVR_LINK_INDEXED, 0xb923456780ull, 0xbfffffffc0ull);
	CHECK(p == w + 4 && w[0] == 0x2468acf0 && w[1] == 0x01000017 && w[2] == 0xfffffff0 && w[3] == 0x0100002f);
	/* both halves of one with its arguments in a buffer */
	pvr_vdm_draw(w, PVR_TRIANGLES, PVR_LINK_INDICES, 0x80003b5170ull, 0x80003b5160ull);
	CHECK(w[0] == 0x76a2e && w[1] == 0x00800010 && w[2] == 0xed458 && w[3] == 0x00fc0020);
	pvr_vdm_draw(w, PVR_TRIANGLES, PVR_LINK_ARGUMENTS, 0x80003b5178ull, 0x8000372000ull);
	CHECK(w[0] == 0x76a2f && w[1] == 0x00800010 && w[2] == 0xdc800 && w[3] == 0x00fc0020);
}

static void
test_list_memory(void)
{
	const struct pvr_numbers n = { .count = 6, .instances = 7, .first = 2, .first_instance = 9 };
	const struct pvr_indices x = { .va = 0x8000378000ull, .bytes = 24, .wide = true };
	uint32_t w[PVR_VDM_INDEXED_WORDS];

	pvr_vdm_link(w, PVR_LINK_PLAIN);
	CHECK(w[0] == 0 && w[1] == 0x10000000 && w[2] == 0 && w[3] == 0);
	pvr_vdm_link(w, PVR_LINK_INDEXED);
	CHECK(w[0] == 0 && w[1] == 0 && w[2] == 4 && w[3] == 0x20000000);
	pvr_vdm_link(w, PVR_LINK_INDICES);
	CHECK(w[0] == 0 && w[1] == 0);
	pvr_vdm_link(w, PVR_LINK_ARGUMENTS);
	CHECK(w[0] == 0 && w[1] == 0x20000000);
	pvr_vdm_numbers(w, &n);
	CHECK(w[0] == 6 && w[1] == 7 && w[2] == 2 && w[3] == 9);
	pvr_vdm_indexed(w, &x, &n, -8);
	CHECK(w[0] == 0x378000 && w[1] == 0x80 && w[2] == 24 && w[3] == 1);
	CHECK(w[4] == 6 && w[5] == 7 && w[6] == 2 && w[7] == 0xfffffff8 && w[8] == 9);
	pvr_vdm_entry(w, 0x2000, 14);
	CHECK(w[0] == 0x400 && w[1] == 14);
	pvr_vdm_count(w, 3);
	CHECK(w[0] == 0 && w[1] == 0 && w[2] == 3 && w[3] == 0);
	pvr_vdm_root(w, 0x80003b71b0ull, 0x80003b71c0ull);
	CHECK(w[0] == 0x76e36 && w[1] == 0x2010 && w[2] == 0x3b71c0 && w[3] == 0x10080 && (w[4] | w[5] | w[6] | w[7]) == 0);
}

/* counts the stock driver was asked for one by one; the rows between them say the same */
static void
test_batches(void)
{
	static const struct pvr_batch some[] = {
		{ 5, 30, 63 }, { 7, 25, 63 }, { 8, 23, 63 }, { 12, 18, 63 }, { 14, 16, 63 }, { 15, 15, 59 }, { 16, 14, 55 },
		{ 18, 13, 51 }, { 20, 12, 47 }, { 24, 10, 39 }, { 26, 9, 63 }, { 28, 9, 35 }, { 32, 8, 31 }, { 36, 7, 55 },
		{ 37, 7, 27 }, { 40, 6, 47 }, { 44, 6, 23 }, { 48, 5, 39 }, { 53, 5, 19 }, { 60, 4, 31 }, { 68, 4, 15 },
		{ 72, 3, 59 }, { 76, 3, 47 }, { 81, 3, 23 }, { 92, 3, 11 }, { 98, 2, 63 }, { 100, 2, 47 }, { 108, 2, 39 },
		{ 116, 2, 31 }, { 124, 2, 15 }, { 127, 2, 15 },
	};
	uint32_t before = 30;

	for (uint32_t i = 0; i < COUNT(some); i++) {
		const struct pvr_batch b = pvr_vdm_batch(some[i].outputs);

		CHECK(b.remembered == some[i].remembered && b.together == some[i].together);
	}
	for (uint32_t n = PVR_VDM_OUTPUTS_FEWEST + 1; n <= PVR_VDM_OUTPUTS_MOST; n++) {
		const struct pvr_batch b = pvr_vdm_batch(n);

		CHECK(b.remembered >= 2 && b.remembered <= before && (b.together & 3) == 3);
		before = b.remembered;
	}
}

static void
test_launches(void)
{
	uint32_t w[PVR_ITERATES_WORDS];
	struct pvr_piece p;
	const struct pvr_load loads[PVR_LOADS_MOST] = { { 0x80003b5000ull, 0, 64 }, { 0x80003b5110ull, 64, 1 }, { 0x9012345678ull, 65, 7 },
		{ 0x9112345678ull, 72, 64 }, { 0x9212345678ull, 136, 64 }, { 0x9312345678ull, 200, 64 }, { 0x9412345678ull, 264, 64 },
		{ 0x9512345678ull, 328, 3 } };
	static const uint32_t one[] = { 0x3b5000, 0x80, 0x90000040, 0, 0xf4001000 };
	static const uint32_t two[] = { 0x3b5000, 0x80, 0x10000040, 0x90080001, 0x3b5110, 0x80, 0, 0, 0xf0001000, 0xf4001810 };
	static const uint32_t three[] = { 0x3b5000, 0x80, 0x10000040, 0x10080001, 0x3b5110, 0x80, 0x12345678, 0x90, 0x90082007, 0, 0, 0,
		0xf0001000, 0xf0001810, 0xf4004018 };
	static const uint32_t vertex[] = { 0x80000043, 0, 0x4124a0, 4, 0xf0002301, 0xfc00281a };
	static const uint32_t bases[] = { 0x43, 0, 0x4124a0, 2, 0x8000040c, 0, 0, 0, 0xf0002301, 0xf0004001, 0xfc00281a };
	static const uint32_t fragment[] = { 0x4124c0, 9, 0, 0, 0, 0, 0, 0, 0xf4001002 };

	for (uint32_t n = 1; n <= PVR_LOADS_MOST; n++) {
		uint32_t code[PVR_SHARED_CODE_WORDS];
		const uint32_t *want = n == 1 ? one : n == 2 ? two : three, at = (pvr_shared_data_words(n) + 3) & ~3u;

		memset(w, 0, sizeof(w));
		CHECK(pvr_shared_data(w, loads, n) == pvr_shared_data_words(n) && pvr_shared_data_words(n) <= PVR_SHARED_DATA_WORDS);
		CHECK(pvr_shared_code(code, n) == n);
		if (n <= 3) {
			same("loads", w, at, want, at);
			same("loads' code", code, n, &want[at], n);
		}
		/* none over another, and each found by its own instruction */
		for (uint32_t i = 0; i < n; i++) {
			CHECK(w[pvr_shared_address(i)] == (uint32_t)loads[i].va && w[pvr_shared_address(i) + 1] == loads[i].va >> 32);
			CHECK((w[pvr_shared_control(i)] & 0xffffff) == (loads[i].first << 13 | loads[i].count));
			CHECK(w[pvr_shared_control(i)] >> 31 == (i + 1 == n));
		}
	}

	p = pvr_vertex_piece(w, 0x1049280, 3, false);
	CHECK(p.data_words == 4 && pvr_vertex_inputs(false) == 2);
	same("a vertex", w, p.words, vertex, COUNT(vertex));
	p = pvr_vertex_piece(w, 0x1049280, 1, true);
	CHECK(p.data_words == 5 && pvr_vertex_inputs(true) == 4);
	same("a vertex with the draw's numbers", w, p.words, bases, COUNT(bases));
	p = pvr_fragment_piece(w, 0x1049300, 7, true);
	same("a fragment", w, p.words, fragment, COUNT(fragment));
	p = pvr_background_piece(w, 0x1049300, 7, false, 0x3);
	CHECK(w[1] == (0x30000u | 8) && p.words == COUNT(fragment) && w[8] == fragment[8]);

	for (uint32_t i = 0; i < COUNT(iterate_rows); i++) {
		p = pvr_iterate_piece(w, iterate_rows[i].step, iterate_rows[i].steps);
		CHECK(p.data_words == 2 * iterate_rows[i].steps);
		same("coefficients", w, p.words, iterate_rows[i].w, iterate_rows[i].n);
	}
}

static void
test_records(void)
{
	static const struct { struct pvr_record r; uint32_t w[PVR_RECORD_WORDS]; } rows[] = {
		{ { .launch = 0x1d700, .iterate = 0x1d780, .iterate_data_words = 4, .coefficients = 5 }, { 0x1d70, 0, 0x400900, 0x1d780 } },
		{ { .launch = 0x1d700 }, { 0x1d70, 0, 0x100, 0 } },
		{ { .launch = 0x1d700, .iterate = 0x1d780, .iterate_data_words = 10, .coefficients = 17 }, { 0x1d70, 0, 0xc01500, 0x1d780 } },
		{ { .launch = 0x1d700, .iterate = 0x1d780, .iterate_data_words = 14, .coefficients = 19 }, { 0x1d70, 0, 0x1001500, 0x1d780 } },
		{ { .launch = 0x1d780, .iterate = 0x1d880, .iterate_data_words = 8, .coefficients = 5, .decides = true }, { 0x1d78, 0, 0x800a00, 0x1d880 } },
		{ { .launch = 0x1d780, .iterate = 0x1d880, .iterate_data_words = 8, .coefficients = 5, .decides = true, .many = true },
		  { 0x1d78, 0, 0x800a00, 0x1d880 } },
		{ { .launch = 0x1d700, .iterate = 0x1d780, .iterate_data_words = 4, .coefficients = 5, .many = true }, { 0x1d70, 0, 0x400800, 0x1d780 } },
		{ { .launch = 0x1d700, .shared_code = 0x1d70, .shared_data_words = 3, .shared_registers = 16, .iterate = 0x1d800,
		  .iterate_data_words = 4, .coefficients = 5 }, { 0x80001d70, 0x1d7, 0x8400901, 0x1d800 } },
		{ { .launch = 0x1d780, .shared_code = 0x1d80, .shared_data_words = 6, .shared_registers = 65, .iterate = 0x1d880,
		  .iterate_data_words = 4, .coefficients = 5, .vertex_shares = true }, { 0x1d78, 0x1d8, 0x10400902, 0x1d880 } },
	};
	uint32_t w[PVR_RECORD_WORDS];

	for (uint32_t i = 0; i < COUNT(rows); i++) {
		pvr_record_make(w, &rows[i].r);
		same("a record", w, PVR_RECORD_WORDS, rows[i].w, PVR_RECORD_WORDS);
	}
}

static void
test_tile_ends(void)
{
	uint32_t w[PVR_TILE_END_WORDS];

	for (uint32_t i = 0; i < COUNT(end_rows); i++) {
		same(end_rows[i].name, w, pvr_tile_end(w, end_rows[i].store, end_rows[i].stores), end_rows[i].w, end_rows[i].n);
	}
}

static void
test_passes(void)
{
	uint32_t got[PVR_FRAGMENT_WORDS], want[PVR_FRAGMENT_WORDS];
	static const struct { uint8_t samples_log2, words; uint32_t w; } at_once[] = {
		{ 0, 1, 0x47540 }, { 0, 2, 0x47540 }, { 0, 4, 0x47540 }, { 0, 5, 0x37540 }, { 1, 1, 0x47540 }, { 1, 2, 0x47540 },
		{ 1, 4, 0x37540 }, { 1, 5, 0x17540 }, { 2, 2, 0x47540 }, { 2, 4, 0x37540 }, { 2, 5, 0x17540 }, { 3, 1, 0x47540 },
		{ 3, 2, 0x47540 }, { 3, 4, 0x37540 }, { 3, 5, 0x17540 },
	};

	for (uint32_t i = 0; i < COUNT(at_once); i++) {
		const struct pvr_pass p = { .width = 128, .height = 96, .samples_log2 = at_once[i].samples_log2,
			.pixel_words = at_once[i].words, .everywhere = true };

		pvr_pass_fragment(got, &p);
		CHECK(got[0x13] == at_once[i].w && got[0x14] == at_once[i].w);
	}
	for (uint32_t i = 0; i < COUNT(pass_rows); i++) {
		struct pvr_pass p = pass_rows[i].pass;

		p.spill.images = p.pixel_words != 0 && p.end.images == 0 ? 1 : p.end.images;

		for (uint32_t k = 0; k < p.end.images; k++) {
			pvr_target_image(p.end.image[k], &pass_rows[i].store[k], p.width, p.height);
		}
		CHECK(pvr_pass_valid(&p));
		memset(want, 0, sizeof(want));
		for (uint32_t k = 0; k < pass_rows[i].n_geometry; k++) {
			want[pass_rows[i].geometry[2 * k]] = pass_rows[i].geometry[2 * k + 1];
		}
		pvr_pass_geometry(got, &p);
		same(pass_rows[i].name, got, PVR_GEOMETRY_WORDS, want, PVR_GEOMETRY_WORDS);
		memset(want, 0, sizeof(want));
		for (uint32_t k = 0; k < pass_rows[i].n_fragment; k++) {
			want[pass_rows[i].fragment[2 * k]] = pass_rows[i].fragment[2 * k + 1];
		}
		pvr_pass_fragment(got, &p);
		same(pass_rows[i].name, got, PVR_FRAGMENT_WORDS, want, PVR_FRAGMENT_WORDS);
	}
}

/* what is stored when a picture is too large for the core's lists, and is not stored at the end: a second command with
 * these words changed, measured for a pass with and without a depth that is kept */
static void
test_spills(void)
{
	const struct pvr_store store = { .swizzle = { 0, 1, 2, 3 } };
	struct pvr_pass p = { .width = 128, .height = 96, .pixel_words = 1, .end.program = 0x1f040, .spill.program = 0x1d800, .spill.images = 1,
		.depth = { .depth = { true, false, false }, .stencil = { true, false, false }, .va = 0x9000000000ull } };
	uint32_t end[PVR_FRAGMENT_WORDS], spill[PVR_FRAGMENT_WORDS];

	pvr_target_image(p.spill.image[0], &store, 128, 96);
	pvr_pass_fragment(end, &p);
	pvr_pass_fragment_spill(spill, &p);
	CHECK(end[0x18] == 0x400001 && end[0x88] == 0x80180 && end[0x15] == 0x1f040 && (end[0x3e] | end[0x40] | end[0x41]) == 0);
	p.atomics = true;
	pvr_pass_fragment(spill, &p);
	CHECK(spill[0x88] == 0x80188);                                  /* measured: this bit and no other */
	p.atomics = false;
	pvr_pass_fragment_spill(spill, &p);
	CHECK(spill[0x18] == 0x3001 && spill[0x88] == 0x80180 && spill[0x15] == 0x1d800);
	CHECK(end[0x13] == 0x47500 && spill[0x13] == 0x47540 && spill[0x14] == 0x47540);        /* empty tiles, which `end` leaves out */
	CHECK(spill[0x3e] == 0xe75a2100 && spill[0x40] == 0x5f && spill[0x41] == 0x7f);
	for (uint32_t i = 0; i < PVR_FRAGMENT_WORDS; i++) {
		CHECK(end[i] == spill[i] || i == 0x13 || i == 0x14 || i == 0x15 || i == 0x18 || (i >= 0x3e && i < 0x3e + PVR_IMAGE_JOB_WORDS));
	}
}

/* a picture on the corner of images that are larger, measured with one of 512 x 256: the order of the pixels is the
 * image's, how much is stored the picture's */
static void
test_corners(void)
{
	const struct pvr_store store = { .swizzle = { 0, 1, 2, 3 }, .width = 512, .height = 256 };
	struct pvr_pass p = { .width = 128, .height = 96, .pixel_words = 1, .end.images = 1, .depth = { .depth = { true, false, true },
		.va = 0x9000000000ull, .width = 512, .height = 256 } };
	uint32_t w[PVR_FRAGMENT_WORDS];

	pvr_target_image(p.end.image[0], &store, 128, 96);
	pvr_pass_fragment(w, &p);
	CHECK(w[0x3e] == 0x95a2100 && w[0x3f] == 1 && w[0x40] == 0x5f && w[0x41] == 0x7f && w[0x43] == 0x1ff);
	CHECK(w[0x38] == 0x9400000 && w[0x39] == 1 && w[0x3a] == 0x5f && w[0x3b] == 0x7f);
}

/* what shaders with memory of their own were measured to get: two sizes, each of them for either half of the picture */
static void
test_scratch(void)
{
	const struct pvr_pass p = { .width = 128, .height = 96, .vertex_scratch = 800, .fragment_scratch = 1200 };
	uint32_t w[PVR_FRAGMENT_WORDS];

	CHECK(pvr_pass_valid(&p));
	pvr_pass_geometry(w, &p);
	CHECK(w[0x26] == 20 && w[0x27] == 800);
	pvr_pass_fragment(w, &p);
	CHECK(w[0x8c] == 13 && w[0x8d] == 1200);
}

/* the kernel has no floats: its division is right for every side a picture can have */
static void
test_floats(void)
{
	for (uint32_t side = 1; side <= PVR_PASS_SIDE_MOST; side++) {
		union { float f; uint32_t u; } a = { .f = 0x89309cp-25f / (float)side }, b = { .f = 0xddb3d9p-23f / (float)side };
		union { float f; uint32_t u; } c = { .f = (float)(0xaed9e85dp-28 * side) };

		CHECK(pvr_pass_float(0x89309cu, side, 25) == a.u);
		CHECK(pvr_pass_float(0xddb3d9u, side, 23) == b.u);
		CHECK(pvr_pass_float(0xaed9e85dull * side, 1, 28) == c.u);
	}
	/* just between two floats: to the even one. All ones and a little more: the next power of two */
	CHECK(pvr_pass_float(0x1000001, 1, 0) == 0x4b800000 && pvr_pass_float(0x1000003, 1, 0) == 0x4b800002);
	CHECK(pvr_pass_float(0x1ffffff, 1, 0) == 0x4c000000 && pvr_pass_float(1, 1, 0) == 0x3f800000);
}

static void
test_refusals(void)
{
	const struct pvr_pass good = { .width = 1, .height = 8192, .samples_log2 = 3, .pixel_words = 8, .end.images = 8 };
	struct pvr_pass p = good;

	CHECK(pvr_pass_valid(&p));
#define REFUSED(field, value) do { p = good; p.field = value; CHECK(!pvr_pass_valid(&p)); } while (0)
	REFUSED(width, 0);
	REFUSED(width, 8193);
	REFUSED(height, 0);
	REFUSED(height, 8193);
	REFUSED(samples_log2, 4);
	REFUSED(pixel_words, 9);
	REFUSED(end.images, 9);
	REFUSED(spill.images, 9);
	/* scratch comes in sixteens, no less than the stock driver's least and no more than a cluster has for 128 */
	REFUSED(vertex_scratch, 600);
	REFUSED(vertex_scratch, 16400);
	REFUSED(fragment_scratch, 16);
	REFUSED(fragment_scratch, 600);
}

int
main(void)
{
	test_states();
	test_lists();
	test_list_memory();
	test_batches();
	test_launches();
	test_records();
	test_tile_ends();
	test_passes();
	test_spills();
	test_corners();
	test_scratch();
	test_floats();
	test_refusals();
	printf("pvr_graphics_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
