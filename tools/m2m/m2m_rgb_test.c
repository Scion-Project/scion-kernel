/* SPDX-License-Identifier: MIT-0 */
/*
 * The memory-to-memory scaler's 'BGRA' transfers (drivers/media/m2m/hakios.m2m_core.h, hakios.m2m_rgb.h) on the build
 * machine. BGRA to BGRA: whole turns are permutations; scaled, cropped and turned, each of the four bytes is what the
 * same numbers give as a picture's luma, the path m2m_test.c checks against its own reference. Y'CbCr to BGRA: against
 * H.273's equations in double precision, written from the standard and not from the header's factors.
 */
#include "../../drivers/media/m2m/hakios.m2m_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

static struct m2m_image
image(uint32_t fmt, uint32_t w, uint32_t h, uint32_t pad)
{
	struct m2m_image im = { .format = fmt, .width = w, .height = h };
	unsigned bits = 8, full = 0;
	(void)m2m_format_info(fmt, &bits, &full);
	for (unsigned c = 0; c < m2m_planes(fmt); c++) {
		uint32_t pw = c ? (w + 1) / 2 : w, ph = c ? (h + 1) / 2 : h;
		uint32_t bpr = pw * (fmt == M2M_FMT_BGRA ? 4 : c ? 2 : 1) * (bits == 8 ? 1 : 2) + pad;
		im.plane[c] = (struct m2m_plane){ malloc((size_t)bpr * ph), (uint64_t)bpr * ph, bpr, pw, ph };
		memset(im.plane[c].base, 0xa5, (size_t)bpr * ph);
	}
	return im;
}

static void
image_free(struct m2m_image *im)
{
	free(im->plane[0].base);
	free(im->plane[1].base);
}

static uint8_t *
at(const struct m2m_image *im, uint32_t x, uint32_t y)
{
	return im->plane[0].base + (size_t)y * im->plane[0].bytes_per_row + (size_t)x * (im->format == M2M_FMT_BGRA ? 4 : 1);
}

static uint8_t
card(uint32_t x, uint32_t y, unsigned c)
{
	return (uint8_t)(x * (7 + 2 * c) + y * (3 + 5 * c) + 40 * c + ((x / 3 + y / 2) % 2) * 60);
}

/* Each byte of a BGRA transfer against the same transfer of a '420f' luma plane that holds that byte's numbers. */
static void
test_bgra_like_luma(void)
{
	static const struct { uint32_t sw, sh, dw, dh; struct m2m_job j; const char *n; } t[] = {
		{ 40, 24, 40, 24, { .sx = 0 }, "1:1" },
		{ 40, 24, 100, 90, { .sx = 0 }, "up" },
		{ 90, 100, 24, 40, { .sx = 0 }, "down by a box" },
		{ 64, 48, 60, 60, { .sx = 0x58000, .sy = 0x34000, .sw = 0x1e8000, .sh = 0x20c000, .dx = 4, .dy = 6, .dw = 40, .dh = 30 },
		  "a crop with fractions into a rectangle" },
		{ 64, 48, 60, 60, { .dx = 10, .dy = 2, .dw = 30, .dh = 40, .options = M2M_OPT_ZERO_FILL }, "zero fill" },
		{ 50, 50, 30, 70, { .options = M2M_OPT_NEAREST }, "nearest" },
	};
	for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		for (uint32_t xf = 0; xf < 8; xf++) {
			struct m2m_job j = t[i].j, l = t[i].j;
			uint32_t bad = 0;
			j.transform = l.transform = xf;
			j.src = image(M2M_FMT_BGRA, t[i].sw, t[i].sh, 12);
			j.dst = image(M2M_FMT_BGRA, t[i].dw, t[i].dh, 4);
			for (uint32_t y = 0; y < t[i].sh; y++) {
				for (uint32_t x = 0; x < 4 * t[i].sw; x++) {
					at(&j.src, 0, y)[x] = card(x / 4, y, x % 4);
				}
			}
			CHECK(m2m_check(&j) == M2M_OK, "%s", t[i].n);
			m2m_run(&j);
			for (unsigned c = 0; c < 4; c++) {
				l.src = image(M2M_FMT_420F, t[i].sw, t[i].sh, 0);
				l.dst = image(M2M_FMT_420F, t[i].dw, t[i].dh, 0);
				for (uint32_t y = 0; y < t[i].sh; y++) {
					for (uint32_t x = 0; x < t[i].sw; x++) {
						*at(&l.src, x, y) = card(x, y, c);
					}
				}
				CHECK(m2m_check(&l) == M2M_OK, "%s", t[i].n);
				m2m_run(&l);
				for (uint32_t y = 0; y < t[i].dh; y++) {
					for (uint32_t x = 0; x < t[i].dw; x++) {
						bad += at(&j.dst, x, y)[c] != *at(&l.dst, x, y);
					}
				}
				image_free(&l.src);
				image_free(&l.dst);
			}
			CHECK(bad == 0, "%s, transform %u: %u bytes differ from the same luma's", t[i].n, xf, bad);
			CHECK(at(&j.dst, 0, 0)[4 * t[i].dw] == 0xa5, "%s: a write past the row", t[i].n);
			image_free(&j.src);
			image_free(&j.dst);
		}
	}
}

/* H.273, equations of 8.3 solved for R'G'B', to 0 .. 255 rounded and clipped, in B G R order. */
static void
reference(double y, double cb, double cr, unsigned bits, unsigned full, uint32_t matrix, double out[3])
{
	double kr = matrix == 1 ? 0.2126 : matrix == 9 ? 0.2627 : 0.299, kb = matrix == 1 ? 0.0722 : matrix == 9 ? 0.0593 : 0.114;
	double top = pow(2, bits) - 1, step = pow(2, bits - 8), ey, pb, pr;
	if (full) {
		ey = y / top; pb = (cb - pow(2, bits - 1)) / top; pr = (cr - pow(2, bits - 1)) / top;
	} else {
		ey = (y / step - 16) / 219; pb = (cb / step - 128) / 224; pr = (cr / step - 128) / 224;
	}
	double r = ey + 2 * (1 - kr) * pr, b = ey + 2 * (1 - kb) * pb;
	out[0] = b; out[2] = r; out[1] = (ey - kr * r - kb * b) / (1 - kr - kb);
	for (int i = 0; i < 3; i++) {
		out[i] = fmin(255, fmax(0, out[i] * 255));
	}
}

static uint32_t
rnd(void)
{
	static uint32_t s = 1;
	s = s * 1103515245u + 12345u;
	return s >> 8;
}

/* A picture whose every sample is random, at 1:1 through every transform: each pixel's Y' is its own sample and its
 * Cb Cr the bilinear value at the pixel's place between the 4:2:0 ones. */
static void
test_ycbcr(void)
{
	static const uint32_t fmts[] = { M2M_FMT_420V, M2M_FMT_420F, M2M_FMT_X420, M2M_FMT_XF20 }, matrices[] = { 0, 1, 6, 9 };
	for (unsigned n = 0; n < 4 * 4 * 8; n++) {
		uint32_t fmt = fmts[n % 4], matrix = matrices[n / 4 % 4], xf = n / 16, w = 22, h = 18, bad = 0;
		unsigned bits, full;
		struct m2m_job j = { .transform = xf, .matrix = matrix };
		(void)m2m_format_info(fmt, &bits, &full);
		j.src = image(fmt, w, h, 6);
		j.dst = image(M2M_FMT_BGRA, xf & 4 ? h : w, xf & 4 ? w : h, 0);
		for (int c = 0; c < 2; c++) {
			for (uint32_t y = 0; y < j.src.plane[c].height; y++) {
				for (uint32_t x = 0; x < j.src.plane[c].width * (c ? 2 : 1); x++) {
					m2m_write(&j.src.plane[c], bits, x, y, 0, 1, (int32_t)(rnd() & ((1u << bits) - 1)));
				}
			}
		}
		CHECK(m2m_check(&j) == M2M_OK, "Y'CbCr to BGRA %u", n);
		m2m_run(&j);
		for (uint32_t y = 0; y < j.dst.height; y++) {
			for (uint32_t x = 0; x < j.dst.width; x++) {
				uint32_t a = xf & 2 ? j.dst.width - 1 - x : x, b = xf & 1 ? j.dst.height - 1 - y : y;
				uint32_t sx = xf & 4 ? b : a, sy = xf & 4 ? j.dst.width - 1 - a : b;
				double cx = sx / 2.0, cy = (sy - 0.5) / 2, v[2] = { 0, 0 }, want[3];
				for (int q = 0; q < 4; q++) {
					double ix = floor(cx) + (q & 1), iy = floor(cy) + (q >> 1);
					double weight = (1 - fabs(cx - ix)) * (1 - fabs(cy - iy));
					ix = fmin(fmax(ix, 0), j.src.plane[1].width - 1);
					iy = fmin(fmax(iy, 0), j.src.plane[1].height - 1);
					for (unsigned c = 0; c < 2; c++) {
						v[c] += weight * m2m_read(&j.src.plane[1], bits, (uint32_t)ix, (uint32_t)iy, c, 2);
					}
				}
				reference(m2m_read(&j.src.plane[0], bits, sx, sy, 0, 1), v[0], v[1], bits, full, matrix, want);
				const uint8_t *got = at(&j.dst, x, y);
				bad += fabs(got[0] - want[0]) > 0.52 || fabs(got[1] - want[1]) > 0.52 || fabs(got[2] - want[2]) > 0.52 ||
				    got[3] != 255;
			}
		}
		CHECK(bad == 0, "format %u matrix %u transform %u: %u pixels are not H.273's", n % 4, matrix, xf, bad);
		image_free(&j.src);
		image_free(&j.dst);
	}
}

static void
test_refusals(void)
{
	struct m2m_job j = { 0 };
	struct m2m_image rgb = image(M2M_FMT_BGRA, 32, 32, 0), yuv = image(M2M_FMT_420F, 32, 32, 0);
	j.src = rgb; j.dst = yuv;
	CHECK(m2m_check(&j) == M2M_EFORMAT, "BGRA to 4:2:0 refused");
	j.src = yuv; j.dst = rgb; j.dx = 3; j.dy = 1; j.dw = 20; j.dh = 21;
	CHECK(m2m_check(&j) == M2M_OK, "an odd origin in BGRA is no fault");
	j.dst.plane[0].bytes_per_row = 127;
	CHECK(m2m_check(&j) == M2M_EPLANE, "a short BGRA row refused");
	j.dst = rgb; j.dst.plane[0].size = 32 * 128 - 1;
	CHECK(m2m_check(&j) == M2M_EPLANE, "a short BGRA plane refused");
	image_free(&rgb);
	image_free(&yuv);
}

int
main(void)
{
	test_bgra_like_luma();
	test_ycbcr();
	test_refusals();
	if (failures) {
		printf("m2m_rgb_test: %d FAILED\n", failures);
		return 1;
	}
	printf("m2m_rgb_test: BGRA moves as luma does, and Y'CbCr becomes BGRA by H.273\n");
	return 0;
}
