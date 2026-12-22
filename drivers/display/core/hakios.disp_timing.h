/* SPDX-License-Identifier: MIT-0 */
/*
 * The display core's timing arithmetic, apart from the kernel so that a host test can hold it (tools/disp_timing_test.c,
 * tools/disp-timing-test.sh): a refresh rate as a period, a mode's pixel clock, a measured interval between two of the
 * panel's tearing-effect pulses as one of the rates the panel has (or as none), a filter that takes a rate only once
 * several intervals in a row agree, and whether a frame of a compressed picture fits the DSI link at a rate. Plain C, no
 * kernel header (a codec: tools/arch-layers.conf). Nothing here knows a SoC or a panel: the Galaxy S9's DECON and the
 * Pixel 10's DC9x00 are both held to it through hakios.disp_core.h.
 */
#ifndef HAKIOS_DISP_TIMING_H
#define HAKIOS_DISP_TIMING_H

#include <stdbool.h>
#include <stdint.h>

#define DISP_NS_PER_SEC         1000000000ull
#define DISP_HZ_MIN             1u
#define DISP_HZ_MAX             240u
/* a measured period is a rate's when it is within one eighth of that rate's period: 60 Hz takes 14.58-18.75 ms and 120 Hz
 * 7.29-9.37 ms, which do not meet, and a pulse missed (twice the period) is neither */
#define DISP_HZ_TOLERANCE_DIV   8u
#define DISP_HZ_AGREE           3u              /* intervals in a row that have to name one rate before it is taken */

/* a refresh rate's period in nanoseconds, rounded to nearest; 0 for a rate no panel has */
static inline uint32_t
disp_period_ns(uint32_t hz)
{
	if (hz < DISP_HZ_MIN || hz > DISP_HZ_MAX) {
		return 0;
	}
	return (uint32_t)((DISP_NS_PER_SEC + hz / 2u) / hz);
}

/* a mode's pixel clock in Hz: every pixel of the total raster, blanking included, once a refresh */
static inline uint64_t
disp_pixel_clock_hz(uint32_t htotal, uint32_t vtotal, uint32_t hz)
{
	return (uint64_t)htotal * vtotal * hz;
}

/* which of `count` rates a measured period is (the first whose window holds it), or 0 */
static inline uint32_t
disp_classify_hz(uint64_t period_ns, const uint32_t *rates, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		uint64_t want = disp_period_ns(rates[i]);
		uint64_t slack = want / DISP_HZ_TOLERANCE_DIV;

		if (want != 0 && period_ns >= want - slack && period_ns <= want + slack) {
			return rates[i];
		}
	}
	return 0;
}

/* the rate the pulses have been arriving at: taken once DISP_HZ_AGREE intervals in a row name it, kept until as many in a
 * row name another. An interval that is no rate's (a missed pulse, a stall) breaks a run and changes nothing. */
struct disp_rate_filter {
	uint32_t hz;                    /* the rate taken; 0 until one is */
	uint32_t candidate, run;
};

static inline uint32_t
disp_rate_filter_add(struct disp_rate_filter *f, uint64_t interval_ns, const uint32_t *rates, uint32_t count)
{
	uint32_t hz = disp_classify_hz(interval_ns, rates, count);

	if (hz == 0) {
		f->candidate = 0;
		f->run = 0;
		return f->hz;
	}
	if (hz != f->candidate) {
		f->candidate = hz;
		f->run = 0;
	}
	if (f->run < DISP_HZ_AGREE) {
		f->run++;
	}
	if (f->run >= DISP_HZ_AGREE) {
		f->hz = hz;
	}
	return f->hz;
}

/*
 * Does a frame fit the DSI link at this rate? A command-mode panel is sent the whole compressed picture every frame:
 * width x height x bits a pixel (in sixteenths, as a DSC configuration holds it: 128 is 8 bits), `hz` times a second,
 * over `lanes` lanes of `mbps` megabits each. A tenth of the link is kept for packet headers, the low-power turnarounds
 * and the commands between frames.
 */
static inline bool
disp_dsi_fits(uint32_t width, uint32_t height, uint32_t bpp_x16, uint32_t hz, uint32_t mbps, uint32_t lanes)
{
	uint64_t need = (uint64_t)width * height * bpp_x16 / 16u * hz;
	uint64_t have = (uint64_t)mbps * 1000000ull * lanes;

	if (width == 0 || height == 0 || bpp_x16 == 0 || hz == 0 || have == 0) {
		return false;
	}
	return need <= have - have / 10u;
}

#endif /* HAKIOS_DISP_TIMING_H */
