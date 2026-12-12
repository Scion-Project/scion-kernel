/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/hevcenc_test.c: the S9's software HEVC encoder's core (tools/ios27/hevcenc/hevcenc_core.c) on this machine.
 * Made-up pictures of the kinds a HEIC writer gives it (icons, a poster, a tile, an alpha plane, odd sizes; 4:2:0 in
 * both of CoreVideo's layouts) are encoded, written as an Annex B stream, decoded by ffmpeg (an independent HEVC
 * decoder), and compared with what went in: the size, the range ffmpeg reads from the stream, and the PSNR of each
 * plane against a stated bar. Run by tools/hevcenc-test.sh, which also builds it with the core broken on purpose.
 * usage: hevcenc_test FFMPEG SCRATCHDIR
 */
#include "hevcenc_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failed, checks;
static const char *ffmpeg, *scratch;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failed++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

enum pattern { GRADIENT, ICON, PLASMA, NOISE, FLAT };

struct picture {
	int w, h;
	uint8_t *y, *u, *v;     /* I420, full planes (chroma (w+1)/2 x (h+1)/2) */
};

static uint32_t seed = 12345;
static uint32_t
rnd(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static uint8_t
clamp(double x)
{
	return x < 0 ? 0 : x > 255 ? 255 : (uint8_t)(x + 0.5);
}

static struct picture
make(int w, int h, enum pattern kind)
{
	struct picture p = { w, h, NULL, NULL, NULL };
	int cw = (w + 1) / 2, ch = (h + 1) / 2;

	p.y = malloc((size_t)w * h);
	p.u = malloc((size_t)cw * ch);
	p.v = malloc((size_t)cw * ch);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			double v;
			switch (kind) {
			case GRADIENT: v = 16 + 220.0 * (x + y) / (w + h); break;
			case ICON: {    /* a rounded square with a glyph-like bar and hard edges */
				int r = w / 5, in = x > r / 2 && x < w - r / 2 && y > r / 2 && y < h - r / 2;
				v = in ? ((x / 6 + y / 6) % 2 ? 230 : 40) : 250;
				if (in && y > h / 3 && y < h / 3 + h / 10) {
					v = 10;
				}
				break;
			}
			case PLASMA: v = 128 + 60 * sin(x / 37.0) + 50 * cos(y / 23.0) + 15 * sin((x + y) / 11.0); break;
			case NOISE: v = 128 + 40 * sin(x / 9.0 + y / 13.0) + (int)(rnd() % 21) - 10; break;
			case FLAT: default: v = 200; break;
			}
			p.y[(size_t)y * w + x] = clamp(v);
		}
	}
	for (int y = 0; y < ch; y++) {
		for (int x = 0; x < cw; x++) {
			double u, v;
			switch (kind) {
			case GRADIENT: u = 64 + 128.0 * x / cw; v = 192 - 128.0 * y / ch; break;
			case ICON: u = x < cw / 2 ? 90 : 170; v = y < ch / 2 ? 200 : 60; break;
			case PLASMA: u = 128 + 50 * sin(y / 19.0); v = 128 + 50 * cos(x / 29.0); break;
			case NOISE: u = 128 + (int)(rnd() % 31) - 15; v = 100 + 30 * sin(x / 5.0); break;
			case FLAT: default: u = 128; v = 128; break;
			}
			p.u[(size_t)y * cw + x] = clamp(u);
			p.v[(size_t)y * cw + x] = clamp(v);
		}
	}
	return p;
}

static void
release(struct picture *p)
{
	free(p->y);
	free(p->u);
	free(p->v);
}

static double
psnr(const uint8_t *a, size_t astride, const uint8_t *b, size_t bstride, int w, int h)
{
	double se = 0;

	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			double d = (double)a[(size_t)y * astride + x] - b[(size_t)y * bstride + x];
			se += d * d;
		}
	}
	if (se == 0) {
		return 99.0;
	}
	return 10 * log10(255.0 * 255.0 * w * h / se);
}

static void
put_nal(FILE *f, const uint8_t *nal, size_t bytes)
{
	static const uint8_t start[4] = { 0, 0, 0, 1 };

	fwrite(start, 1, 4, f);
	fwrite(nal, 1, bytes, f);
}

/* one picture through the encoder and back through ffmpeg; the bars are the PSNR each plane must reach (dB) */
static void
round_trip(const char *name, struct picture *p, enum hevcenc_layout layout, double quality, int full_range,
    double bar_y, double bar_c, double max_bits_per_pixel)
{
	struct hevcenc_params params = { p->w, p->h, hevcenc_qp_for_quality(quality), full_range, 1, 1, 1, 0 };
	struct hevcenc_image im = { layout, { NULL, NULL, NULL }, { 0, 0, 0 } };
	struct hevcenc_out out;
	char why[200] = "", path[512], yuv[512], command[2048], range[64] = "";
	int cw = (p->w + 1) / 2, ch = (p->h + 1) / 2;
	uint8_t *nv = NULL;
	struct timespec t0, t1;

	/* the input in the layout asked for: NV12 interleaves the chroma, with rows padded as CoreVideo pads them */
	size_t ystride = (size_t)p->w + 64, cstride = (size_t)cw * 2 + 64;
	uint8_t *ybuf = malloc(ystride * p->h);
	for (int y = 0; y < p->h; y++) {
		memcpy(ybuf + (size_t)y * ystride, p->y + (size_t)y * p->w, (size_t)p->w);
		memset(ybuf + (size_t)y * ystride + p->w, 0xee, ystride - (size_t)p->w);  /* padding that must not be read */
	}
	im.plane[0] = ybuf;
	im.stride[0] = ystride;
	if (layout == HEVCENC_NV12) {
		nv = malloc(cstride * ch);
		memset(nv, 0x11, cstride * ch);
		for (int y = 0; y < ch; y++) {
			for (int x = 0; x < cw; x++) {
				nv[(size_t)y * cstride + 2 * x] = p->u[(size_t)y * cw + x];
				nv[(size_t)y * cstride + 2 * x + 1] = p->v[(size_t)y * cw + x];
			}
		}
		im.plane[1] = nv;
		im.stride[1] = cstride;
	} else if (layout == HEVCENC_I420) {
		im.plane[1] = p->u;
		im.plane[2] = p->v;
		im.stride[1] = im.stride[2] = (size_t)cw;
	}

	clock_gettime(CLOCK_MONOTONIC, &t0);
	int rc = hevcenc_encode(&params, &im, &out, why, sizeof(why));
	clock_gettime(CLOCK_MONOTONIC, &t1);
	CHECK(rc == 0, "%s: the encoder failed: %s", name, why);
	if (rc != 0) {
		goto end;
	}
	double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
	CHECK(out.coded_width == p->w + (p->w & 1) && out.coded_height == p->h + (p->h & 1), "%s: coded %dx%d", name,
	    out.coded_width, out.coded_height);

	snprintf(path, sizeof(path), "%s/%s.hevc", scratch, name);
	FILE *f = fopen(path, "wb");
	put_nal(f, out.vps, out.vps_bytes);
	put_nal(f, out.sps, out.sps_bytes);
	put_nal(f, out.pps, out.pps_bytes);
	/* the samples' units: each a 4-byte length, as a HEIC item holds them */
	size_t at = 0, units = 0;
	while (at + 4 <= out.picture_bytes) {
		size_t n = (size_t)out.picture[at] << 24 | (size_t)out.picture[at + 1] << 16 | (size_t)out.picture[at + 2] << 8 | out.picture[at + 3];
		CHECK(at + 4 + n <= out.picture_bytes, "%s: a unit's length runs past the picture", name);
		if (at + 4 + n > out.picture_bytes) {
			break;
		}
		int type = (out.picture[at + 4] >> 1) & 0x3f;
		CHECK(type == 19 || type == 20, "%s: unit %zu is of type %d, not an IDR slice", name, units, type);
		put_nal(f, out.picture + at + 4, n);
		at += 4 + n;
		units++;
	}
	CHECK(at == out.picture_bytes && units > 0, "%s: the picture is not whole units (%zu of %zu bytes, %zu units)", name,
	    at, out.picture_bytes, units);
	fclose(f);

	double bpp = 8.0 * (out.vps_bytes + out.sps_bytes + out.pps_bytes + out.picture_bytes) / ((double)p->w * p->h);
	CHECK(bpp <= max_bits_per_pixel, "%s: %.2f bits a pixel, more than %.2f", name, bpp, max_bits_per_pixel);

	/* the range the stream says, read back by ffprobe's sibling: ffmpeg prints it in the stream line */
	snprintf(command, sizeof(command), "%s -hide_banner -i %s 2>&1 | grep -o -m1 'yuvj*420p([a-z]*' ", ffmpeg, path);
	FILE *pr = popen(command, "r");
	if (pr != NULL) {
		if (fgets(range, sizeof(range), pr) == NULL) {
			range[0] = 0;
		}
		pclose(pr);
	}
	CHECK(strstr(range, full_range ? "420p(pc" : "420p(tv") != NULL, "%s: ffmpeg reads the range as '%s', wanted %s",
	    name, range, full_range ? "pc (full)" : "tv (video)");

	snprintf(yuv, sizeof(yuv), "%s/%s.yuv", scratch, name);
	/* the decoder's own planes: no -pix_fmt, with which ffmpeg 6 rescales a full-range (yuvj420p) picture to video range */
	snprintf(command, sizeof(command), "%s -v error -y -i %s -f rawvideo %s", ffmpeg, path, yuv);
	CHECK(system(command) == 0, "%s: ffmpeg could not decode the stream", name);
	FILE *d = fopen(yuv, "rb");
	int dw = out.coded_width, dh = out.coded_height, dcw = dw / 2, dch = dh / 2;
	size_t want = (size_t)dw * dh + 2 * (size_t)dcw * dch;
	uint8_t *dec = malloc(want + 1);
	size_t got = d ? fread(dec, 1, want + 1, d) : 0;
	if (d) {
		fclose(d);
	}
	CHECK(got == want, "%s: ffmpeg gave %zu bytes, a %dx%d picture is %zu", name, got, dw, dh, want);
	if (got == want) {
		double py = psnr(p->y, (size_t)p->w, dec, (size_t)dw, p->w, p->h);
		double pu = layout == HEVCENC_GRAY ? 99 : psnr(p->u, (size_t)cw, dec + (size_t)dw * dh, (size_t)dcw, cw, ch);
		double pv = layout == HEVCENC_GRAY ? 99 : psnr(p->v, (size_t)cw, dec + (size_t)dw * dh + (size_t)dcw * dch, (size_t)dcw, cw, ch);
		if (layout == HEVCENC_GRAY) {   /* the chroma of a grey picture is 128 everywhere */
			int off = 0;
			for (size_t i = (size_t)dw * dh; i < want; i++) {
				off += dec[i] < 126 || dec[i] > 130;
			}
			CHECK(off == 0, "%s: %d chroma samples of a grey picture are not grey", name, off);
		}
		printf("%-14s %4dx%-4d %-4s q%.2f qp%-2d  Y %5.2f  U %5.2f  V %5.2f dB  %6zu bytes %5.2f bpp  %7.1f ms\n", name,
		    p->w, p->h, layout == HEVCENC_NV12 ? "nv12" : layout == HEVCENC_I420 ? "i420" : "gray", quality, params.qp,
		    py, pu, pv, out.vps_bytes + out.sps_bytes + out.pps_bytes + out.picture_bytes, bpp, ms);
		CHECK(py >= bar_y, "%s: luma PSNR %.2f dB under the bar %.1f", name, py, bar_y);
		CHECK(pu >= bar_c && pv >= bar_c, "%s: chroma PSNR %.2f / %.2f dB under the bar %.1f", name, pu, pv, bar_c);
	}
	free(dec);
	hevcenc_out_free(&out);
end:
	free(ybuf);
	free(nv);
}

static void
units(void)
{
	/* the Annex B reader: 3- and 4-byte start codes, trailing zeros, a lone start code at the end */
	static const uint8_t s[] = { 0, 0, 0, 1, 0x40, 0x01, 0xaa, 0, 0, 1, 0x42, 0x01, 0xbb, 0xcc, 0, 0, 0, 0, 1, 0x26, 0x01, 0x05, 0, 0, 1 };
	size_t at = 0, n;
	const uint8_t *nal;
	int type, seen[3] = { -1, -1, -1 }, count = 0;

	while (hevcenc_next_nal(s, sizeof(s), &at, &nal, &n, &type)) {
		if (count < 3) {
			seen[count] = type;
		}
		count++;
	}
	CHECK(count == 3 && seen[0] == 32 && seen[1] == 33 && seen[2] == 19, "Annex B reader: %d units, types %d %d %d", count,
	    seen[0], seen[1], seen[2]);
	at = 0;
	hevcenc_next_nal(s, sizeof(s), &at, &nal, &n, &type);
	hevcenc_next_nal(s, sizeof(s), &at, &nal, &n, &type);
	CHECK(n == 4 && nal[3] == 0xcc, "Annex B reader: the SPS unit is %zu bytes, trailing zeros not taken off", n);

	CHECK(hevcenc_qp_for_quality(1.0) == 10 && hevcenc_qp_for_quality(0.75) == 20 && hevcenc_qp_for_quality(0.5) == 30 &&
	    hevcenc_qp_for_quality(0.0) == 51 && hevcenc_qp_for_quality(-3) == 51 && hevcenc_qp_for_quality(7) == 10 &&
	    hevcenc_qp_for_quality(NAN) == 51, "quality -> quantiser mapping");
	for (double q = 0; q < 1.0; q += 0.01) {
		CHECK(hevcenc_qp_for_quality(q) >= hevcenc_qp_for_quality(q + 0.01), "quality %.2f: the quantiser rises", q);
	}

	/* refusals */
	struct hevcenc_params p = { 0, 16, 20, 1, -1, -1, -1, 0 };
	struct hevcenc_image im = { HEVCENC_NV12, { NULL, NULL, NULL }, { 0, 0, 0 } };
	struct hevcenc_out out;
	char why[200];
	CHECK(hevcenc_encode(&p, &im, &out, why, sizeof(why)) != 0, "a 0x16 picture is refused");
	p.width = 16;
	CHECK(hevcenc_encode(&p, &im, &out, why, sizeof(why)) != 0, "a picture with no planes is refused");
	static uint8_t y[16 * 16], c[16 * 8];
	im.plane[0] = y;
	im.stride[0] = 8;
	im.plane[1] = c;
	im.stride[1] = 16;
	CHECK(hevcenc_encode(&p, &im, &out, why, sizeof(why)) != 0, "rows narrower than the picture are refused");
}

int
main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: hevcenc_test FFMPEG SCRATCHDIR\n");
		return 2;
	}
	ffmpeg = argv[1];
	scratch = argv[2];
	units();

	struct picture icon = make(120, 120, ICON), poster = make(640, 1386, PLASMA), tile = make(512, 512, GRADIENT),
	    noise = make(256, 192, NOISE), odd = make(75, 51, PLASMA), alpha = make(64, 64, ICON), small = make(16, 16, GRADIENT),
	    flat = make(180, 180, FLAT);

	/*
	 * The bars: about 3 dB under what kvazaar at the pinned commit gives on an Apple M-series Mac (no SIMD) and the same
	 * order as on x86 with its AVX2 paths; a picture made wrong (planes swapped, rows misread, a unit cut) falls far below.
	 *      name            picture  layout         quality range  Y bar  C bar  bits/pixel at most
	 */
	round_trip("icon-nv12", &icon, HEVCENC_NV12, 0.75, 1, 41.5, 50.0, 4.5);
	round_trip("icon-i420", &icon, HEVCENC_I420, 0.75, 1, 41.5, 50.0, 4.5);
	round_trip("poster-nv12", &poster, HEVCENC_NV12, 0.75, 0, 48.5, 49.0, 0.5);
	round_trip("tile-nv12", &tile, HEVCENC_NV12, 0.75, 1, 51.0, 49.5, 0.3);
	round_trip("noise-nv12", &noise, HEVCENC_NV12, 0.75, 1, 39.0, 38.5, 4.0);
	round_trip("odd-nv12", &odd, HEVCENC_NV12, 0.75, 1, 48.0, 48.5, 2.0);
	round_trip("alpha-gray", &alpha, HEVCENC_GRAY, 0.75, 1, 40.0, 0.0, 6.0);
	round_trip("small-nv12", &small, HEVCENC_NV12, 0.75, 1, 48.0, 46.0, 6.0);
	round_trip("flat-nv12", &flat, HEVCENC_NV12, 0.75, 1, 60.0, 57.0, 0.3);
	round_trip("icon-q1", &icon, HEVCENC_NV12, 1.0, 1, 48.5, 65.0, 6.5);
	round_trip("icon-q0.3", &icon, HEVCENC_NV12, 0.3, 1, 26.0, 38.0, 2.0);

	release(&icon);
	release(&poster);
	release(&tile);
	release(&noise);
	release(&odd);
	release(&alpha);
	release(&small);
	release(&flat);
	printf("hevcenc_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
