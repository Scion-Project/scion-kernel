/* SPDX-License-Identifier: MIT-0 */
/*
 * The software ISP's two loops (camera_isp.h: isp_ae(), isp_awb()): from a frame's levels, the exposure for the next ones and the
 * white balance. They were in camera_isp.c; the numbers that are one sensor's are in struct isp_loops now, and with
 * isp_loops_usual they do what they did, to the bit (tools/camera-loops-test.sh).
 */
#include <math.h>
#include <string.h>
#include "camera_isp.h"

#define WHITE           959             /* 1023 less the black level of 64 */

const struct isp_loops isp_loops_usual = {
	.lines_least = 4, .gain_first = 16, .digital_most = 4, .red_least = 0.5f, .red_most = 4, .blue_least = 0.5f, .blue_most = 4,
	.lux_first = 197, .near = 0, .patience = 0,
};

static const struct isp_loops *
loops(const struct isp *isp)
{
	return isp->loops != NULL ? isp->loops : &isp_loops_usual;
}

/*
 * What was asked is in the frame. A sensor whose gain goes in steps gives the nearest it has, never quite what was asked: `near'
 * of it is near enough. And one that never comes near, for a reason nobody thought of, is not waited for beyond `patience'
 * frames: the exposure would stop for good, and a picture too dark or too bright with it.
 */
static bool
arrived(struct isp *isp, const struct isp_loops *l, const struct hakios_camera_frame *f)
{
	const float off = fabsf((float)f->gain - (float)isp->asked_gain);

	if (f->exposure_lines == isp->asked_lines && off <= (float)isp->asked_gain * l->near) {
		isp->asked_waited = 0;
		return true;
	}
	if (l->patience == 0 || ++isp->asked_waited < l->patience) {
		return false;
	}
	isp->asked_waited = 0;
	return true;
}

/*
 * Green's mean towards 15 % of white, unless that would put 1 % of the picture into white. The
 * exposure, longest first: the frame's lines at the shortest frame, then gain to gain_first, then frames up
 * to max_frame_lines, then gain to the most; beyond that, digital gain (up to digital_most).
 */
bool
isp_ae(struct isp *isp, const struct hakios_camera_frame *f, const struct isp_stats *s, struct hakios_camera_command *c)
{
	double now = (double)f->exposure_lines * f->gain / f->gain_unity * isp->digital, ratio, want;
	double target = 0.15 * WHITE, mean = s->mean[1] * isp->digital > 0.5 ? s->mean[1] * isp->digital : 0.5;
	double bright = s->bright * isp->digital;
	uint32_t fast = f->frame_lines_min - f->margin, longest = isp->max_frame_lines ? isp->max_frame_lines : 2 * f->frame_lines_min;
	uint32_t lines, gain, frame_lines = 0;
	double digital = 1;
	const struct isp_loops *l = loops(isp);

	if (isp->asked && !arrived(isp, l, f)) {
		return false;                   /* (the last change not in the frames yet) */
	}
	/* (the measured levels are the sensor's: digital gain is applied to the picture only) */
	ratio = target / mean;
	if (bright * ratio > 0.9 * WHITE && bright > 0) {
		ratio = 0.9 * WHITE / bright > target / mean * 0.5 ? 0.9 * WHITE / bright : target / mean * 0.5;
	}
	ratio = ratio < 0.25 ? 0.25 : ratio > 4 ? 4 : ratio;
	if (ratio > 0.94 && ratio < 1.06) {
		return false;
	}
	want = now * pow(ratio, 0.7);
	if (want <= fast) {
		lines = want < l->lines_least ? l->lines_least : (uint32_t)want;
		gain = f->gain_unity;
	} else if (want <= (double)fast * l->gain_first) {
		lines = fast;
		gain = (uint32_t)(want / fast * f->gain_unity);
		/*
		 * (held to the sensor's most: a sensor whose most is under 16x -- 15.5x on two of them -- is held there by the
		 * kernel, and the frames' gain would never again be what was asked: the exposure would stop for good)
		 */
		gain = gain > f->gain_max ? f->gain_max : gain;
	} else {
		lines = (uint32_t)(want / l->gain_first);
		lines = lines > longest - f->margin ? longest - f->margin : lines < fast ? fast : lines;
		frame_lines = lines + f->margin;
		double g = want / lines;

		if (g > (double)f->gain_max / f->gain_unity) {
			digital = g / ((double)f->gain_max / f->gain_unity);
			digital = digital > l->digital_most ? l->digital_most : digital;
			g = (double)f->gain_max / f->gain_unity;
		}
		gain = (uint32_t)(g * f->gain_unity);
	}
	isp->digital = (float)digital;
	isp->asked_lines = lines;
	isp->asked_gain = gain;
	isp->asked_frame_lines = frame_lines;
	isp->asked = true;
	memset(c, 0, sizeof(*c));
	c->command = HAKIOS_CAMERA_EXPOSURE;
	c->a = lines;
	c->b = gain;
	c->c = frame_lines;
	return true;
}

/*
 * The point of the reference lights' line nearest a light seen as red over green rg and blue over
 * green bg, on their logarithms: where along it (segment i and how far into it, 0 to 1).
 */
static void
on_reference_line(const struct isp_tuning *t, float rg, float bg, uint32_t *segment, float *along)
{
	float x = logf(rg), y = logf(bg), best = INFINITY;

	*segment = 0;
	*along = 0;
	for (uint32_t i = 0; i + 1 < t->refs; i++) {
		float x0 = logf(t->ref[i][0]), y0 = logf(t->ref[i][1]), dx = logf(t->ref[i + 1][0]) - x0,
		    dy = logf(t->ref[i + 1][1]) - y0, length = dx * dx + dy * dy;
		float u = length > 0 ? ((x - x0) * dx + (y - y0) * dy) / length : 0, d;

		u = u < 0 ? 0 : u > 1 ? 1 : u;
		d = (x0 + u * dx - x) * (x0 + u * dx - x) + (y0 + u * dy - y) * (y0 + u * dy - y);
		if (d < best) {
			best = d;
			*segment = i;
			*along = u;
		}
	}
}

float
isp_cct(const struct isp *isp)
{
	const struct isp_tuning *t = isp->tuning;
	uint32_t i;
	float u;

	if (t == NULL || t->refs < 2 || isp->wb[0] <= 0 || isp->wb[2] <= 0) {
		return 0;
	}
	on_reference_line(t, 1 / isp->wb[0], 1 / isp->wb[2], &i, &u);
	return t->ref[i][2] + u * (t->ref[i + 1][2] - t->ref[i][2]);
}

void
isp_awb_start(struct isp *isp, float kelvin)
{
	const struct isp_tuning *t = isp->tuning;

	for (uint32_t i = 0; t != NULL && i + 1 < t->refs; i++) {
		const float *blue = t->ref[i], *red = t->ref[i + 1];

		if (kelvin <= blue[2] && kelvin >= red[2] && blue[2] > red[2]) {
			const float u = (blue[2] - kelvin) / (blue[2] - red[2]);        /* as isp_cct() reads it */

			isp->wb[0] = 1 / expf(logf(blue[0]) + u * (logf(red[0]) - logf(blue[0])));
			isp->wb[2] = 1 / expf(logf(blue[1]) + u * (logf(red[1]) - logf(blue[1])));
			return;
		}
	}
}

void
isp_awb(struct isp *isp, const struct isp_stats *s)
{
	/*
	 * The nearly grey cells, when there are enough of them (1 in 32); else every cell neither near
	 * white nor near black, when there are enough of those (1 in 16); else every cell's light.
	 */
	const struct isp_loops *l = loops(isp);
	float r, b;

	if (s->neutral_cells * 32 >= s->cells && s->neutral[0] > 0.01 && s->neutral[1] > 0.01) {
		r = (float)(1 / s->neutral[0]);
		b = (float)(1 / s->neutral[1]);
	} else if (s->grey_cells * 16 >= s->cells && s->grey[0] > 0.01 && s->grey[1] > 0.01) {
		r = (float)(1 / s->grey[0]);
		b = (float)(1 / s->grey[1]);
	} else if (s->mean[0] >= 2 && s->mean[1] >= 2 && s->mean[2] >= 2) {
		r = (float)(s->mean[1] / s->mean[0]);
		b = (float)(s->mean[1] / s->mean[2]);
	} else {
		return;
	}

	/*
	 * Onto the line of the reference lights: a scene's own colours pull grey world off it -- a pink
	 * screen, a green wall -- and off it is what shows as green or magenta, while along it is a
	 * warmer or colder white. (The wide camera under a warm white LED: grey world of the room with a
	 * screen in it 15 % short in both red and blue, the light measured on a white sheet; kept to the
	 * line, 2 % off.)
	 */
	if (isp->tuning != NULL && isp->tuning->refs >= 2) {
		const struct isp_tuning *t = isp->tuning;
		uint32_t i;
		float u;

		on_reference_line(t, 1 / r, 1 / b, &i, &u);
		r = 1 / expf(logf(t->ref[i][0]) + u * (logf(t->ref[i + 1][0]) - logf(t->ref[i][0])));
		b = 1 / expf(logf(t->ref[i][1]) + u * (logf(t->ref[i + 1][1]) - logf(t->ref[i][1])));
	}
	r = r < l->red_least ? l->red_least : r > l->red_most ? l->red_most : r;
	b = b < l->blue_least ? l->blue_least : b > l->blue_most ? l->blue_most : b;
	isp->wb[0] = isp->wb[0] * 0.9f + r * 0.1f;
	isp->wb[2] = isp->wb[2] * 0.9f + b * 0.1f;
}
