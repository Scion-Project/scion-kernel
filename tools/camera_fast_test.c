/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/camera_fast_test.c: the software ISP's quick pictures (userland/src/camera_fast.c) against the same pictures worked out
 * here one pixel at a time in floating point, from what camera_fast.h says and none of its code; on this machine.
 *
 *   level      every pixel within two levels, for each source (every sample, cells, 2, 4 and 8 of them together), the four
 *              orders of colours, zoomed, turned, odd sizes, both ranges, dark and clipped, with shading and a colour matrix
 *   pieces     a picture made in eight is the picture made in one, and nothing beside it is written
 *   one sum    all of it has one checksum, the same with Arm's own NEON as with tools/neon/arm_neon.h
 *
 * usage: camera_fast_test [bench | first]     bench: the time a picture takes, this way and camera_isp.c's, on this machine
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#endif
#include "camera_fast.h"

#ifndef PICTURES
#define PICTURES        0x7416e3c1a0d1dcd0u
#endif

static int failures, checks;
static bool first_ends;         /* "first": nothing after the first failure */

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

static uint32_t seed = 7;

static uint32_t
any(uint32_t below)
{
	seed = seed * 1664525u + 1013904223u;
	return (uint32_t)(((uint64_t)seed * below) >> 32);
}

/* a scene of soft light with hard edges and noise in it, some of it black and some of it beyond white; exactly the frame's bytes */
static struct hakios_camera_frame
frame(uint32_t width, uint32_t height, uint32_t bayer, uint8_t **raw)
{
	const struct hakios_camera_frame f = { .header_bytes = sizeof(f), .width = width, .height = height, .stride = width / 4 * 5, .format = 1,
		.bayer = bayer, .black = 64 };

	*raw = calloc(height, f.stride);
	for (uint32_t y = 0; y < height; y++) {
		for (uint32_t x = 0; x < width; x++) {
			const uint32_t colour = ((y & 1) * 2 + (x & 1)) ^ bayer;
			int v = 64 + (int)(x * 700 / width) * (int)(y + 20) / (int)(height + 20) + (int)any(24) - 12;

			v += (x / 24 + y / 18) % 5 == 0 ? 260 : 0;
			v -= (x / 40 + y / 30) % 7 == 0 ? 150 : 0;
			v = colour == 0 ? v * 3 / 5 + 26 : colour == 3 ? v * 2 / 3 + 21 : v;
			v = v < 0 ? 0 : v > 1023 ? 1023 : v;
			(*raw)[y * f.stride + x / 4 * 5 + x % 4] = (uint8_t)(v >> 2);
			(*raw)[y * f.stride + x / 4 * 5 + 4] |= (uint8_t)((v & 3) << (x % 4 * 2));
		}
	}
	return f;
}

/* ---- what it should be ---- */

struct model {
	const struct isp *isp;
	const struct hakios_camera_frame *f;
	const uint8_t *raw;
	uint32_t width, height;
	double x0, y0, cw, ch;          /* the part shown, in cells */
	int together;                   /* cells each way that make one of the source's pixels, 0: every sample is one */
	int columns, lines;
};

static double
sample(const struct model *m, int x, int y)
{
	const int w = (int)m->f->width, h = (int)m->f->height;

	x = x < 0 ? -x : x >= w ? 2 * (w - 1) - x : x;
	y = y < 0 ? -y : y >= h ? 2 * (h - 1) - y : y;
	const uint8_t *four = m->raw + (size_t)y * m->f->stride + x / 4 * 5;
	return (four[x % 4] * 4 + (four[4] >> (2 * (x % 4))) % 4) - 64.0;
}

static int
colour_at(const struct model *m, int x, int y)
{
	const int site = ((y & 1) * 2 + (x & 1)) ^ (int)m->f->bayer;

	return site == 0 ? 0 : site == 3 ? 2 : 1;
}

/* a pixel of the source */
static void
source_at(const struct model *m, int x, int y, double v[3])
{
	int n[3] = { 0, 0, 0 };

	v[0] = v[1] = v[2] = 0;
	if (m->together == 0) {
		for (int far = 0; far < 3; far++) {             /* the sample, then those beside it, then the corners: the nearest that have it */
			int found[3] = { n[0], n[1], n[2] };

			for (int i = 0; i < 9; i++) {
				const int dx = i % 3 - 1, dy = i / 3 - 1, c = colour_at(m, x + dx, y + dy);

				if (dx * dx + dy * dy == far && found[c] == 0) {
					v[c] += sample(m, x + dx, y + dy);
					n[c]++;
				}
			}
		}
	} else {
		for (int i = 0; i < 4 * m->together * m->together; i++) {
			const int at_x = 2 * m->together * x + i % (2 * m->together), at_y = 2 * m->together * y + i / (2 * m->together);

			v[colour_at(m, at_x, at_y)] += sample(m, at_x, at_y);
			n[colour_at(m, at_x, at_y)]++;
		}
	}
	for (int c = 0; c < 3; c++) {
		v[c] /= n[c];
	}
}

static int
between(double at, int count, double *part)
{
	const int first = at <= 0 ? 0 : (int)at > count - 1 ? count - 1 : (int)at;

	*part = at <= first || first == count - 1 ? 0 : at - first;
	return first;
}

static void
expected(const struct model *m, uint32_t column, uint32_t line, double rgb[3])
{
	const struct isp *isp = m->isp;
	const double scale = m->together == 0 ? 2 : 1.0 / m->together;
	double u, v, four[4][3], bent[3];
	const double from_x = isp->turned ? m->width - 1.0 - column : column, from_y = isp->turned ? m->height - 1.0 - line : line;
	const int x = between(scale * (m->x0 + (from_x + 0.5) * m->cw / m->width) - 0.5, m->columns, &u);
	const int y = between(scale * (m->y0 + (from_y + 0.5) * m->ch / m->height) - 0.5, m->lines, &v);
	const double least = fmin(isp->wb[0], fmin(isp->wb[1], isp->wb[2]));
	const double gx = (double)x / (m->columns - 1) * (LSC_W - 1), gy = (double)y / (m->lines - 1) * (LSC_H - 1);
	const int kx = gx >= LSC_W - 1 ? LSC_W - 2 : (int)gx, ky = gy >= LSC_H - 1 ? LSC_H - 2 : (int)gy;

	for (int i = 0; i < 4; i++) {
		source_at(m, x + (i & 1 && u > 0), y + (i >> 1 && v > 0), four[i]);
	}
	for (int c = 0; c < 3; c++) {
		const float (*g)[LSC_W] = isp->lsc.gain[c];
		const double shade = isp->lsc.on ? (g[ky][kx] * (1 - gx + kx) + g[ky][kx + 1] * (gx - kx)) * (1 - gy + ky) +
		    (g[ky + 1][kx] * (1 - gx + kx) + g[ky + 1][kx + 1] * (gx - kx)) * (gy - ky) : 1;

		bent[c] = (four[0][c] * (1 - u) + four[1][c] * u) * (1 - v) + (four[2][c] * (1 - u) + four[3][c] * u) * v;
		bent[c] = fmin(bent[c] * shade * isp->wb[c], 959 * least) * isp->digital / 959;
	}
	for (int c = 0; c < 3; c++) {
		const double is = fmax(0, fmin(1, isp->ccm[c][0] * bent[0] + isp->ccm[c][1] * bent[1] + isp->ccm[c][2] * bent[2]));

		rgb[c] = 255 * (is <= 0.0031308 ? 12.92 * is : 1.055 * pow(is, 1 / 2.4) - 0.055);
	}
}

static uint64_t sum = 14695981039346656037u;

static void
test_picture(const struct isp *isp, uint32_t fw, uint32_t fh, uint32_t bayer, uint32_t width, uint32_t height, bool video)
{
	uint8_t *raw;
	const struct hakios_camera_frame f = frame(fw, fh, bayer, &raw);
	const size_t ys = width + 5, uvs = ((width + 1) & ~1u) + 3, y_all = ys * height, uv_all = uvs * ((height + 1) / 2);
	uint8_t *y = malloc(y_all), *uv = malloc(uv_all), *y8 = malloc(y_all), *uv8 = malloc(uv_all);
	struct model m = { .isp = isp, .f = &f, .raw = raw, .width = width, .height = height };
	uint32_t x0, y0, cw, ch;
	double worst[2] = { 0, 0 }, mean[2] = { 0, 0 };
	int beside = 0;

	memset(y, 0xa5, y_all), memset(uv, 0xa5, uv_all), memset(y8, 0xa5, y_all), memset(uv8, 0xa5, uv_all);
	CHECK(isp_fast_nv12(isp, &f, raw, y, ys, uv, uvs, width, height, 0, height, video), "%ux%u from %ux%u: not drawn", width, height, fw, fh);
	for (uint32_t i = 0; i < 8; i++) {
		const uint32_t first = height * i / 8 & ~1u, end = i == 7 ? height : height * (i + 1) / 8 & ~1u;

		if (first < end) {
			(void)isp_fast_nv12(isp, &f, raw, y8, ys, uv8, uvs, width, height, first, end, video);
		}
	}
	CHECK(memcmp(y, y8, y_all) == 0 && memcmp(uv, uv8, uv_all) == 0, "%ux%u from %ux%u: eight pieces are another picture", width, height, fw, fh);
	for (size_t i = 0; i < y_all; i++) {
		beside += i % ys >= width && y[i] != 0xa5;
		sum = i % ys < width ? (sum ^ y[i]) * 1099511628211u : sum;
	}
	for (size_t i = 0; i < uv_all; i++) {
		beside += i % uvs >= uvs - 3 && uv[i] != 0xa5;
		sum = i % uvs < uvs - 3 ? (sum ^ uv[i]) * 1099511628211u : sum;
	}
	CHECK(beside == 0, "%ux%u from %ux%u: %d bytes written beside it", width, height, fw, fh, beside);

	isp_part(isp, &f, width, height, &x0, &y0, &cw, &ch);
	m.x0 = x0, m.y0 = y0, m.cw = cw, m.ch = ch;
	m.together = cw < width ? 0 : cw < 2 * width ? 1 : cw < 4 * width ? 2 : cw < 8 * width ? 4 : 8;
	m.columns = (int)(m.together == 0 ? fw : fw / 2 / (uint32_t)m.together);
	m.lines = (int)(m.together == 0 ? fh : fh / 2 / (uint32_t)m.together);
	for (uint32_t row = 0; row < height; row += 2) {
		for (uint32_t x = 0; x < width; x += 2) {
			double all[3] = { 0, 0, 0 }, cb, cr;

			for (int i = 0; i < 4; i++) {
				const uint32_t at_x = x + (i & 1) < width ? x + (i & 1) : x, at_y = row + (uint32_t)(i >> 1) < height ? row + (uint32_t)(i >> 1) : row;
				double rgb[3], is;

				expected(&m, at_x, at_y, rgb);
				is = 0.299 * rgb[0] + 0.587 * rgb[1] + 0.114 * rgb[2];
				is = video ? 16 + is * 219 / 255 : is;
				worst[0] = fmax(worst[0], fabs(y[at_y * ys + at_x] - is));
				mean[0] += (y[at_y * ys + at_x] - is) / (width * height);
				for (int c = 0; c < 3; c++) {
					all[c] += rgb[c] / 4;
				}
			}
			const double grey = 0.299 * all[0] + 0.587 * all[1] + 0.114 * all[2], of = video ? 224 / 255.0 : 1;
			cb = fmin(255, 128 + of * (all[2] - grey) / 1.772);
			cr = fmin(255, 128 + of * (all[0] - grey) / 1.402);
			const uint8_t *is = uv + row / 2 * uvs + x;
			worst[1] = fmax(worst[1], fmax(fabs(is[0] - cb), fabs(is[1] - cr)));
			mean[1] += (is[0] - cb + is[1] - cr) / (width * height / 2.0);
		}
	}
	CHECK(worst[0] < 2.6 && worst[1] < 2.6 && fabs(mean[0]) < 0.4 && fabs(mean[1]) < 0.4,
	    "%ux%u from %ux%u, order %u, %d together, zoom %.1f%s: Y %.2f off (%.2f in the mean), Cb and Cr %.2f (%.2f)", width, height, fw, fh, bayer,
	    m.together, isp->zoom, isp->turned ? ", turned" : "", worst[0], mean[0], worst[1], mean[1]);
	free(raw), free(y), free(uv), free(y8), free(uv8);
}

/* a picture too small for eight pixels at once is left to the usual way: every size is drawn as a grey picture or not at all */
static void
small_pictures(void)
{
	static const uint32_t widths[] = { 8, 16, 24, 40, 48, 49, 50, 52, 64, 100 };
	static uint8_t y[100 * 76], uv[100 * 38];
	int drawn = 0;

	for (uint32_t i = 0; i < 2 * sizeof(widths) / sizeof(widths[0]); i++) {
		const uint32_t width = widths[i / 2], height = width * 3 / 4;
		uint8_t *raw;
		const struct hakios_camera_frame f = frame(800, 600, 0, &raw);
		struct isp isp;
		uint8_t least = 255, most = 0;

		isp_init(&isp);
		isp.turned = i & 1;
		memset(raw, 0x55, (size_t)f.stride * f.height);
		memset(y, 0xa5, sizeof(y));
		if (isp_fast_nv12(&isp, &f, raw, y, width, uv, (width + 1) & ~1u, width, height, 0, height, false)) {
			drawn++;
			for (uint32_t k = 0; k < width * height; k++) {
				least = y[k] < least ? y[k] : least;
				most = y[k] > most ? y[k] : most;
			}
			CHECK(most - least <= 2 && least > 0, "%ux%u of a grey frame: Y from %d to %d", width, height, least, most);
		} else {
			CHECK(width < 50 && y[0] == 0xa5, "%ux%u: left alone though it can be drawn, or after drawing", width, height);
		}
		free(raw);
	}
	CHECK(drawn >= 6, "only %d small pictures drawn", drawn);
}

static void
test_level(void)
{
	static const uint32_t sizes[][4] = { { 256, 192, 128, 96 }, { 256, 192, 128, 72 }, { 256, 192, 120, 90 }, { 256, 192, 256, 192 }, { 256, 192, 200, 150 },
		{ 256, 192, 240, 134 }, { 256, 192, 60, 44 }, { 256, 192, 32, 24 }, { 256, 192, 15, 11 }, { 256, 192, 7, 5 }, { 252, 190, 126, 95 }, { 260, 190, 129, 97 },
		{ 100, 80, 333, 201 }, { 32, 32, 64, 64 }, { 36, 34, 17, 17 } };
	struct isp isp;

	for (uint32_t i = 0; i < 4 * sizeof(sizes) / sizeof(sizes[0]); i++) {
		const uint32_t *s = sizes[i / 4];

		isp_init(&isp);
		isp.turned = (i ^ i / 4) & 1;
		isp.zoom = i % 4 == 2 ? 1.7f : i % 4 == 3 ? 3.2f : 1;
		if (i % 4 != 0) {
			isp.wb[0] = 1.9f;
			isp.wb[2] = i % 3 ? 1.6f : 0.9f;
			isp.digital = i % 5 == 1 ? 2.3f : 1;
			isp_set_ccm(&isp, (const float[9]){ 1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f });
			isp.lsc.on = i % 4 != 2;
		}
		for (int k = 0; k < 3 * LSC_W * LSC_H; k++) {
			const int gx = k % LSC_W, gy = k / LSC_W % LSC_H, c = k / (LSC_W * LSC_H);

			isp.lsc.gain[c][gy][gx] = 1 + (0.012f - 0.002f * c) * (float)((gx - 9) * (gx - 9) + (gy - 5) * (gy - 5));
		}
		test_picture(&isp, s[0], s[1], i % 4 ^ (i / 4 & 3), s[2], s[3], i / 2 & 1);
	}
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
	bool still;
};

static void
piece(void *context, size_t i)
{
	const struct job *j = context;
	const uint32_t first = (uint32_t)(j->height * i / 8) & ~1u, end = i == 7 ? j->height : (uint32_t)(j->height * (i + 1) / 8) & ~1u;

	(j->still ? isp_render_still_nv12 : isp_render_nv12)(j->isp, j->f, j->raw, j->y, j->width, j->uv, j->width, j->width, j->height, first, end, false);
}

static void
bench(bool threads)
{
	static const struct { const char *what; uint32_t fw, fh, width, height; bool still; } runs[] = {
		{ "the whole frame, moving, 1920x1440", 4000, 3000, 1920, 1440, false },
		{ "the whole frame, moving, 1920x1080", 4000, 3000, 1920, 1080, false },
		{ "the whole frame, moving, 1440x1080", 4000, 3000, 1440, 1080, false },
		{ "the whole frame, moving, 3840x2160", 4000, 3000, 3840, 2160, false },
		{ "the whole frame, a photograph, 4032x3024", 4000, 3000, 4032, 3024, true },
		{ "the half-size frame, moving, 1920x1440", 2000, 1500, 1920, 1440, false },
		{ "the half-size frame, a photograph, 4032x3024", 2000, 1500, 4032, 3024, true },
	};
	struct isp isp;

	isp_init(&isp);
	isp.wb[0] = 1.9f, isp.wb[2] = 1.6f, isp.lsc.on = true;
	isp_set_ccm(&isp, (const float[9]){ 1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f });
	for (int k = 0; k < 3 * LSC_W * LSC_H; k++) {
		isp.lsc.gain[k / (LSC_W * LSC_H)][k / LSC_W % LSC_H][k % LSC_W] = 1 + 0.01f * (float)(k % LSC_W);
	}
	printf("ms a picture (the median, the least), %s, this machine, not the phone:\n", threads ? "all its cores" : "one thread");
	for (size_t r = 0; r < sizeof(runs) / sizeof(runs[0]); r++) {
		uint8_t *raw;
		const struct hakios_camera_frame f = frame(runs[r].fw, runs[r].fh, 1, &raw);
		uint8_t *y = malloc((size_t)runs[r].width * runs[r].height), *uv = malloc((size_t)runs[r].width * runs[r].height / 2);

		printf("  %-46s", runs[r].what);
		for (int way = 0; way < 2; way++) {
			struct job j = { &isp, &f, raw, y, uv, runs[r].width, runs[r].height, runs[r].still };
			double took[101];
			int n = 0;

			isp.fast = way == 0 ? isp_fast_nv12 : NULL;
			for (const double end = now_ms() + 1500; n < 101 && (n < 5 || now_ms() < end); n++) {
				const double began = now_ms();
				int at = n;

#ifdef __APPLE__
				if (threads) {
					dispatch_apply_f(8, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), &j, piece);
				} else
#endif
				for (size_t i = 0; i < 8; i++) {
					piece(&j, i);
				}
				const double one = now_ms() - began;
				for (; at > 0 && took[at - 1] > one; at--) {
					took[at] = took[at - 1];
				}
				took[at] = one;
			}
			printf("  %s %6.1f %6.1f", way == 0 ? "quick" : "before", took[n / 2], took[0]);
		}
		printf("\n");
		free(raw), free(y), free(uv);
	}
}

int
main(int argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "bench") == 0) {
		bench(false);
#ifdef __APPLE__
		bench(true);
#endif
		return 0;
	}
	first_ends = argc > 1 && strcmp(argv[1], "first") == 0;
	test_level();
	small_pictures();
	CHECK(sum == PICTURES, "one sum: the pictures' checksum is 0x%016llxu", (unsigned long long)sum);
	printf("camera_fast_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
