// SPDX-License-Identifier: MIT-0
/*
 * drivers/display/core/hakios.disp_timing.h on a computer (tools/disp-timing-test.sh, under the sanitizers). The checks
 * restate the numbers (a 60 Hz period is 16 666 667 ns; the Pixel 10's panel is 1080 x 2404 at 8 bits a pixel over four
 * lanes of 756 Mbit/s) instead of taking them from the header.
 */
#include <stdio.h>
#include "hakios.disp_timing.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static const uint32_t rates[] = { 120, 60 };

static void
periods(void)
{
	CHECK(disp_period_ns(60) == 16666667u, "60 Hz is 16 666 667 ns, rounded up");
	CHECK(disp_period_ns(120) == 8333333u, "120 Hz is 8 333 333 ns");
	CHECK(disp_period_ns(1) == 1000000000u, "1 Hz is a second");
	CHECK(disp_period_ns(240) == 4166667u, "240 Hz is the most");
	CHECK(disp_period_ns(0) == 0, "no rate, no period");
	CHECK(disp_period_ns(241) == 0, "a rate no panel has, no period");
	CHECK(disp_period_ns(0xffffffffu) == 0, "an absurd rate, no period");
	/* the Pixel 10's two panels: 1140 x 2450 and 1140 x 2455 in all */
	CHECK(disp_pixel_clock_hz(1140, 2450, 120) == 335160000ull, "the first panel's pixel clock at 120 Hz");
	CHECK(disp_pixel_clock_hz(1140, 2455, 60) == 167922000ull, "the second panel's pixel clock at 60 Hz");
	CHECK(disp_pixel_clock_hz(65535, 65535, 240) == 1030760694000ull, "the pixel clock does not wrap in 32 bits");
}

static void
classes(void)
{
	CHECK(disp_classify_hz(16666667, rates, 2) == 60, "16.67 ms is 60 Hz");
	CHECK(disp_classify_hz(8333333, rates, 2) == 120, "8.33 ms is 120 Hz");
	/* one eighth either way, to the nanosecond: 60 Hz takes 14 583 334 to 18 750 000, 120 Hz 7 291 667 to 9 374 999 */
	CHECK(disp_classify_hz(14583334, rates, 2) == 60 && disp_classify_hz(14583333, rates, 2) == 0, "60 Hz's short edge");
	CHECK(disp_classify_hz(18750000, rates, 2) == 60 && disp_classify_hz(18750001, rates, 2) == 0, "60 Hz's long edge");
	CHECK(disp_classify_hz(7291667, rates, 2) == 120 && disp_classify_hz(7291666, rates, 2) == 0, "120 Hz's short edge");
	CHECK(disp_classify_hz(9374999, rates, 2) == 120 && disp_classify_hz(9375000, rates, 2) == 0, "120 Hz's long edge");
	CHECK(disp_classify_hz(12000000, rates, 2) == 0, "12 ms is neither");
	CHECK(disp_classify_hz(33333333, rates, 2) == 0, "a 60 Hz pulse missed is neither");
	CHECK(disp_classify_hz(25000000, rates, 2) == 0, "three 120 Hz periods are neither");
	CHECK(disp_classify_hz(0, rates, 2) == 0, "no time is neither");
	CHECK(disp_classify_hz(8333333, rates, 0) == 0, "no rates, no rate");
	CHECK(disp_classify_hz(8333333, rates + 1, 1) == 0, "a panel with only 60 Hz does not have 120");
	static const uint32_t odd[] = { 500, 0, 60 };
	CHECK(disp_classify_hz(16666667, odd, 3) == 60 && disp_classify_hz(0, odd, 3) == 0, "a rate no panel has is passed over");
}

static void
filter(void)
{
	struct disp_rate_filter f = { 0 };

	CHECK(disp_rate_filter_add(&f, 8333333, rates, 2) == 0, "one interval is not a rate");
	CHECK(disp_rate_filter_add(&f, 8400000, rates, 2) == 0, "nor two");
	CHECK(disp_rate_filter_add(&f, 8300000, rates, 2) == 120, "three in a row are");
	CHECK(disp_rate_filter_add(&f, 16666667, rates, 2) == 120, "one interval of another rate changes nothing");
	CHECK(disp_rate_filter_add(&f, 16666667, rates, 2) == 120, "nor two");
	CHECK(disp_rate_filter_add(&f, 8333333, rates, 2) == 120 && f.run == 1, "and the run starts over at the old rate");
	CHECK(disp_rate_filter_add(&f, 16666667, rates, 2) == 120, "60: one");
	CHECK(disp_rate_filter_add(&f, 16666667, rates, 2) == 120, "60: two");
	CHECK(disp_rate_filter_add(&f, 16666667, rates, 2) == 60, "60: three, taken");
	for (int i = 0; i < 1000; i++) {
		(void)disp_rate_filter_add(&f, 16666667, rates, 2);
	}
	CHECK(f.hz == 60 && f.run == 3, "the run does not grow without end");

	/* a missed pulse in the middle of a run breaks it */
	f = (struct disp_rate_filter){ 0 };
	(void)disp_rate_filter_add(&f, 8333333, rates, 2);
	(void)disp_rate_filter_add(&f, 8333333, rates, 2);
	CHECK(disp_rate_filter_add(&f, 12000000, rates, 2) == 0 && f.run == 0, "an interval that is no rate's breaks the run");
	CHECK(disp_rate_filter_add(&f, 8333333, rates, 2) == 0, "so the next one does not finish it");
	(void)disp_rate_filter_add(&f, 8333333, rates, 2);
	CHECK(disp_rate_filter_add(&f, 8333333, rates, 2) == 120, "three more do");
	CHECK(disp_rate_filter_add(&f, 40000000, rates, 2) == 120, "and a stall after does not lose the rate");
}

static void
link(void)
{
	/* 1080 x 2404 at 8 bits: 20 770 560 bits a frame; four lanes of 756 Mbit/s less a tenth carry 2 721 600 000 a second */
	CHECK(disp_dsi_fits(1080, 2404, 128, 60, 756, 4), "the Pixel 10's panel fits at 60 Hz");
	CHECK(disp_dsi_fits(1080, 2404, 128, 120, 756, 4), "and at 120 Hz");
	CHECK(disp_dsi_fits(1080, 2404, 128, 131, 756, 4), "131 Hz is the most that fits");
	CHECK(!disp_dsi_fits(1080, 2404, 128, 132, 756, 4), "132 Hz does not, with the tenth kept");
	CHECK(!disp_dsi_fits(1080, 2404, 128, 120, 756, 3), "three lanes do not carry 120 Hz");
	CHECK(!disp_dsi_fits(1080, 2404, 384, 120, 756, 4), "nor four the uncompressed picture");
	CHECK(disp_dsi_fits(1080, 2404, 384, 43, 756, 4) && !disp_dsi_fits(1080, 2404, 384, 44, 756, 4), "which fits to 43 Hz");
	CHECK(!disp_dsi_fits(0, 2404, 128, 60, 756, 4) && !disp_dsi_fits(1080, 0, 128, 60, 756, 4), "no picture does not fit");
	CHECK(!disp_dsi_fits(1080, 2404, 0, 60, 756, 4) && !disp_dsi_fits(1080, 2404, 128, 0, 756, 4), "nor no bits, nor no rate");
	CHECK(!disp_dsi_fits(1080, 2404, 128, 60, 0, 4) && !disp_dsi_fits(1080, 2404, 128, 60, 756, 0), "nor over no link");
	CHECK(disp_dsi_fits(1, 1, 16, 1, 1, 1), "one bit a second fits a megabit");
	CHECK(disp_dsi_fits(1000, 900, 16, 1, 1, 1) && !disp_dsi_fits(1000, 901, 16, 1, 1, 1), "nine tenths of the link, to the bit");
}

int
main(void)
{
	periods();
	classes();
	filter();
	link();
	printf("disp-timing-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
