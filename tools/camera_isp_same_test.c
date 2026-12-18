// SPDX-License-Identifier: MIT-0
/*
 * tools/camera_isp_same_test.c: a fingerprint of every picture the S9's software ISP (userland/src/camera_isp.c) makes of
 * a set of frames: the moving picture (420f and 420v, whole and in bands, every path: the usual, cam_upstream's nearest,
 * bilinear and magnified, the reference), the BGRA picture and the photograph, over the four Bayer orders, zooms that
 * shrink and that magnify, the picture turned and not, the lens shading off and on, and noise as well as smooth scenes.
 * And render_nv12_bilinear() called itself: isp_render_nv12() reaches it only when render_nv12_magnified() could not
 * have its memory, so no picture above would. One line per picture: what it was and the FNV-1a of its bytes. Two builds
 * of camera_isp.c that print the same lines make the same pictures to the byte (tools/camera-isp-same-test.sh: before and
 * after a change that is to move code only). The file is included, not linked (ISP_C: its path), for its static functions.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include ISP_C

static uint64_t
fnv(uint64_t h, const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		h = (h ^ p[i]) * 0x100000001b3ull;
	}
	return h;
}

static uint32_t seed = 12345;

static uint32_t
rnd(void)
{
	seed = seed * 1103515245u + 12345u;
	return seed >> 8;
}

/* a RAW10 frame: smooth (each colour its own ramp) or noise, with a few bright spots */
static uint8_t *
frame_make(struct hakios_camera_frame *f, uint32_t w, uint32_t h, uint32_t bayer, bool noise)
{
	uint32_t stride = w / 4 * 5 + 3;
	uint8_t *raw = calloc((size_t)stride, h);

	memset(f, 0, sizeof(*f));
	memcpy(f->magic, HAKIOS_CAMERA_MAGIC, 8);
	f->header_bytes = sizeof(*f);
	f->width = w, f->height = h, f->stride = stride, f->format = 1, f->bayer = bayer, f->black = 64, f->sensor = 1;
	for (uint32_t y = 0; y < h; y++) {
		for (uint32_t x = 0; x < w; x++) {
			int v = noise ? (int)(rnd() % 1024) : (int)(64 + (x * 700 / w + y * 260 / h + (x & 1) * 40 + (y & 1) * 25) % 960);
			uint8_t *g = raw + (size_t)y * stride + (x >> 2) * 5;

			v = rnd() % 97 == 0 ? 1023 : v;
			g[x & 3] = (uint8_t)(v >> 2);
			g[4] = (uint8_t)(g[4] | (v & 3) << ((x & 3) * 2));
		}
	}
	return raw;
}

static void
isp_set(struct isp *isp, float zoom, bool turned, bool lsc)
{
	isp_init(isp);
	isp->wb[0] = 1.7f, isp->wb[1] = 1, isp->wb[2] = 1.45f;
	isp->digital = 1.2f;
	isp->zoom = zoom;
	isp->turned = turned;
	isp->ccm[0][0] = 1.6f, isp->ccm[0][1] = -0.4f, isp->ccm[0][2] = -0.2f;
	isp->ccm[1][0] = -0.25f, isp->ccm[1][1] = 1.45f, isp->ccm[1][2] = -0.2f;
	isp->ccm[2][0] = -0.05f, isp->ccm[2][1] = -0.5f, isp->ccm[2][2] = 1.55f;
	isp->lsc.on = lsc;
	for (int c = 0; c < 3; c++) {
		for (int y = 0; y < LSC_H; y++) {
			for (int x = 0; x < LSC_W; x++) {
				int dx = x - LSC_W / 2, dy = y - LSC_H / 2;

				isp->lsc.gain[c][y][x] = 1 + (dx * dx + dy * dy) * (0.012f + c * 0.003f) + (float)(rnd() % 100) / 2000;
			}
		}
	}
}

int
main(void)
{
	static const uint32_t sizes[][4] = {    /* sensor w x h, picture w x h */
		{ 320, 240, 250, 188 }, { 320, 240, 167, 125 }, { 160, 120, 200, 150 },
		{ 128, 96, 320, 240 }, { 320, 240, 80, 60 },
	};
	static const float zooms[] = { 1, 1.37f, 2.9f };
	static const char *const paths[] = { "usual", "upstream", "reference" };
	unsigned pictures = 0, bilinear = 0;
	uint64_t all = 0xcbf29ce484222325ull;

	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		for (uint32_t bayer = 0; bayer < 4; bayer++) {
			for (int noise = 0; noise < 2; noise++) {
				struct hakios_camera_frame f;
				uint8_t *raw = frame_make(&f, sizes[si][0], sizes[si][1], bayer, noise);
				uint32_t w = sizes[si][2], h = sizes[si][3];

				for (size_t zi = 0; zi < sizeof(zooms) / sizeof(zooms[0]); zi++) {
					for (int k = 0; k < 4; k++) {           /* turned, lens shading */
						struct isp isp;

						isp_set(&isp, zooms[zi], k & 1, k & 2);
						for (int path = 0; path < 3; path++) {
							isp_upstream = path == 1;
							isp_reference = path == 2;
							for (int vr = 0; vr < 2; vr++) {
								for (uint32_t pieces = 1; pieces <= 3; pieces += 2) {
									size_t ys = w + 7, uvs = ((w + 1) & ~1u) + 5;
									uint8_t *y = malloc(ys * h), *uv = malloc(uvs * ((h + 1) / 2));
									uint32_t rows = (h + pieces - 1) / pieces;

									memset(y, 0xa5, ys * h);
									memset(uv, 0xa5, uvs * ((h + 1) / 2));
									for (uint32_t i = 0; i < pieces; i++) {
										uint32_t first = (i * rows) & ~1u, end = i + 1 == pieces ? h : (i * rows + rows) & ~1u;

										isp_render_nv12(&isp, &f, raw, y, ys, uv, uvs, w, h, first, end, vr);
									}
									uint64_t hh = fnv(fnv(0xcbf29ce484222325ull, y, ys * h), uv, uvs * ((h + 1) / 2));

									printf("%ux%u bayer %u %s -> %ux%u zoom %.2f%s%s %s %s %u piece%s: %016llx\n",
									    f.width, f.height, bayer, noise ? "noise" : "ramps", w, h, zooms[zi],
									    k & 1 ? " turned" : "", k & 2 ? " lsc" : "", paths[path], vr ? "420v" : "420f",
									    pieces, pieces == 1 ? "" : "s", (unsigned long long)hh);
									all = fnv(all, (const uint8_t *)&hh, sizeof(hh));
									pictures++;
									free(y), free(uv);
								}
							}
						}
						isp_upstream = isp_reference = false;
						for (int vr = 0; vr < 2; vr++) {
							for (uint32_t pieces = 1; pieces <= 3; pieces += 2) {
								size_t ys = w + 7, uvs = ((w + 1) & ~1u) + 5;
								uint8_t *y = malloc(ys * h), *uv = malloc(uvs * ((h + 1) / 2));
								uint32_t rows = (h + pieces - 1) / pieces;
								bool made = true;

								memset(y, 0xa5, ys * h);
								memset(uv, 0xa5, uvs * ((h + 1) / 2));
								for (uint32_t i = 0; i < pieces; i++) {
									uint32_t first = (i * rows) & ~1u, end = i + 1 == pieces ? h : (i * rows + rows) & ~1u;

									made = render_nv12_bilinear(&isp, &f, raw, y, ys, uv, uvs, w, h, first, end, vr) && made;
								}
								uint64_t hh = fnv(fnv(0xcbf29ce484222325ull, y, ys * h), uv, uvs * ((h + 1) / 2));

								printf("%ux%u bayer %u %s -> %ux%u zoom %.2f%s%s bilinear %s %u piece%s: %s %016llx\n",
								    f.width, f.height, bayer, noise ? "noise" : "ramps", w, h, zooms[zi], k & 1 ? " turned" : "",
								    k & 2 ? " lsc" : "", vr ? "420v" : "420f", pieces, pieces == 1 ? "" : "s",
								    made ? "made" : "declined", (unsigned long long)hh);
								all = fnv(all, (const uint8_t *)&hh, sizeof(hh));
								bilinear += made;
								pictures++;
								free(y), free(uv);
							}
						}
						size_t bs = (size_t)w * 4 + 12;
						uint8_t *bgra = malloc(bs * h);

						memset(bgra, 0xa5, bs * h);
						isp_render_bgra(&isp, &f, raw, bgra, bs, w, h, 0, h);
						uint64_t hb = fnv(0xcbf29ce484222325ull, bgra, bs * h);

						printf("%ux%u bayer %u %s -> %ux%u zoom %.2f%s%s bgra: %016llx\n", f.width, f.height, bayer,
						    noise ? "noise" : "ramps", w, h, zooms[zi], k & 1 ? " turned" : "", k & 2 ? " lsc" : "",
						    (unsigned long long)hb);
						all = fnv(all, (const uint8_t *)&hb, sizeof(hb));
						free(bgra);
						size_t ys = w + 3, uvs = ((w + 1) & ~1u) + 3;
						uint8_t *y = malloc(ys * h), *uv = malloc(uvs * ((h + 1) / 2));

						memset(y, 0xa5, ys * h);
						memset(uv, 0xa5, uvs * ((h + 1) / 2));
						isp_render_still_nv12(&isp, &f, raw, y, ys, uv, uvs, w, h, 0, h, false);
						uint64_t hs = fnv(fnv(0xcbf29ce484222325ull, y, ys * h), uv, uvs * ((h + 1) / 2));

						printf("%ux%u bayer %u %s -> %ux%u zoom %.2f%s%s still: %016llx\n", f.width, f.height, bayer,
						    noise ? "noise" : "ramps", w, h, zooms[zi], k & 1 ? " turned" : "", k & 2 ? " lsc" : "",
						    (unsigned long long)hs);
						all = fnv(all, (const uint8_t *)&hs, sizeof(hs));
						free(y), free(uv);
						pictures += 2;
					}
				}
				free(raw);
			}
		}
	}
	printf("camera_isp_same_test: %u pictures (%u by render_nv12_bilinear() itself), all: %016llx\n", pictures, bilinear,
	    (unsigned long long)all);
	return 0;
}
