/* SPDX-License-Identifier: MIT-0 */
/* What only vertices and fragments do (compiler/sim/pvr_sim_graphics.c): inputs, slopes, results, a pixel's storage. */
#include "pvr_sim_test.h"
#include "pvr_make_graphics.h"

static uint32_t
bits(float f)
{
	uint32_t u;

	memcpy(&u, &f, sizeof(u));
	return u;
}

/* the end behind the counters of both kinds */
static void
finish(uint32_t fine, uint32_t sync)
{
	put_with(pvr_make_flow(PVR_FLOW_END), PVR_ISSUE_NONE, fine, sync);
}

static uint32_t coefficients[4][3];
static uint32_t pixel[4];

/* the pixel at 2, 1: 1 / w is 0.5 there, coefficient 1 is 10 x + 100 y + 1 = 176, the others only have a number each */
static void
fragment(unsigned n, const uint32_t *values)
{
	const uint32_t is[4][3] = { { bits(0.125f), bits(0.0f), bits(0.1875f) }, { bits(10.0f), bits(100.0f), bits(1.0f) }, { 11, 22, 33 }, { 44, 55, 66 } };

	start(n, values);
	memcpy(coefficients, is, sizeof(is));
	pvr_sim_give(&sim.special[PVR_SPECIAL_X], bits(2.5f));
	pvr_sim_give(&sim.special[PVR_SPECIAL_Y], bits(1.5f));
	pvr_sim_give(&sim.special[PVR_SPECIAL_SAMPLES], 1);
	sim.coefficient = (const uint32_t (*)[3])coefficients;
	sim.coefficients = 4;
	sim.pixel = pixel;
	sim.pixel_words = 4;
}

static void
test_inputs(void)
{
	fragment(0, NULL);
	put_with(pvr_make_varying(1, temp(1), 1, PVR_PERSPECTIVE_NONE, 0), PVR_ISSUE_FINE2, 0, 0);
	put_with(pvr_make_varying(1, temp(2), 1, PVR_PERSPECTIVE_ONE, 0), PVR_ISSUE_FINE2, 0, 0);
	put_with(pvr_make_plane(temp(3), 2, PVR_PLANE_X), PVR_ISSUE_FINE0, 0, 0);
	put_with(pvr_make_plane(temp(4), 3, PVR_PLANE_AT), PVR_ISSUE_FINE0, 0, 0);
	put_with(pvr_make_place(temp(6)), PVR_ISSUE_SYNC0, 0, 0);
	finish(5, 1);
	CHECK(run() && sim.temp[1].value == bits(176.0f) && sim.temp[2].value == bits(352.0f) && sim.temp[3].value == 11 && sim.temp[4].value == 66);
	CHECK(sim.temp[6].value == bits(2.5f) && sim.temp[7].value == bits(1.5f));
	fragment(0, NULL);
	put(pvr_make_varying(2, temp(1), 3, PVR_PERSPECTIVE_NONE, 0));
	stops("a coefficient that nobody gave");
	fragment(0, NULL);
	put_with(pvr_make_varying(1, temp(1), 1, PVR_PERSPECTIVE_NONE, 0), PVR_ISSUE_FINE2, 0, 0);
	put(pvr_make_move(temp(2), temp(1)));
	stops("before its result was waited for");
}

/* temporary 0 is 1, 3, 7 and 13 from pixel to pixel */
static void
test_slopes(void)
{
	static const float values[4] = { 1.0f, 3.0f, 7.0f, 13.0f }, right[4] = { 2, 2, 6, 6 }, down[4] = { 6, 10, 6, 10 };
	static struct pvr_sim quad[4];

	fragment(0, NULL);
	put(pvr_make_slope(PVR_FLOAT_DDX, temp(1), temp(0)));
	put_with(pvr_make_slope(PVR_FLOAT_DDY, temp(2), temp(0)), PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	for (unsigned i = 0; i < 4; i++) {
		quad[i] = sim;
		pvr_sim_give(&quad[i].temp[0], bits(values[i]));
	}
	CHECK(pvr_sim_run_task(quad, 4, program, program_words));
	for (unsigned i = 0; i < 4; i++) {
		CHECK(quad[i].temp[1].value == bits(right[i]) && quad[i].temp[2].value == bits(down[i]));
	}
	/* the lower two do not go on, and the first of them has nothing there */
	for (unsigned loose = 0; loose < 2; loose++) {
		for (unsigned i = 0; i < 4; i++) {
			quad[i] = sim;
			quad[i].loose = loose != 0;
			quad[i].level = i / 2;
			if (i != 2) {
				pvr_sim_give(&quad[i].temp[0], bits(values[i]));
			}
		}
		/* and nobody has them go on again before the end */
		CHECK(!pvr_sim_run_task(quad, 4, program, program_words));
		CHECK(strstr(quad[0].wrong, loose != 0 ? "held up elsewhere" : "do not all go on") != NULL);
	}
	CHECK(quad[0].temp[1].value == bits(2) && quad[0].temp[2].value == bits(-1) && quad[1].temp[2].value == bits(10));
	fragment(1, (const uint32_t[1]){ 0 });
	put(pvr_make_slope(PVR_FLOAT_DDX, temp(1), temp(0)));
	stops("a slope without the pixels around");
}

static void
test_vertex(void)
{
	start(2, (const uint32_t[2]){ 70, 71 });
	put_with(pvr_make_word(0, temp(0), false), PVR_ISSUE_FINE2, 0, 0);
	put_with(pvr_make_word(1, temp(1), true), PVR_ISSUE_FINE2, 0, 0);
	finish(4, 0);
	CHECK(run() && sim.results == 2 && sim.last && sim.result[0] == 70 && sim.result[1] == 71);
	start(1, (const uint32_t[1]){ 70 });
	put_with(pvr_make_word(1, temp(0), true), PVR_ISSUE_FINE2, 0, 0);
	stops("not given one after the other");
	start(1, (const uint32_t[1]){ 70 });
	put_with(pvr_make_word(0, temp(0), true), PVR_ISSUE_FINE2, 0, 0);
	put_with(pvr_make_word(1, temp(0), true), PVR_ISSUE_FINE2, 0, 0);
	stops("a result behind the last one");
	start(1, (const uint32_t[1]){ 70 });
	put_with(pvr_make_word(0, temp(0), false), PVR_ISSUE_FINE2, 0, 0);
	finish(4, 0);
	stops("the end without a last result");
}

/* temporary 0 says whether it is there */
static void
fragment_says(uint32_t there, bool order)
{
	fragment(4, (const uint32_t[4]){ there, bits(0.75f), 0x3c003800, 0x34003a00 });
	if (order) {
		put(pvr_make_order(PVR_ORDER_RESULT));
		put(pvr_make_order(PVR_ORDER_PIXEL));
	}
	put_with(pvr_make_integer_compare(PVR_COMPARE_ZERO, PVR_TYPE_U32, temp(0), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
	put_with(pvr_make_fragment(false, temp(1), PVR_NOWHERE), PVR_ISSUE_FINE1, 2, 1);
}

static struct pvr_instruction
last(struct pvr_instruction in)
{
	in.field[PVR_LAST] = 1;
	return in;
}

static void
test_result(void)
{
	for (uint32_t there = 0; there < 2; there++) {
		memset(pixel, 0x55, sizeof(pixel));
		fragment_says(there, true);
		put_with(last(pvr_make_pixel(PVR_PIXEL_UNORM8, 4, 1, temp(2), true)), PVR_ISSUE_FINE0, 0, 0);
		finish(5, 0);
		CHECK(run() && sim.told && sim.kept == there && sim.gave == PVR_RESULT_DEPTH && sim.depth == bits(0.75f));
		/* a half, 1, 3/4 and a quarter as bytes */
		CHECK(pixel[1] == (there != 0 ? 0x40bfff80 : 0x55555555) && pixel[0] == 0x55555555 && pixel[2] == 0x55555555);
	}
	fragment_says(1, false);
	stops("a fragment's result before it is its turn");
	fragment_says(1, true);
	put_with(pvr_make_fragment(false, PVR_NOWHERE, PVR_NOWHERE), PVR_ISSUE_FINE1, 2, 1);
	stops("a fragment's result twice");
	fragment(1, (const uint32_t[1]){ 1 });
	put(pvr_make_order(PVR_ORDER_RESULT));
	put_with(pvr_make_integer_compare(PVR_COMPARE_ZERO, PVR_TYPE_U32, temp(0), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
	put_with(pvr_make_fragment(false, PVR_NOWHERE, PVR_NOWHERE), PVR_ISSUE_FINE1, 0, 1);
	finish(2, 0);
	stops("a fragment's result that does not wait for itself");
	fragment(2, (const uint32_t[2]){ 0, 0 });
	put_with(pvr_make_pixel(PVR_PIXEL_UNORM8, 4, 1, temp(0), true), PVR_ISSUE_FINE0, 0, 0);
	stops("a pixel's colours before it is its turn");
	fragment(2, (const uint32_t[2]){ 0, 0 });
	put(pvr_make_order(PVR_ORDER_PIXEL));
	put_with(pvr_make_pixel(PVR_PIXEL_HALVES, 4, 3, temp(0), true), PVR_ISSUE_FINE0, 0, 0);
	stops("a colour outside of the pixel's storage");
	fragment(2, (const uint32_t[2]){ 0, 0 });
	put(pvr_make_order(PVR_ORDER_PIXEL));
	put_with(pvr_make_pixel(PVR_PIXEL_HALVES, 4, 2, temp(0), true), PVR_ISSUE_FINE0, 0, 0);
	finish(1, 0);
	stops("the end without a last");
}

static void
test_load(void)
{
	pixel[0] = 0xff330066;
	pixel[1] = 0x12345678;
	fragment(0, NULL);
	put(pvr_make_order(PVR_ORDER_PIXEL));
	put_with(pvr_make_pixel_load(temp(2), PVR_PIXEL_UNORM8, 0), PVR_ISSUE_FINE0, 0, 0);
	put_with(pvr_make_pixel_load(temp(4), PVR_PIXEL_HALVES, 0), PVR_ISSUE_FINE0, 0, 0);
	finish(1, 0);
	CHECK(run() && sim.temp[4].value == 0xff330066 && sim.temp[5].value == 0x12345678);
	/* 0.4, 0, 0.2 and 1 */
	CHECK(sim.temp[2].value == 0x00003666 && sim.temp[3].value == 0x3c003266);
}

/* a half of red and alpha 1 / 4 on a pixel of 1, 0, 1, 7 / 8 and the constant 1 / 2: in halves, `srgb`: kept between 0 and 1 */
static void
blend(struct pvr_blended how, uint32_t want, uint32_t want_more)
{
	pixel[0] = 0x00003c00;
	pixel[1] = 0x3b003c00;
	fragment(2, (const uint32_t[2]){ 0x00003800, 0x34000000 });
	pvr_sim_give(&sim.shared[6], 0x38003800);
	pvr_sim_give(&sim.shared[7], 0x38003800);
	put(pvr_make_order(PVR_ORDER_PIXEL));
	put_with(last(pvr_make_blended(pvr_make_pixel(PVR_PIXEL_HALVES, 4, 0, temp(0), true), &how, shared(6))), PVR_ISSUE_FINE0, 0, 0);
	finish(1, 0);
	CHECK(run() && pixel[0] == want && pixel[1] == want_more);
}

static void
test_blend(void)
{
	/* over: 1/4 of 1/2 and 3/4 of 1; alpha 1/4 + 3/4 of 7/8 */
	blend((struct pvr_blended){ PVR_BLEND_ADD, PVR_BLEND_ADD, PVR_BLEND_SRC_ALPHA, PVR_BLEND_NOT_SRC_ALPHA, PVR_ALPHA_ONE, PVR_ALPHA_NOT_SRC_ALPHA, false },
	    0x00003b00, 0x3b403a00);
	/* the new one less the old one: 1/2 - 1, 0, -1; with sRGB nothing is below 0 */
	blend((struct pvr_blended){ PVR_BLEND_SUBTRACT, PVR_BLEND_ADD, PVR_BLEND_ONE, PVR_BLEND_ONE, PVR_ALPHA_ONE, PVR_ALPHA_ZERO, false }, 0x0000b800, 0x3400bc00);
	blend((struct pvr_blended){ PVR_BLEND_SUBTRACT, PVR_BLEND_ADD, PVR_BLEND_ONE, PVR_BLEND_ONE, PVR_ALPHA_ONE, PVR_ALPHA_ZERO, true }, 0, 0x34000000);
	/* the old one less the new one, half of each */
	blend((struct pvr_blended){ PVR_BLEND_FROM, PVR_BLEND_FROM, PVR_BLEND_CONST, PVR_BLEND_CONST, PVR_ALPHA_CONST_ALPHA, PVR_ALPHA_CONST_ALPHA, false },
	    0x00003400, 0x35003800);
	/* the least and the most */
	blend((struct pvr_blended){ PVR_BLEND_LEAST, PVR_BLEND_MOST, PVR_BLEND_ONE, PVR_BLEND_ONE, PVR_ALPHA_ONE, PVR_ALPHA_ONE, false }, 0x00003800, 0x3b000000);
	/* the least of alpha and what is left to 1 */
	blend((struct pvr_blended){ PVR_BLEND_ADD, PVR_BLEND_ADD, PVR_BLEND_SRC_ALPHA_SATURATED, PVR_BLEND_ZERO, PVR_ALPHA_ZERO, PVR_ALPHA_ONE, false },
	    0x00002c00, 0x3b000000);
	fragment(2, (const uint32_t[2]){ 0, 0 });
	put(pvr_make_order(PVR_ORDER_PIXEL));
	put(pvr_make_blended(pvr_make_pixel(PVR_PIXEL_HALVES, 4, 0, temp(0), true),
	    &(struct pvr_blended){ PVR_BLEND_LEAST, PVR_BLEND_ADD, PVR_BLEND_SRC, PVR_BLEND_ONE, PVR_ALPHA_ONE, PVR_ALPHA_ONE, false }, shared(0)));
	stops("the least or most of two colours with factors");
	/* one of three components has no alpha to ask for */
	fragment(2, (const uint32_t[2]){ 0, 0 });
	put(pvr_make_order(PVR_ORDER_PIXEL));
	put(pvr_make_blended(pvr_make_pixel(PVR_PIXEL_UNORM8, 3, 0, temp(0), true),
	    &(struct pvr_blended){ PVR_BLEND_ADD, PVR_BLEND_ADD, PVR_BLEND_DST_ALPHA, PVR_BLEND_ONE, PVR_ALPHA_ONE, PVR_ALPHA_ONE, false }, shared(0)));
	stops("with an alpha that is not there");
}

void
test_graphics(void)
{
	test_inputs();
	test_slopes();
	test_vertex();
	test_result();
	test_load();
	test_blend();
}
