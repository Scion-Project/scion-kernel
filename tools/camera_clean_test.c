/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/camera_clean_test.c: what userland/src/camera_clean.c takes out of a picture and what it leaves, on this machine, with
 * made-up frames that have the Pixel 10's sensors' noise.
 *
 *   how much     the noise it works out for a grey is the noise measured in the picture, for each camera, gain, size and grey
 *   by itself    every pixel is what camera_clean.h says, worked out here one at a time from the picture without it
 *   the effect   less noise, the same brightness and colour; an edge no softer, without rims; a colour that stays inside its edge
 *   pieces       a picture made in eight is the picture made in one; one checksum, on Arm and elsewhere
 *
 * usage: camera_clean_test [first | bench]
 *   first: nothing after the first failure      bench: a whole frame's work, step by step, against the 33 ms there are for it
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#endif
#include "camera_clean.h"
#include "camera_fast.h"
#include "camera_sensor.h"

#ifndef PICTURES
#define PICTURES        0xb8d62a94b59e41f2u
#endif

static int failures, checks;
static bool first_ends;

#define CHECK(ok, ...) do { \
	checks++; \
	if (!(ok) && ++failures < 40) { \
		printf("FAIL: "); \
		printf(__VA_ARGS__); \
		printf("\n"); \
		if (first_ends) { \
			exit(1); \
		} \
	} \
} while (0)

static uint32_t seed = 11;

/* -6 to 6, the mean of many 0 and their square's 1: as good as a normal one here, and the same on every machine */
static float
chance(void)
{
	int sum = 0;

	for (int i = 0; i < 12; i++) {
		seed = seed * 1664525u + 1013904223u;
		sum += (int)(seed >> 20);
	}
	return (float)(sum - 12 * 2048) / 4096;
}

/* what the scene has at a sample: its light 0 to 1 for each colour, as the finished picture is to show it */
typedef void scene(uint32_t x, uint32_t y, const struct hakios_camera_frame *f, float light[3]);

static float grey;

static void
flat(uint32_t x, uint32_t y, const struct hakios_camera_frame *f, float light[3])
{
	(void)x, (void)y, (void)f;
	light[0] = light[1] = light[2] = grey;
}

/* left dark, right bright; the upper half grey, the lower red on the right */
static void
border(uint32_t x, uint32_t y, const struct hakios_camera_frame *f, float light[3])
{
	const bool right = x >= f->width / 2, low = y >= f->height / 2;

	light[0] = right ? 0.4f : 0.1f;
	light[1] = light[2] = right && low ? 0.12f : light[0];
}

/* a bit of everything: slopes, thin lines, patches of colour */
static void
things(uint32_t x, uint32_t y, const struct hakios_camera_frame *f, float light[3])
{
	const float slope = 0.02f + 0.9f * x / f->width;

	light[0] = light[1] = light[2] = slope;
	if (x / 16 % 4 == 1 && y / 16 % 3 == 1) {
		light[y / 48 % 3] *= 0.3f;
	}
	if ((x + 2 * y) % 61 < 3) {
		light[0] = light[1] = light[2] = 1 - slope;
	}
}

static struct hakios_camera_frame
frame(const struct isp *isp, const float noise[2], uint32_t width, uint32_t height, float gain, scene *of, uint8_t **raw)
{
	const struct hakios_camera_frame f = { .header_bytes = sizeof(f), .width = width, .height = height, .stride = width / 4 * 5, .format = 1,
		.bayer = 1, .black = 64, .gain = (uint32_t)(gain * 256), .gain_unity = 256 };

	*raw = calloc(height, f.stride);
	for (uint32_t y = 0; y < height; y++) {
		for (uint32_t x = 0; x < width; x++) {
			const uint32_t site = ((y & 1) * 2 + (x & 1)) ^ f.bayer, c = site == 0 ? 0 : site == 3 ? 2 : 1;
			float light[3], is;

			of(x, y, &f, light);
			is = light[c] / isp->wb[c] / isp->digital;
			is += noise != NULL ? sqrtf(noise[0] * is * gain + noise[1] * gain * gain) * chance() : 0;
			const int v = (int)lrintf(fminf(fmaxf(64 + 959 * is, 0), 1023));

			(*raw)[y * f.stride + x / 4 * 5 + x % 4] = (uint8_t)(v >> 2);
			(*raw)[y * f.stride + x / 4 * 5 + 4] |= (uint8_t)((v & 3) << (x % 4 * 2));
		}
	}
	return f;
}

static struct isp
sensor_isp(const struct camera_sensor *s, bool colours)
{
	struct isp isp;
	float red, blue;

	isp_init(&isp);
	camera_sensor_sees(s, 5000, &red, &blue);
	isp.wb[0] = 1 / red, isp.wb[1] = 1, isp.wb[2] = 1 / blue;
	if (colours) {
		float m[9];

		(void)camera_sensor_matrix(s, 5000, m);
		isp_set_ccm(&isp, m);
	}
	isp.fast = isp_fast_nv12;
	return isp;
}

struct picture {
	uint32_t width, height;
	uint8_t *y, *uv;
};

static struct picture
draw(const struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw, uint32_t width, uint32_t height, uint32_t pieces, bool video)
{
	struct picture p = { width, height, malloc((size_t)width * height), malloc((size_t)(width + 1) * (height + 1)) };

	for (uint32_t i = 0; i < pieces; i++) {
		(void)isp_fast_nv12(isp, f, raw, p.y, width, p.uv, (width + 1) & ~1u, width, height, height * i / pieces & ~1u,
		    i + 1 == pieces ? height : height * (i + 1) / pieces & ~1u, video);
	}
	return p;
}

static void
drop(struct picture p)
{
	free(p.y), free(p.uv);
}

/* the mean and the noise of Y (k 0), Cb and Cr in a picture's middle */
static void
measured(const struct picture *p, int k, double *mean, double *noise)
{
	const uint8_t *at = k == 0 ? p->y : p->uv + k - 1;
	const uint32_t w = k == 0 ? p->width : p->width / 2, h = k == 0 ? p->height : p->height / 2, step = k == 0 ? 1 : 2;
	double sum = 0, square = 0, n = 0;

	for (uint32_t y = 8; y < h - 8; y++) {
		for (uint32_t x = 8; x < w - 8; x++, n++) {
			const double is = at[(size_t)y * w * step + x * step];

			sum += is, square += is * is;
		}
	}
	*mean = sum / n;
	*noise = sqrt(fmax(0, square / n - sum / n * (sum / n) - 1 / 12.0));     /* (a twelfth: the rounding to whole levels) */
}

static void
test_noise(void)
{
	static const uint32_t sizes[][2] = { { 384, 288 }, { 192, 144 }, { 180, 134 }, { 96, 72 }, { 90, 68 } };
	double cut[3] = { 0, 0, 0 }, all[3] = { 0, 0, 0 };
	int n = 0;

	for (int i = 0; i < 40; i++) {
		const struct camera_sensor *s = &camera_sensors[i % 4];
		const float gain = (const float[]){ 4, s->loops.gain_first, 2 * s->loops.gain_first }[i / 4 % 3];
		const uint32_t *size = sizes[i % 5];
		struct isp isp = sensor_isp(s, true);
		struct isp_clean c;
		uint8_t *raw;

		grey = (const float[]){ 0.18f, 0.4f, 0.09f }[i % 3];
		const struct hakios_camera_frame f = frame(&isp, s->noise, 384, 288, gain, flat, &raw);
		struct picture before = draw(&isp, &f, raw, size[0], size[1], 1, false), after;
		double was[3][2], is[3][2];

		isp.noise = s->noise;
		after = draw(&isp, &f, raw, size[0], size[1], 1, false);
		/* (the test's own count of samples: a pixel of the four sizes, and between two samples for those that do not divide) */
		isp_clean_plan(&c, &isp, &f, (const float[]){ 1, 1, 2.25f, 4, 2.25f * 4 }[i % 5], false);
		for (int k = 0; k < 3; k++) {
			measured(&before, k, &was[k][0], &was[k][1]);
			measured(&after, k, &is[k][0], &is[k][1]);
		}
		for (int k = 0; k < 3; k++) {
			const double said = c.noise[(int)was[0][0] / 4][k];

			CHECK(was[k][1] < 0.6 || (said / was[k][1] > 0.6 && said / was[k][1] < 1.6), "%s, gain %.0f, %ux%u, grey %.2f: %s's noise is %.2f, said %.2f",
			    s->name, gain, size[0], size[1], grey, (const char *[]){ "Y", "Cb", "Cr" }[k], was[k][1], said);
			CHECK(fabs(is[k][0] - was[k][0]) < 0.35, "%s, gain %.0f, %ux%u, grey %.2f: %d is %.2f in the mean, was %.2f", s->name, gain, size[0], size[1],
			    grey, k, is[k][0], was[k][0]);
			CHECK(was[k][1] < 1 || is[k][1] < (k == 0 ? 0.75 : i % 5 == 0 ? 0.7 : 0.6) * was[k][1], "%s, gain %.0f, %ux%u, grey %.2f: %d's noise %.2f of %.2f is left", s->name,
			    gain, size[0], size[1], grey, k, is[k][1], was[k][1]);
			cut[k] += was[k][1] > 1 ? is[k][1] / was[k][1] : 0;
			all[k] += was[k][1] > 1;
		}
		n++;
		free(raw), drop(before), drop(after);
	}
	printf("camera_clean_test: of the noise is left: Y %.2f, Cb %.2f, Cr %.2f (the mean of %d pictures)\n", cut[0] / all[0], cut[1] / all[1], cut[2] / all[2], n);
}

static void
test_border(void)
{
	for (int i = 0; i < 6; i++) {
		const struct camera_sensor *s = &camera_sensors[i % 4];
		struct isp isp = sensor_isp(s, false);
		uint8_t *raw;
		const struct hakios_camera_frame f = frame(&isp, NULL, 384, 288, i < 4 ? 1 : 8, border, &raw);
		struct picture before = draw(&isp, &f, raw, 192, 144, 1, false), after;

		isp.noise = s->noise;
		after = draw(&isp, &f, raw, 192, 144, 1, false);
		const uint8_t *was = before.y + 30 * 192, *is = after.y + 30 * 192;
		int least = 255, most = 0;

		for (int x = 80; x < 112; x++) {
			least = is[x] < least ? is[x] : least;
			most = is[x] > most ? is[x] : most;
		}
		CHECK(is[96] - is[95] >= was[96] - was[95] - 1, "%s: the edge was %d levels and is %d", s->name, was[96] - was[95], is[96] - is[95]);
		CHECK(least >= was[80] - 6 && most <= was[111] + 6, "%s: a rim: %d to %d, was %d to %d", s->name, least, most, was[80], was[111]);
		CHECK(abs(is[80] - was[80]) <= 1 && abs(is[111] - was[111]) <= 1, "%s: away from the edge %d and %d, was %d and %d", s->name, is[80], is[111],
		    was[80], was[111]);
		CHECK(i > 0 || most > was[111] + 1, "%s: no edge is raised", s->name);
		/* the red patch's corner: the grey above it and to its left has none of it, and it is as red as it was */
		for (int k = 0; k < 2; k++) {
			for (int at = 0; at < 3; at++) {
				const size_t p = (const size_t[]){ 34 * 192 + 2 * 60, 50 * 192 + 2 * 46, 38 * 192 + 2 * 50 }[at] + (size_t)k;

				CHECK(abs(after.uv[p] - before.uv[p]) <= 1, "%s: at the red's edge %d: %s is %d, was %d", s->name, at, k ? "Cr" : "Cb", after.uv[p], before.uv[p]);
			}
		}
		free(raw), drop(before), drop(after);
	}
}

/* ---- what each pixel should be ---- */

static int
clamp(int v, int least, int most)
{
	return v < least ? least : v > most ? most : v;
}

static uint64_t sum = 14695981039346656037u;

static void
test_same(void)
{
	static const uint32_t sizes[][2] = { { 128, 96 }, { 121, 91 }, { 254, 190 }, { 64, 48 }, { 33, 3 }, { 17, 1 } };

	for (int i = 0; i < 18; i++) {
		const struct camera_sensor *s = &camera_sensors[i % 4];
		const uint32_t w = sizes[i % 6][0], h = sizes[i % 6][1], wide = (w + 1) & ~1u;
		const int cw = (int)wide / 2, ch = (int)(h + 1) / 2;
		struct isp isp = sensor_isp(s, i % 3 != 0);
		const bool video = i & 1;
		struct isp_clean c;
		uint8_t *raw;
		int worst = 0, beside = 0, ends = 0, sides = 0;

		isp.zoom = i / 6 == 1 ? 1.3f : 1;
		isp.turned = i / 6 == 2;
		isp.soft = i % 5 == 4;
		const struct hakios_camera_frame f = frame(&isp, s->noise, 256, 192, (float)(1 << i % 6), things, &raw);
		/* (shaded for some: the same everywhere, which each pixel's share of the noise then is too) */
		const float raised = i % 4 == 3 ? 2 : 1;

		isp.lsc.on = i % 4 == 3;
		for (int k = 0; k < 3 * LSC_W * LSC_H; k++) {
			isp.lsc.gain[k / (LSC_W * LSC_H)][k / LSC_W % LSC_H][k % LSC_W] = raised;
		}
		struct picture was = draw(&isp, &f, raw, w, h, 1, video), is, eight;

		isp.noise = s->noise;
		is = draw(&isp, &f, raw, w, h, 1, video);
		eight = draw(&isp, &f, raw, w, h, 8, video);
		CHECK(memcmp(is.y, eight.y, (size_t)w * h) == 0 && memcmp(is.uv, eight.uv, (size_t)wide * (size_t)ch) == 0, "%ux%u: eight pieces are another picture", w, h);
		isp_clean_plan(&c, &isp, &f, 4, video);
		CHECK(isp.soft ? c.sharpen == 0 : f.gain > 512 || (c.sharpen > 13000 && c.sharpen < 20000), "%s, gain %u%s: edges raised by %d", s->name, f.gain / 256,
		    isp.soft ? ", soft" : "", c.sharpen);
		/* the plan's own numbers, for as many samples as this picture's pixels have: found by trying, as the picture says no number of it */
		int best = 1 << 30;

		for (int n = 0; n < 200; n++) {
			int off = 0, off_ends = 0, off_sides = 0;

			isp_clean_plan(&c, &isp, &f, 0.8f * powf(1.025f, (float)n), video);
			worst = 0;
			for (int y = 0; y < (int)h && off < best; y++) {
				for (int x = 0; x < (int)w; x++) {
					int around = 0, least = 255, most = 0;
					const int here = was.y[(size_t)y * w + (size_t)x], noise = c.luma[here / 4] * (int)(8 + 8 * raised) / 4;

					for (int k = 0; k < 9; k++) {
						const int v = was.y[(size_t)clamp(y + k / 3 - 1, 0, (int)h - 1) * w + (size_t)clamp(x + k % 3 - 1, 0, (int)w - 1)];

						around += v * (k / 3 == 1 ? 2 : 1) * (k % 3 == 1 ? 2 : 1);
						least = v < least ? v : least, most = v > most ? v : most;
					}
					const int d = 16 * here - around, small = clamp(d, -noise, noise);
					const double should = (around + small / 4.0 + (d - small) * (1 + c.sharpen / 32768.0)) / 16;
					const double at = fmin(fmax(fmin(fmax(should, 0), 255), least - 6), most + 6);
					const int error = (int)ceil(fabs(is.y[(size_t)y * w + (size_t)x] - at) - 0.6);

					worst = error > worst ? error : worst;
					off += error > 0;
					off_ends += error > 0 && (y == 0 || y == (int)h - 1);
				}
			}
			for (int y = 0; y < ch && off < best; y++) {
				for (int x = 0; x < cw; x++) {
					const uint8_t *here = was.uv + (size_t)y * wide + 2 * (size_t)x;
					const int like = clamp(c.chroma[was.y[(size_t)(2 * y) * w + (size_t)(2 * x)] / 4] * (int)(8 + 8 * raised) / 16, 0, 127);
					int more[2] = { 0, 0 };

					for (int k = 0; k < 25; k++) {
						const int dy = k / 5 - 2, dx = k % 5 - 2;
						const uint8_t *there = was.uv + (size_t)clamp(y + dy, 0, ch - 1) * wide + 2 * (size_t)clamp(x + dx, 0, cw - 1);

						if ((abs(dx) == 1 && abs(dy) == 2) || (abs(dx) == 2 && abs(dy) == 1) || abs(there[0] - here[0]) > like || abs(there[1] - here[1]) > like) {
							continue;
						}
						more[0] += there[0] - here[0];
						more[1] += there[1] - here[1];
					}
					for (int k = 0; k < 2; k++) {
						const int error = (int)ceil(fabs(is.uv[(size_t)y * wide + 2 * (size_t)x + (size_t)k] - (here[k] + more[k] / 16.0)) - 0.51);

						worst = error > worst ? error : worst;
						off += error > 0;
						off_sides += error > 0 && (x == 0 || x == cw - 1);
					}
				}
			}
			if (off < best) {
				best = off;
				beside = worst;
				ends = off_ends;
				sides = off_sides;
			}
		}
		/* (the plan is made for a count between two of those tried: a threshold here and there is one other) */
		CHECK(best <= (int)(w * h) / 50, "%ux%u, %s, gain %u%s%s: %d of %u pixels are not what they should be, by %d at most", w, h, s->name, f.gain / 256,
		    isp.turned ? ", turned" : "", raised > 1 ? ", shaded" : "", best, w * h, beside);
		CHECK(ends <= (int)w / 12, "%ux%u, %s, gain %u: %d of Y's first and last line are not what they should be", w, h, s->name, f.gain / 256, ends);
		CHECK(sides <= ch / 6, "%ux%u, %s, gain %u: %d of the first and last Cb and Cr of the lines are not what they should be", w, h, s->name, f.gain / 256, sides);
		for (size_t at = 0; at < (size_t)w * h; at++) {
			sum = (sum ^ is.y[at]) * 1099511628211u;
		}
		for (size_t at = 0; at < (size_t)wide * (size_t)ch; at++) {
			sum = (sum ^ is.uv[at]) * 1099511628211u;
		}
		free(raw), drop(was), drop(is), drop(eight);
	}
}

/* Cb and Cr alone, from lines where every other pixel of Y is bright: each byte exactly what its own pixel's brightness makes it */
static void
test_stripes(void)
{
	enum { WIDTH = 96, PAD = 32 };
	static const int at[16][2] = { { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, -1 }, { 0, 1 }, { 1, -1 }, { 1, 0 }, { 1, 1 },
		{ -2, -2 }, { -2, 0 }, { -2, 2 }, { 0, -2 }, { 0, 2 }, { 2, -2 }, { 2, 0 }, { 2, 2 } };
	uint8_t lines[5][WIDTH + 2 * PAD], y[WIDTH + 2 * PAD], share[WIDTH], out[WIDTH + 2 * PAD];
	const uint8_t *line[5];
	struct isp_clean c = { .sharpen = 0 };
	int wrong = 0;

	for (int i = 0; i < 64; i++) {
		c.chroma[i] = (uint8_t)(4 + 3 * i);
	}
	for (int i = 0; i < 5; i++) {
		line[i] = lines[i] + PAD;
		for (int x = 0; x < WIDTH + 2 * PAD; x++) {
			lines[i][x] = (uint8_t)(128 + 20 * chance());
		}
	}
	for (int x = 0; x < WIDTH + 2 * PAD; x++) {
		y[x] = x & 1 ? 40 : 200;
	}
	memset(share, 9, sizeof(share));
	isp_clean_uv(&c, line, y + PAD, share, out, WIDTH);
	for (int x = 0; x < WIDTH; x++) {
		const int like = c.chroma[y[PAD + (x & ~1)] / 4] * share[0] / 16;
		int is = 16 * line[2][x];

		for (int k = 0; k < 16; k++) {
			const uint8_t *other = line[2 + at[k][0]] + 2 * at[k][1];
			const bool near = abs(other[x] - line[2][x]) <= like && abs(other[x ^ 1] - line[2][x ^ 1]) <= like;

			is += near ? other[x] - line[2][x] : 0;
		}
		wrong += out[x] != clamp((is + 8) >> 4, 0, 255);
	}
	CHECK(wrong == 0, "stripes: %d of %d of Cb and Cr are not what their pixel's brightness makes them", wrong, WIDTH);
}

/* ---- how long ---- */

static double
now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

struct job {
	const struct isp *isp;
	const struct hakios_camera_frame *f;
	const uint8_t *raw;
	uint8_t *y, *uv;
	uint32_t width, height;
};

static void
piece(void *context, size_t i)
{
	const struct job *j = context;

	(void)isp_fast_nv12(j->isp, j->f, j->raw, j->y, j->width, j->uv, j->width, j->width, j->height, (uint32_t)(j->height * i / 8) & ~1u,
	    i == 7 ? j->height : (uint32_t)(j->height * (i + 1) / 8) & ~1u, false);
}

static void
all_pieces(const struct job *j)
{
#ifdef __APPLE__
	dispatch_apply_f(8, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), (void *)(uintptr_t)j, piece);
#else
	for (size_t i = 0; i < 8; i++) {
		piece((void *)(uintptr_t)j, i);
	}
#endif
}

static int
by_size(const void *a, const void *b)
{
	const double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

/* one frame as camera_device.c's worker takes it: the samples copied, measured, their sharpness, then two pictures */
static void
bench(uint32_t fw, uint32_t fh)
{
	enum { COPY, MEASURE, SHARP, PLAIN, CLEANED, STEPS };
	static const char *const names[STEPS] = { "the samples copied (read)", "measured (exposure, white balance)", "its sharpness (focus)",
		"two pictures, 1920x1440 and 1440x1080, as they are", "... with the noise out and clearer edges" };
	static double took[STEPS][301];
	struct isp isp = sensor_isp(&camera_sensors[0], true);
	uint8_t *raw;
	const struct hakios_camera_frame f = frame(&isp, isp.noise, fw, fh, 8, things, &raw);
	const size_t bytes = (size_t)f.stride * fh;
	uint8_t *copy = malloc(bytes), *y = malloc(1920 * 1440), *uv = malloc(1920 * 720);
	int n = 0;
	volatile float kept = 0;

	for (const double end = now_ms() + 6000; n < 301 && (n < 5 || now_ms() < end); n++) {
		struct isp_stats st;
		float level;
		double at = now_ms();
#define TOOK(step) do { const double now = now_ms(); took[step][n] = now - at; at = now; } while (0)

		memcpy(copy, raw, bytes);
		TOOK(COPY);
		isp_measure(&isp, &f, copy, &st);
		TOOK(MEASURE);
		kept = kept + isp_sharpness(&f, copy, 0.35f, 0.35f, 0.65f, 0.65f, &level);
		TOOK(SHARP);
		for (int way = 0; way < 2; way++) {
			const struct job first = { &isp, &f, copy, y, uv, 1920, 1440 }, second = { &isp, &f, copy, y, uv, 1440, 1080 };

			isp.noise = way == 0 ? NULL : camera_sensors[0].noise;
			all_pieces(&first);
			all_pieces(&second);
			TOOK(way == 0 ? PLAIN : CLEANED);
		}
	}
	printf("a frame of %ux%u, ms (the median, the least of %d), this machine, not the phone:\n", fw, fh, n);
	double all[2][2] = { { 0, 0 }, { 0, 0 } };

	for (int i = 0; i < STEPS; i++) {
		qsort(took[i], (size_t)n, sizeof(double), by_size);
		printf("  %-54s %6.1f %6.1f\n", names[i], took[i][n / 2], took[i][0]);
		for (int way = 0; way < 2; way++) {
			all[way][0] += i == (way == 0 ? CLEANED : PLAIN) ? 0 : took[i][n / 2];
			all[way][1] += i == (way == 0 ? CLEANED : PLAIN) ? 0 : took[i][0];
		}
	}
	printf("  %-54s %6.1f %6.1f\n  %-54s %6.1f %6.1f   of 33.3\n", "all of it, as they are", all[0][0], all[0][1], "all of it, cleaned", all[1][0], all[1][1]);
	free(raw), free(copy), free(y), free(uv);
}

int
main(int argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "bench") == 0) {
		bench(4000, 3000);
		bench(2000, 1500);
		return 0;
	}
	first_ends = argc > 1 && strcmp(argv[1], "first") == 0;
	test_noise();
	test_border();
	test_same();
	test_stripes();
	CHECK(sum == PICTURES, "one sum: the pictures' checksum is 0x%016llxu", (unsigned long long)sum);
	printf("camera_clean_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
