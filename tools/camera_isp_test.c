// SPDX-License-Identifier: MIT-0
/*
 * tools/camera_isp_test.c: the software ISP that makes the S9's camera pictures (userland/src/camera_isp.c) on this
 * machine, against frames made here (RAW10 as /dev/hakios-camera gives it: four pixels in five bytes). No phone, no
 * capture graph. What it holds the ISP to:
 *
 *   levels    a flat grey field comes out the grey sRGB's curve says, in full range (420f) and in video range (420v),
 *             with Cb = Cr = 128; and isp_measure() says the level that was put in
 *   colours   the primaries come out BT.601's Y, Cb, Cr (what CoreVideo's 420f and 420v mean) within a step
 *   gains     the white balance, the digital gain and the colour matrix are in the picture, and a saturated part is
 *             white: against numbers worked out here, on every path
 *   orders    the four Bayer orders of the same scene make the same picture
 *   pieces    the picture made in eight pieces (camera_device.c's render_piece(): dispatch_apply over bands of rows)
 *             is, byte for byte, the picture made in one; odd heights too
 *   turned    a sensor mounted the other way up: the picture is the other one turned half round
 *   edges     nothing is written outside the rows and columns asked for (strides wider than the picture, guard bytes;
 *             the address sanitizer has the rest)
 *   bgra      the BGRA picture and the NV12 one are the same picture (BT.601 of one is the other's luma)
 *   paths     every quicker way round (the magnified one; with -DHAVE_ISP_UPSTREAM the nearest and bilinear ones that
 *             cam_upstream=1 turns on) makes the picture the reference way (render_line()) makes, within the steps said
 *             at each check
 *
 * usage: camera_isp_test [bench]      (bench: the paths' time per picture on this machine, 1504x1128 from 4032x3024;
 *                                      said, not judged: it is not the phone's)
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "camera_isp.h"

#ifdef HAVE_ISP_UPSTREAM
extern bool isp_reference;      /* camera_isp.c's: the moving picture the long way round */
#endif

static int failures, checks;

#define CHECK(cond, ...) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

/* ---- frames --------------------------------------------------------------------------------------------- */

struct frame {
	struct hakios_camera_frame f;
	uint8_t *raw;
};

/* a scene: the sensor's value above black (0 to 959) of colour c (0 R, 1 G, 2 B) at cell (cx, cy) of cw x ch */
typedef int (*scene_fn)(int c, uint32_t cx, uint32_t cy, uint32_t cw, uint32_t ch, const int *arg);

static int
scene_flat(int c, uint32_t cx, uint32_t cy, uint32_t cw, uint32_t ch, const int *arg)
{
	(void)cx, (void)cy, (void)cw, (void)ch;
	return arg[c];
}

/* smooth in both directions, each colour its own slope: no two neighbouring cells more than a few steps apart */
static int
scene_ramp(int c, uint32_t cx, uint32_t cy, uint32_t cw, uint32_t ch, const int *arg)
{
	(void)arg;
	double u = (double)cx / (cw - 1), v = (double)cy / (ch - 1);

	return (int)(c == 0 ? 60 + 800 * u : c == 1 ? 60 + 500 * v + 300 * u : 860 - 700 * v);
}

/* four quarters of different colours: edges for the paths to disagree at, if they place cells differently */
static int
scene_quarters(int c, uint32_t cx, uint32_t cy, uint32_t cw, uint32_t ch, const int *arg)
{
	static const int q[4][3] = { { 800, 120, 90 }, { 100, 700, 150 }, { 80, 160, 820 }, { 500, 500, 500 } };

	(void)arg;
	return q[(cy >= ch / 2) * 2 + (cx >= cw / 2)][c];
}

static struct frame
frame_make(uint32_t width, uint32_t height, uint32_t bayer, scene_fn scene, const int *arg)
{
	static const int red[4] = { 0, 1, 2, 3 }, blue[4] = { 3, 2, 1, 0 };
	struct frame fr;
	uint32_t stride = width / 4 * 5 + 3;    /* (wider than the pixels, as a sensor's lines are) */

	memset(&fr, 0, sizeof(fr));
	memcpy(fr.f.magic, HAKIOS_CAMERA_MAGIC, 8);
	fr.f.header_bytes = sizeof(fr.f);
	fr.f.width = width;
	fr.f.height = height;
	fr.f.stride = stride;
	fr.f.format = 1;
	fr.f.bayer = bayer;
	fr.f.black = 64;
	fr.f.sensor = 1;
	fr.raw = calloc((size_t)stride, height);
	for (uint32_t y = 0; y < height; y++) {
		for (uint32_t x = 0; x < width; x++) {
			int site = (y & 1) * 2 + (x & 1), c = site == red[bayer] ? 0 : site == blue[bayer] ? 2 : 1;
			int v = scene(c, x / 2, y / 2, width / 2, height / 2, arg) + 64;
			uint8_t *g = fr.raw + (size_t)y * stride + (x >> 2) * 5;

			v = v < 0 ? 0 : v > 1023 ? 1023 : v;
			g[x & 3] = (uint8_t)(v >> 2);
			g[4] = (uint8_t)(g[4] | (v & 3) << ((x & 3) * 2));
		}
	}
	return fr;
}

/* ---- pictures ------------------------------------------------------------------------------------------- */

#define GUARD   0xa5

struct picture {
	uint32_t width, height;
	size_t y_stride, uv_stride;
	uint8_t *y, *uv;                /* exactly the planes' bytes, so that the address sanitizer has anything past them */
};

static struct picture
picture_make(uint32_t width, uint32_t height, size_t pad)
{
	struct picture p = { width, height, width + pad, ((width + 1) & ~1u) + pad, NULL, NULL };

	p.y = malloc(p.y_stride * height);
	p.uv = malloc(p.uv_stride * ((height + 1) / 2));
	memset(p.y, GUARD, p.y_stride * height);
	memset(p.uv, GUARD, p.uv_stride * ((height + 1) / 2));
	return p;
}

static void
picture_free(struct picture *p)
{
	free(p->y);
	free(p->uv);
}

/* the bytes between a line's pixels and the next line's are as they were: how many are not */
static unsigned
picture_guard_broken(const struct picture *p)
{
	unsigned broken = 0;

	for (uint32_t r = 0; r < p->height; r++) {
		for (size_t x = p->width; x < p->y_stride; x++) {
			broken += p->y[r * p->y_stride + x] != GUARD;
		}
	}
	for (uint32_t r = 0; r < (p->height + 1) / 2; r++) {
		for (size_t x = (p->width + 1) & ~1u; x < p->uv_stride; x++) {
			broken += p->uv[r * p->uv_stride + x] != GUARD;
		}
	}
	return broken;
}

enum path { PATH_USUAL, PATH_REFERENCE, PATH_UPSTREAM };

/* the picture by one of the ways round, in `pieces' bands of rows as camera_device.c's render_piece() cuts them */
static void
render(const struct isp *isp, const struct frame *fr, struct picture *p, bool video_range, uint32_t pieces, enum path path)
{
	uint32_t rows = (p->height + pieces - 1) / pieces;

	if (path == PATH_REFERENCE) {
		setenv("HAKIOS_ISP_SLOW", "1", 1);
	} else {
		unsetenv("HAKIOS_ISP_SLOW");
	}
#ifdef HAVE_ISP_UPSTREAM
	isp_upstream = path == PATH_UPSTREAM;
	isp_reference = path == PATH_REFERENCE;
#endif
	for (uint32_t i = 0; i < pieces; i++) {
		uint32_t first = i * rows, end = first + rows;

		first &= ~1u;
		end = i + 1 == pieces ? p->height : end & ~1u;
		if (first >= p->height) {
			continue;
		}
		isp_render_nv12(isp, &fr->f, fr->raw, p->y, p->y_stride, p->uv, p->uv_stride, p->width, p->height, first, end,
		    video_range);
	}
	unsetenv("HAKIOS_ISP_SLOW");
#ifdef HAVE_ISP_UPSTREAM
	isp_upstream = isp_reference = false;
#endif
}

/* the most two pictures of one size differ by, luma and chroma apart; the pixels that differ at all, and by over 2 steps */
static unsigned diff_far;

static void
picture_diff(const struct picture *a, const struct picture *b, int *luma, int *chroma, unsigned *differing)
{
	*luma = *chroma = 0;
	*differing = 0;
	diff_far = 0;
	for (uint32_t r = 0; r < a->height; r++) {
		for (uint32_t x = 0; x < a->width; x++) {
			int d = abs(a->y[r * a->y_stride + x] - b->y[r * b->y_stride + x]);

			*luma = d > *luma ? d : *luma;
			*differing += d != 0;
			diff_far += d > 2;
		}
	}
	for (uint32_t r = 0; r < (a->height + 1) / 2; r++) {
		for (uint32_t x = 0; x < ((a->width + 1) & ~1u); x++) {
			int d = abs(a->uv[r * a->uv_stride + x] - b->uv[r * b->uv_stride + x]);

			*chroma = d > *chroma ? d : *chroma;
		}
	}
}

/* sRGB's curve of a sensor value above black (white at 959), 0 to 255: worked out here, not read from the ISP */
static int
srgb8(int above_black)
{
	double v = above_black >= 959 ? 1 : above_black <= 0 ? 0 : above_black / 959.0;

	v = v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1 / 2.4) - 0.055;
	return (int)(v * 255 + 0.5);
}

/* BT.601's Y, Cb, Cr of 8-bit R, G, B, full or video range, unrounded */
static void
bt601(const int rgb[3], bool video_range, double out[3])
{
	double y = 0.299 * rgb[0] + 0.587 * rgb[1] + 0.114 * rgb[2];
	double cb = (rgb[2] - y) / 1.772, cr = (rgb[0] - y) / 1.402;

	out[0] = video_range ? 16 + y * 219 / 255 : y;
	out[1] = 128 + (video_range ? cb * 224 / 255 : cb);
	out[2] = 128 + (video_range ? cr * 224 / 255 : cr);
}

/* ---- the checks ----------------------------------------------------------------------------------------- */

static const char *const path_name[] = { "usual", "reference", "upstream" };

#ifdef HAVE_ISP_UPSTREAM
#define PATHS   3
#else
#define PATHS   2
#endif

static void
test_levels(void)
{
	static const int levels[] = { 0, 1, 37, 100, 239, 480, 700, 958, 959 };
	struct isp isp;

	isp_init(&isp);
	for (size_t i = 0; i < sizeof(levels) / sizeof(levels[0]); i++) {
		int arg[3] = { levels[i], levels[i], levels[i] }, want = srgb8(levels[i]);
		struct frame fr = frame_make(320, 240, (uint32_t)i & 3, scene_flat, arg);
		struct isp_stats st;

		for (int path = 0; path < PATHS; path++) {
			for (int video = 0; video < 2; video++) {
				/* (smaller than the cells: the scaled-down ways; larger: the magnified one) */
				for (int big = 0; big < 2; big++) {
					struct picture p = picture_make(big ? 208 : 104, big ? 156 : 78, 5);
					double ycc[3];
					int rgb[3] = { want, want, want }, worst = 0, worst_c = 0;

					bt601(rgb, video, ycc);
					render(&isp, &fr, &p, video, 1, path);
					for (uint32_t r = 0; r < p.height; r++) {
						for (uint32_t x = 0; x < p.width; x++) {
							int d = abs(p.y[r * p.y_stride + x] - (int)(ycc[0] + 0.5));

							worst = d > worst ? d : worst;
						}
					}
					for (uint32_t r = 0; r < p.height / 2; r++) {
						for (uint32_t x = 0; x < p.width; x++) {
							int d = abs(p.uv[r * p.uv_stride + x] - 128);

							worst_c = d > worst_c ? d : worst_c;
						}
					}
					CHECK(worst == 0, "levels: grey %d (%s, %s, %s): luma is %d off sRGB's %d", levels[i],
					    path_name[path], video ? "420v" : "420f", big ? "magnified" : "scaled down", worst,
					    (int)(ycc[0] + 0.5));
					CHECK(worst_c == 0, "levels: grey %d (%s, %s, %s): chroma is %d off 128", levels[i], path_name[path],
					    video ? "420v" : "420f", big ? "magnified" : "scaled down", worst_c);
					CHECK(picture_guard_broken(&p) == 0, "levels: %u bytes written past the lines' ends",
					    picture_guard_broken(&p));
					picture_free(&p);
				}
			}
		}
		for (int up = 0; up < PATHS - 1; up++) {
#ifdef HAVE_ISP_UPSTREAM
			isp_upstream = up;
#endif
			isp_measure(&isp, &fr.f, fr.raw, &st);
			CHECK(st.cells > 0 && fabs(st.mean[0] - levels[i]) < 0.01 && fabs(st.mean[1] - levels[i]) < 0.51 &&
			    fabs(st.mean[2] - levels[i]) < 0.01, "levels: isp_measure%s says R %.2f G %.2f B %.2f of a field of %d",
			    up ? " (isp_upstream)" : "", st.mean[0], st.mean[1], st.mean[2], levels[i]);
		}
#ifdef HAVE_ISP_UPSTREAM
		isp_upstream = false;
#endif
		free(fr.raw);
	}
}

static void
test_colours(void)
{
	static const int scenes[][3] = { { 959, 0, 0 }, { 0, 959, 0 }, { 0, 0, 959 }, { 959, 959, 0 }, { 480, 100, 700 },
		{ 100, 480, 239 } };
	struct isp isp;

	isp_init(&isp);
	for (size_t i = 0; i < sizeof(scenes) / sizeof(scenes[0]); i++) {
		struct frame fr = frame_make(320, 240, (uint32_t)i & 3, scene_flat, scenes[i]);
		int rgb[3] = { srgb8(scenes[i][0]), srgb8(scenes[i][1]), srgb8(scenes[i][2]) };

		for (int path = 0; path < PATHS; path++) {
			for (int video = 0; video < 2; video++) {
				struct picture p = picture_make(104, 78, 3);
				double want[3];

				bt601(rgb, video, want);
				render(&isp, &fr, &p, video, 1, path);
				for (int c = 0; c < 3; c++) {
					want[c] = want[c] < 0 ? 0 : want[c] > 255 ? 255 : want[c];
				}
				/* (the middle of the picture: every pixel of a flat field is the same, checked in test_levels' way) */
				int y = p.y[39 * p.y_stride + 52], cb = p.uv[19 * p.uv_stride + 52], cr = p.uv[19 * p.uv_stride + 53];

				CHECK(fabs(y - want[0]) <= 1.0 && fabs(cb - want[1]) <= 1.0 && fabs(cr - want[2]) <= 1.0,
				    "colours: R %d G %d B %d (%s, %s): Y %d Cb %d Cr %d, BT.601 says %.1f %.1f %.1f", scenes[i][0],
				    scenes[i][1], scenes[i][2], path_name[path], video ? "420v" : "420f", y, cb, cr, want[0], want[1],
				    want[2]);
				if (video) {
					CHECK(y >= 16 && y <= 235 && cb >= 16 && cb <= 240 && cr >= 16 && cr <= 240,
					    "colours: 420v out of its range: Y %d Cb %d Cr %d", y, cb, cr);
				}
				picture_free(&p);
			}
		}
		free(fr.raw);
	}
}

/*
 * The gains, against numbers worked out here (not against another path): a sensor's grey under a light -- red and blue
 * lower than green -- comes out grey with the white balance that undoes it; the digital gain is light; a saturated
 * part is white, not pink (every colour cut at the least-gained one's white); the colour matrix is applied (one that
 * swaps red and blue swaps them).
 */
static void
test_gains(void)
{
	static const struct {
		int sensor[3];
		float wb[3], digital;
		int ccm;                /* 0: none; 1: one that swaps red and blue; 2: one that mixes (rows summing to 1) */
		int rgb[3];             /* the picture's R, G, B above black, before the curve */
		const char *what;
	} cases[] = {
		{ { 200, 400, 300 }, { 2.0f, 1.0f, 4.0f / 3 }, 1, 0, { 400, 400, 400 }, "a grey under a warm light" },
		{ { 100, 200, 150 }, { 2.0f, 1.0f, 4.0f / 3 }, 2, 0, { 400, 400, 400 }, "the same, half the light, digital 2x" },
		{ { 959, 959, 959 }, { 2.0f, 1.0f, 1.5f }, 1, 0, { 959, 959, 959 }, "saturated: white" },
		{ { 959, 959, 959 }, { 2.0f, 1.0f, 1.5f }, 1, 2, { 959, 959, 959 }, "saturated, a mixing matrix: white, not pink" },
		{ { 200, 400, 300 }, { 2.0f, 1.0f, 4.0f / 3 }, 1, 2, { 400, 400, 400 }, "a grey, a mixing matrix: still grey" },
		{ { 120, 500, 200 }, { 1.5f, 1.0f, 2.0f }, 1, 0, { 180, 500, 400 }, "a colour" },
		{ { 120, 500, 200 }, { 1.5f, 1.0f, 2.0f }, 1, 1, { 400, 500, 180 }, "a colour, the matrix swapping red and blue" },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct frame fr = frame_make(320, 240, (uint32_t)i & 3, scene_flat, cases[i].sensor);
		int rgb[3] = { srgb8(cases[i].rgb[0]), srgb8(cases[i].rgb[1]), srgb8(cases[i].rgb[2]) };
		struct isp isp;

		isp_init(&isp);
		memcpy(isp.wb, cases[i].wb, sizeof(isp.wb));
		isp.digital = cases[i].digital;
		if (cases[i].ccm == 1) {
			isp_set_ccm(&isp, (const float[9]){ 0, 0, 1, 0, 1, 0, 1, 0, 0 });
		} else if (cases[i].ccm == 2) {
			isp_set_ccm(&isp, (const float[9]){ 1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f });
		}
		for (int path = 0; path < PATHS; path++) {
			for (int big = 0; big < 2; big++) {
				struct picture p = picture_make(big ? 208 : 104, big ? 156 : 78, 0);
				double want[3];

				bt601(rgb, false, want);
				render(&isp, &fr, &p, false, 8, path);
				int y = p.y[(p.height / 2) * p.y_stride + p.width / 2], cb = p.uv[(p.height / 4) * p.uv_stride + (p.width / 2 & ~1u)],
				    cr = p.uv[(p.height / 4) * p.uv_stride + (p.width / 2 & ~1u) + 1];

				CHECK(fabs(y - want[0]) <= 1.5 && fabs(cb - want[1]) <= 1.5 && fabs(cr - want[2]) <= 1.5,
				    "gains: %s (%s, %s): Y %d Cb %d Cr %d, should be %.1f %.1f %.1f", cases[i].what, path_name[path],
				    big ? "magnified" : "scaled down", y, cb, cr, want[0], want[1], want[2]);
				picture_free(&p);
			}
		}
		free(fr.raw);
	}
}

static void
test_orders(void)
{
	struct isp isp;
	struct picture first[PATHS];

	isp_init(&isp);
	for (uint32_t bayer = 0; bayer < 4; bayer++) {
		struct frame fr = frame_make(320, 240, bayer, scene_ramp, NULL);

		for (int path = 0; path < PATHS; path++) {
			struct picture p = picture_make(104, 78, 0);
			int luma, chroma;
			unsigned n;

			render(&isp, &fr, &p, false, 1, path);
			if (bayer == 0) {
				first[path] = p;
				continue;
			}
			picture_diff(&first[path], &p, &luma, &chroma, &n);
			CHECK(luma == 0 && chroma == 0, "orders: Bayer order %u's picture (%s) is not order 0's: luma %d, chroma %d off",
			    bayer, path_name[path], luma, chroma);
			picture_free(&p);
		}
		free(fr.raw);
	}
	for (int path = 0; path < PATHS; path++) {
		picture_free(&first[path]);
	}
}

static void
test_pieces(void)
{
	static const uint32_t sizes[][2] = { { 104, 78 }, { 94, 71 }, { 188, 141 }, { 208, 156 }, { 64, 10 }, { 300, 225 } };
	struct isp isp;
	struct frame fr = frame_make(320, 240, 1, scene_ramp, NULL);

	isp_init(&isp);
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		for (int path = 0; path < PATHS; path++) {
			for (int turned = 0; turned < 2; turned++) {
				struct picture one = picture_make(sizes[i][0], sizes[i][1], 7), eight = picture_make(sizes[i][0], sizes[i][1], 7);
				int luma, chroma;
				unsigned n;

				isp.turned = turned;
				render(&isp, &fr, &one, false, 1, path);
				render(&isp, &fr, &eight, false, 8, path);
				picture_diff(&one, &eight, &luma, &chroma, &n);
				CHECK(luma == 0 && chroma == 0, "pieces: %ux%u (%s%s) in eight pieces is not the picture in one: luma %d, "
				    "chroma %d off, %u pixels", sizes[i][0], sizes[i][1], path_name[path], turned ? ", turned" : "", luma,
				    chroma, n);
				CHECK(picture_guard_broken(&one) == 0 && picture_guard_broken(&eight) == 0,
				    "pieces: %ux%u (%s): bytes written past the lines' ends", sizes[i][0], sizes[i][1], path_name[path]);
				/* every byte of the picture was written (none is still the guard's: a ramp has no 0xa5 run of a line) */
				unsigned unwritten = 0;

				for (uint32_t r = 0; r < eight.height; r++) {
					unsigned guards = 0;

					for (uint32_t x = 0; x < eight.width; x++) {
						guards += eight.y[r * eight.y_stride + x] == GUARD;
					}
					unwritten += guards == eight.width;
				}
				CHECK(unwritten == 0, "pieces: %ux%u (%s): %u lines of the picture were never written", sizes[i][0],
				    sizes[i][1], path_name[path], unwritten);
				picture_free(&one);
				picture_free(&eight);
			}
		}
	}
	isp.turned = false;
	free(fr.raw);
}

static void
test_turned(void)
{
	static const uint32_t sizes[][2] = { { 104, 78 }, { 208, 156 } };
	struct isp isp;
	struct frame fr = frame_make(320, 240, 2, scene_quarters, NULL);

	isp_init(&isp);
	for (size_t i = 0; i < 2; i++) {
		for (int path = 0; path < PATHS; path++) {
			struct picture up = picture_make(sizes[i][0], sizes[i][1], 0), down = picture_make(sizes[i][0], sizes[i][1], 0);
			int worst = 0, worst_c = 0;

			isp.turned = false;
			render(&isp, &fr, &up, false, 1, path);
			isp.turned = true;
			render(&isp, &fr, &down, false, 1, path);
			isp.turned = false;
			for (uint32_t r = 0; r < up.height; r++) {
				for (uint32_t x = 0; x < up.width; x++) {
					int d = abs(up.y[r * up.y_stride + x] - down.y[(up.height - 1 - r) * down.y_stride + (up.width - 1 - x)]);

					worst = d > worst ? d : worst;
				}
			}
			for (uint32_t r = 0; r < up.height / 2; r++) {
				for (uint32_t x = 0; x < up.width / 2; x++) {
					for (int c = 0; c < 2; c++) {
						int d = abs(up.uv[r * up.uv_stride + 2 * x + c] -
						    down.uv[(up.height / 2 - 1 - r) * down.uv_stride + 2 * (up.width / 2 - 1 - x) + c]);

						worst_c = d > worst_c ? d : worst_c;
					}
				}
			}
			CHECK(worst == 0 && worst_c == 0, "turned: %ux%u (%s): the turned picture is not the other turned half round: "
			    "luma %d, chroma %d off", sizes[i][0], sizes[i][1], path_name[path], worst, worst_c);
			picture_free(&up);
			picture_free(&down);
		}
	}
	free(fr.raw);
}

static void
test_bgra(void)
{
	static const int32_t k[3] = { 19595, 38470, 7471 };
	struct isp isp;
	struct frame fr = frame_make(320, 240, 3, scene_ramp, NULL);
	const uint32_t w = 104, h = 78;
	const size_t stride = w * 4 + 12;
	struct picture p = picture_make(w, h, 0);
	uint8_t *bgra = malloc(stride * h);
	int worst = 0;
	unsigned guard = 0, alpha = 0;

	isp_init(&isp);
	memset(bgra, GUARD, stride * h);
	render(&isp, &fr, &p, false, 1, PATH_REFERENCE);
	isp_render_bgra(&isp, &fr.f, fr.raw, bgra, stride, w, h, 0, h / 2);
	isp_render_bgra(&isp, &fr.f, fr.raw, bgra, stride, w, h, h / 2, h);
	for (uint32_t r = 0; r < h; r++) {
		for (uint32_t x = 0; x < w; x++) {
			const uint8_t *px = bgra + r * stride + 4 * x;
			int y = (k[0] * px[2] + k[1] * px[1] + k[2] * px[0] + 32768) >> 16, d = abs(y - p.y[r * p.y_stride + x]);

			worst = d > worst ? d : worst;
			alpha += px[3] != 255;
		}
		for (size_t x = (size_t)w * 4; x < stride; x++) {
			guard += bgra[r * stride + x] != GUARD;
		}
	}
	CHECK(worst == 0, "bgra: BT.601's luma of the BGRA picture is %d off the NV12 picture's", worst);
	CHECK(alpha == 0 && guard == 0, "bgra: %u pixels not opaque, %u bytes written past the lines' ends", alpha, guard);
	free(bgra);
	picture_free(&p);
	free(fr.raw);
}

/*
 * The quicker ways against render_line()'s. What each is allowed:
 *   scaled down (a picture no larger than the crop's cells): main's usual way IS the reference; upstream's nearest way is
 *     "the same picture as render_line() and nv12_pair() make", in 1/256ths: within 2 steps, edges included (the same
 *     cell for every pixel);
 *   magnified (main's render_nv12_magnified(), upstream's bilinear): the blend is of 8-bit values, after the curve, where
 *     the reference blends the sensor's values and then curves. On a ramp that is within 2 steps, except along the line
 *     where a colour reaches white or black (the clip is a kink the two blends take differently): up to 4 steps there,
 *     and that line is at most 2 pixels in a thousand.
 * The numbers are what the paths measured on 12 December 2026 (the worst: luma 4, 66 of 67800 pixels over 2): a path that
 * drifts further has changed.
 */
static void
test_paths(void)
{
	static const struct {
		uint32_t w, h;
		float zoom;
		scene_fn scene;
		const char *what;
		int luma, chroma;       /* the most a quick path may be off the reference ... */
		unsigned far_permille;  /* ... and how many pixels in a thousand may be over 2 steps of luma off */
	} cases[] = {
		{ 104, 78, 1, scene_ramp, "ramp, scaled down", 2, 2, 0 },
		{ 160, 120, 1, scene_ramp, "ramp, a pixel a cell", 2, 2, 0 },
		{ 104, 78, 1, scene_quarters, "quarters, scaled down", 2, 2, 0 },
		{ 208, 156, 1, scene_ramp, "ramp, magnified 1.3x", 4, 4, 2 },
		{ 104, 78, 3, scene_ramp, "ramp, zoomed 3x (magnified)", 4, 4, 2 },
		{ 300, 226, 1, scene_ramp, "ramp, magnified 1.9x", 4, 4, 2 },
	};
	struct isp isp;

	isp_init(&isp);
	/* (a white balance and a colour matrix that are not 1: the paths fold them in differently) */
	isp.wb[0] = 1.9f;
	isp.wb[2] = 1.4f;
	isp.digital = 1.1f;
	isp_set_ccm(&isp, (const float[9]){ 1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f });
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct frame fr = frame_make(320, 240, (uint32_t)i & 3, cases[i].scene, NULL);
		struct picture ref = picture_make(cases[i].w, cases[i].h, 4);

		isp.zoom = cases[i].zoom;
		render(&isp, &fr, &ref, i & 1, 1, PATH_REFERENCE);
		for (int path = 0; path < PATHS; path++) {
			struct picture p = picture_make(cases[i].w, cases[i].h, 4);
			int luma, chroma;
			unsigned n;

			if (path == PATH_REFERENCE) {
				picture_free(&p);
				continue;
			}
			render(&isp, &fr, &p, i & 1, 8, path);
			picture_diff(&ref, &p, &luma, &chroma, &n);
			CHECK(luma <= cases[i].luma && chroma <= cases[i].chroma &&
			    diff_far * 1000 <= cases[i].far_permille * cases[i].w * cases[i].h, "paths: %s (%ux%u), the %s way: luma %d "
			    "(allowed %d), chroma %d (allowed %d) off the reference; %u pixels differ, %u by over 2 steps (allowed %u in "
			    "1000)", cases[i].what, cases[i].w, cases[i].h, path_name[path], luma, cases[i].luma, chroma, cases[i].chroma,
			    n, diff_far, cases[i].far_permille);
			CHECK(picture_guard_broken(&p) == 0, "paths: %s, the %s way: bytes written past the lines' ends", cases[i].what,
			    path_name[path]);
			if (getenv("CAMERA_ISP_TEST_SAY") != NULL) {
				printf("     paths: %-30s %-9s luma %d chroma %d (%u of %u pixels differ, %u by over 2)\n", cases[i].what,
				    path_name[path], luma, chroma, n, cases[i].w * cases[i].h, diff_far);
			}
			picture_free(&p);
		}
		picture_free(&ref);
		free(fr.raw);
	}
}

/* lens shading on (a grid that brightens the corners): the paths still agree, and the middle is as it was */
static void
test_shading(void)
{
	struct isp isp;
	int grey[3] = { 300, 300, 300 };
	struct frame fr = frame_make(320, 240, 0, scene_flat, grey);

	isp_init(&isp);
	isp.lsc.on = true;
	for (int c = 0; c < 3; c++) {
		for (int gy = 0; gy < LSC_H; gy++) {
			for (int gx = 0; gx < LSC_W; gx++) {
				double u = (gx - (LSC_W - 1) / 2.0) / ((LSC_W - 1) / 2.0), v = (gy - (LSC_H - 1) / 2.0) / ((LSC_H - 1) / 2.0);

				isp.lsc.gain[c][gy][gx] = (float)(1 + 0.8 * (u * u + v * v) / 2);
			}
		}
	}
	for (int big = 0; big < 2; big++) {
		struct picture ref = picture_make(big ? 208 : 104, big ? 156 : 78, 0);

		render(&isp, &fr, &ref, false, 1, PATH_REFERENCE);
		int mid = ref.y[(ref.height / 2) * ref.y_stride + ref.width / 2], corner = ref.y[0];

		CHECK(abs(mid - srgb8(300)) <= 1 && corner > mid + 20, "shading: the middle is %d (sRGB's %d) and the corner %d: "
		    "the grid's gains are not in the picture", mid, srgb8(300), corner);
		for (int path = 0; path < PATHS; path++) {
			struct picture p = picture_make(ref.width, ref.height, 0);
			int luma, chroma;
			unsigned n;

			render(&isp, &fr, &p, false, 8, path);
			picture_diff(&ref, &p, &luma, &chroma, &n);
			CHECK(luma <= 2 && chroma <= 2, "shading: %s, the %s way: luma %d, chroma %d off the reference (allowed 2)",
			    big ? "magnified" : "scaled down", path_name[path], luma, chroma);
			picture_free(&p);
		}
		picture_free(&ref);
	}
	free(fr.raw);
}

static double
now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void
bench(void)
{
	struct isp isp;
	struct frame fr = frame_make(4032, 3024, 0, scene_ramp, NULL);

	isp_init(&isp);
	isp.wb[0] = 1.9f;
	isp.wb[2] = 1.4f;
	printf("the moving picture, 1504x1128 420f from 4032x3024 RAW10, one thread, this machine (not the phone):\n");
	for (int tuned = 0; tuned < 2; tuned++) {
	if (tuned) {
		/* as with a camera's tuning loaded: a colour matrix that is not 1 and the lens shading on */
		isp_set_ccm(&isp, (const float[9]){ 1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f });
		isp.lsc.on = true;
		for (int c = 0; c < 3; c++) {
			for (int gy = 0; gy < LSC_H; gy++) {
				for (int gx = 0; gx < LSC_W; gx++) {
					isp.lsc.gain[c][gy][gx] = 1 + 0.02f * (float)(abs(gx - LSC_W / 2) + abs(gy - LSC_H / 2));
				}
			}
		}
	}
	printf(" %s:\n", tuned ? "with a colour matrix and lens shading (a tuning loaded)" : "no colour matrix, no lens shading");
	for (int path = 0; path < PATHS; path++) {
		struct picture p = picture_make(1504, 1128, 0);
		double t0 = now_ms();
		int n = 0;

		while (now_ms() - t0 < 1500) {
			render(&isp, &fr, &p, false, 8, path);
			n++;
		}
		printf("  the %-9s way: %6.1f ms a picture\n", path_name[path], (now_ms() - t0) / n);
		picture_free(&p);
	}
	}
	free(fr.raw);
}

int
main(int argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "bench") == 0) {
		bench();
		return 0;
	}
	test_levels();
	test_colours();
	test_gains();
	test_orders();
	test_pieces();
	test_turned();
	test_bgra();
	test_paths();
	test_shading();
	printf("camera_isp_test: %d checks, %d failed%s\n", checks, failures,
#ifdef HAVE_ISP_UPSTREAM
	    " (cam_upstream's nearest and bilinear paths included)"
#else
	    " (no isp_upstream in this tree: the usual and the reference paths)"
#endif
	    );
	return failures != 0;
}
