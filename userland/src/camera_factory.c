/* SPDX-License-Identifier: MIT-0 */
/* What camera_factory.h says. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
#include "camera_factory.h"
#include "camera_sensor.h"

#define POINTS          (LSC_W * LSC_H)
#define MOST_GAIN       4.0f            /* a corner is not raised more, whatever the module says: beyond it is mostly noise */
#define AGREE           1.25f           /* how far a module's light may be from the model's, either way */

bool
camera_factory_read(const struct hakios_camera_frame *f, struct camera_factory *c)
{
	struct camera_factory all[4];
	size_t n = sizeof(all);

	if (f->reserved[CAMERA_MODEL] == 0) {
		return false;           /* a phone whose kernel has no such thing */
	}
#ifdef __APPLE__
	if (sysctlbyname("kern.hakios.camera_factory", all, &n, NULL, 0) != 0) {
		return false;
	}
#else
	n = 0;
#endif
	for (size_t i = 0; i < n / sizeof(all[0]); i++) {
		if (all[i].bytes == sizeof(all[i]) && all[i].model == f->reserved[CAMERA_MODEL] && all[i].sensor == f->sensor) {
			*c = all[i];
			return true;
		}
	}
	return false;
}

/*
 * The model's line moved, not replaced: three lights are too few for it, and end at 5800 K. What the module sees over what
 * the model does, at each of the three, goes on between them by one over the temperature and stays the same beyond.
 */
static bool
lights(struct isp_tuning *t, const uint16_t white[3][2])
{
	static const float kelvin[3] = { 5800, 4000, 3100 };
	float by[3][2], moved[16][2];

	for (int k = 0; k < 3; k++) {
		for (int c = 0; c < 2; c++) {
			float model = 0;

			for (uint32_t i = 0; i + 1 < t->refs; i++) {
				if (t->ref[i][2] >= kelvin[k] && t->ref[i + 1][2] <= kelvin[k]) {
					const float u = (1 / kelvin[k] - 1 / t->ref[i][2]) / (1 / t->ref[i + 1][2] - 1 / t->ref[i][2]);

					model = expf(logf(t->ref[i][c]) + u * (logf(t->ref[i + 1][c]) - logf(t->ref[i][c])));
				}
			}
			by[k][c] = model > 0 ? white[k][c] / 1024.0f / model : 0;
			if (!(by[k][c] < AGREE && by[k][c] > 1 / AGREE)) {
				return false;
			}
		}
	}
	for (uint32_t i = 0; i < t->refs; i++) {
		const float at = 1 / t->ref[i][2];
		const int k = at < 1 / kelvin[1] ? 0 : 1;
		float u = (at - 1 / kelvin[k]) / (1 / kelvin[k + 1] - 1 / kelvin[k]);

		u = u < 0 ? 0 : u > 1 ? 1 : u;
		for (int c = 0; c < 2; c++) {
			moved[i][c] = t->ref[i][c] * (by[k][c] + u * (by[k + 1][c] - by[k][c]));
		}
	}
	for (uint32_t i = 0; i < t->refs; i++) {
		memcpy(t->ref[i], moved[i], sizeof(moved[i]));
	}
	return true;
}

/* a colour's level at a place of the module's grid, 1 the brightest, whichever way up the grid is */
static float
level(const struct camera_factory *c, int colour, float x, float y)
{
	const int x0 = x >= LSC_W - 1 ? LSC_W - 2 : (int)x, y0 = y >= LSC_H - 1 ? LSC_H - 2 : (int)y;
	const uint16_t (*g)[LSC_W] = c->grid[colour];
	const float u = x - x0, v = y - y0;

	return (1 - v) * ((1 - u) * g[y0][x0] + u * g[y0][x0 + 1]) + v * ((1 - u) * g[y0 + 1][x0] + u * g[y0 + 1][x0 + 1]);
}

/* the frame's own part of the grid: all of it, but for a whole picture that was cut to the reader's size */
static bool
shading(struct isp_tuning *t, const struct camera_factory *c, const struct hakios_camera_frame *f)
{
	const uint32_t half = f->width * 3 < c->whole_width * 2 ? 2 : 1;
	const float part_x = (float)(f->width * half) / c->whole_width, part_y = (float)(f->height * half) / c->whole_height;
	float *all = malloc((size_t)TUNE_CCTS * 9 * sizeof(float) + 4 * POINTS * sizeof(float));

	if (all == NULL || t->ccm.lights != 1 || !(part_x <= 1.001f && part_y <= 1.001f && part_x > 0.5f && part_y > 0.5f)) {
		free(all);
		return false;
	}
	for (int colour = 0; colour < 4; colour++) {
		float *g = all + TUNE_CCTS * 9 + colour * POINTS, best = 0;

		for (int i = 0; i < POINTS; i++) {
			const float x = (0.5f + part_x * ((float)(i % LSC_W) / (LSC_W - 1) - 0.5f)) * (LSC_W - 1);
			const float y = (0.5f + part_y * ((float)(i / LSC_W) / (LSC_H - 1) - 0.5f)) * (LSC_H - 1);

			g[i] = level(c, colour, x < 0 ? 0 : x, y < 0 ? 0 : y);
			g[i] = c->grid_is == 1 ? g[i] : 1 / g[i];
			best = g[i] > best ? g[i] : best;
		}
		for (int i = 0; i < POINTS; i++) {
			g[i] = best / g[i] < MOST_GAIN ? best / g[i] : MOST_GAIN;
		}
	}
	/* one block for the tuning to own: its matrices move in with the grids */
	for (uint32_t i = 0; i < t->ccm.light[0].ccts; i++) {
		memcpy(all + 9 * i, t->ccm.light[0].v[i], 9 * sizeof(float));
		t->ccm.light[0].v[i] = all + 9 * i;
	}
	free(t->file);
	t->file = all;
	t->lsc.lights = 1;                      /* the same under every light: the module was measured under one */
	t->lsc.light[0].lux_to = 1000;
	t->lsc.light[0].ccts = 1;
	t->lsc.light[0].cct_to[0] = 100000;
	t->lsc.light[0].v[0] = all + TUNE_CCTS * 9;
	return true;
}

unsigned
camera_factory_tune(struct isp_tuning *t, const struct camera_factory *c, const struct hakios_camera_frame *f)
{
	unsigned taken = 0;

	if (c->white_good == 1 && t->refs >= 2 && t->refs <= 16 && lights(t, c->white)) {
		taken |= 1;
	}
	if ((c->grid_is == 1 || c->grid_is == 2) && t->lsc.lights == 0 && shading(t, c, f)) {
		taken |= 2;
	}
	return taken;
}

/* green's level over black round a point of the grid, 8 x 8 cells; 0 where any of it is nearly white or nearly black */
static float
green_at(const struct hakios_camera_frame *f, const uint8_t *raw, int gx, int gy)
{
	const uint32_t x0 = (uint32_t)gx * (f->width - 16) / (LSC_W - 1) / 4 * 4, y0 = (uint32_t)gy * (f->height - 16) / (LSC_H - 1) / 2 * 2;
	const uint32_t first = f->bayer == 0 || f->bayer == 3 ? 1 : 0;  /* green's place in an even line */
	uint32_t sum = 0;

	for (uint32_t y = y0; y < y0 + 16; y++) {
		const uint8_t *line = raw + (size_t)y * f->stride + x0 / 4 * 5;

		for (uint32_t x = (first ^ (y & 1)); x < 16; x += 2) {
			const uint8_t *four = line + x / 4 * 5;
			const uint32_t v = (uint32_t)four[x % 4] << 2 | (four[4] >> (x % 4 * 2) & 3);

			if (v > 960 || v < f->black + 4) {
				return 0;
			}
			sum += v;
		}
	}
	return sum / 128.0f - f->black;
}

/*
 * How much darker each point is than the frame's middle, on logarithms, against how much darker the module's grid has it: the
 * slope of the line through the points is 1 when all of the module's fall-off is in the raw frame, 0 when none is. A scene's
 * own lights and darks are points off the line, so a wall says it at once and a street counts for little.
 */
bool
camera_shading_see(struct camera_shading *s, const struct isp_tuning *t, const struct hakios_camera_frame *f, const uint8_t *raw)
{
	double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0, spread, slope, off, doubt;
	float seen[LSC_H][LSC_W], change = 0;

	if (s->judged || t == NULL || t->lsc.lights != 1 || f->width < 256 || f->height < 256) {
		return false;
	}
	for (int gy = 0; gy < LSC_H; gy++) {
		for (int gx = 0; gx < LSC_W; gx++) {
			const float *grid = t->lsc.light[0].v[0], is = green_at(f, raw, gx, gy);
			const float gain = (grid[POINTS + gy * LSC_W + gx] + grid[2 * POINTS + gy * LSC_W + gx]) / 2;

			seen[gy][gx] = is > 0 ? logf(is) : 0;
			change += fabsf(seen[gy][gx] - s->last[gy][gx]);
			if (is > 0) {
				const double x = -logf(gain), y = seen[gy][gx];

				n++, sx += x, sy += y, sxx += x * x, sxy += x * y, syy += y * y;
			}
		}
	}
	if (n < POINTS * 3 / 4 || change < 0.1f * POINTS) {     /* too much of it clipped or black; or the same view again */
		return false;
	}
	spread = sxx - sx * sx / n;
	if (spread < 1e-3) {
		return false;
	}
	slope = (sxy - sx * sy / n) / spread;
	off = (syy - sy * sy / n) - slope * slope * spread;
	/*
	 * How far off the slope may be, squared: neighbouring points of a scene go together, so the 221 tell as much as some 12
	 * that do not, 2 of which the line itself takes; and 0.15 for a room that is by itself brighter in the middle.
	 */
	doubt = (off > 0 ? off : 0) / (10 * spread) + 0.15 * 0.15;
	memcpy(s->last, seen, sizeof(seen));
	s->sum += slope / doubt;
	s->weight += 1 / doubt;
	s->views++;
	return true;
}

bool
camera_shading_judge(struct camera_shading *s, float *part)
{
	/* what is left of doubt a tenth or less: three different views of a wall, or many of a street */
	if (s->judged || s->weight < 100) {
		return false;
	}
	s->judged = true;
	*part = (float)(s->sum / s->weight);
	return true;
}
