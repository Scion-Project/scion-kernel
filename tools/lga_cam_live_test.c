// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's camera pictures made the frames iOS reads, on a computer (tools/lga-cam-live-test.sh, under the sanitizers):
 * drivers/camera/lga/live/hakios.lga_cam_view.h. Every sample is compared with the plain sum of its four, for both places
 * the hardware may keep a sample's ten bits in; the order of the colours is asked of all four orders and of pictures that
 * are none.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.lga_cam_view.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static void
numbers(void)
{
	bool seen[LGA_CAMS] = { false };
	for (uint32_t which = 1; which <= 4; which++) {
		const unsigned cam = lga_cam_numbered(which);
		CHECK(cam < LGA_CAMS && !seen[cam] && lga_cam_number(cam) == which, "a camera for each number, and back");
		seen[cam < LGA_CAMS ? cam : 0] = true;
	}
	CHECK(lga_cam_numbered(1) == LGA_CAM_MAIN && lga_cam_numbered(2) == LGA_CAM_FRONT && lga_cam_numbered(3) == LGA_CAM_ULTRAWIDE, "the usual three");
	CHECK(lga_cam_numbered(0) == LGA_CAMS && lga_cam_numbered(5) == LGA_CAMS && lga_cam_numbered(~0u) == LGA_CAMS, "no macro camera, nor a fifth");
}

static void
views(void)
{
	static const struct { uint32_t half_w, half_h, full_w, full_h; } want[LGA_CAMS] = {
		[LGA_CAM_MAIN] = { 2000, 1500, 4000, 3000 }, [LGA_CAM_ULTRAWIDE] = { 2104, 1560, 4032, 3024 },
		[LGA_CAM_TELE] = { 1988, 1368, 3976, 2736 }, [LGA_CAM_FRONT] = { 1920, 1368, 3840, 2736 },
	};
	for (unsigned cam = 0; cam < LGA_CAMS; cam++) {
		const struct lga_cam_mode *m = lga_cam_mode(cam);
		const struct lga_cam_view h = lga_cam_view(m, true), f = lga_cam_view(m, false);
		CHECK(h.half && h.width == want[cam].half_w && h.height == want[cam].half_h && h.taken_width == m->width && h.taken_height == m->height, "half of all of it");
		CHECK(!f.half && f.width == want[cam].full_w && f.height == want[cam].full_h && f.taken_width == f.width && f.taken_height == f.height, "the whole");
		CHECK(h.width % 4 == 0 && f.width % 4 == 0 && f.width <= 4096 && h.height % 2 == 0 && f.height % 2 == 0, "what RAW10 and the pattern need");
		CHECK(h.width * 2 <= h.taken_width && h.height * 2 <= h.taken_height && h.height % 2 == 0 && m->height % 4 == 0, "no line past the last");
	}
}

/* a small picture of noise, each buffer of exactly its size */
static void
taken(unsigned shift, bool half)
{
	const uint32_t w = 48, h = 24, stride = 128;            /* a line's end is not the next one's start */
	const struct lga_cam_view v = { .taken_width = w, .taken_height = h, .width = half ? w / 2 : w, .height = half ? h / 2 : h, .half = half };
	uint16_t *in = malloc((size_t)stride * h), *out = malloc((size_t)v.width * v.height * 2);
	bool right = true;
	for (uint32_t i = 0; i < stride / 2 * h; i++) {
		in[i] = (uint16_t)((unsigned)(i % 7 == 0 ? 1023 : i % 11 == 0 ? 0 : rand() & 1023) << shift | (shift == 0 ? 0 : (unsigned)rand() & 63));
	}
	lga_cam_take(out, in, stride, &v, shift);
	for (uint32_t y = 0; y < v.height; y++) {
		for (uint32_t x = 0; x < v.width; x++) {
			unsigned want = 0;
			for (unsigned k = 0; k < (half ? 4u : 1u); k++) {
				const uint32_t from_y = half ? y / 2 * 4 + y % 2 + (k >> 1) * 2 : y, from_x = half ? x / 2 * 4 + x % 2 + (k & 1) * 2 : x;
				want += in[from_y * (stride / 2) + from_x] >> shift;
			}
			right = right && out[y * v.width + x] == (half ? (want + 2) / 4 : want);
		}
	}
	CHECK(right, half ? "each sample the mean of its four" : "each sample itself");
	free(in);
	free(out);
}

static struct lga_fe_judged
flat(const uint16_t level[4], unsigned shift)
{
	struct lga_fe_judged j = { .shift = (int)shift };
	for (unsigned place = 0; place < 4; place++) {
		j.least[place] = j.most[place] = j.mean[place] = (uint16_t)(level[place] << shift);
	}
	return j;
}

static void
orders(void)
{
	/* sys/hakios.camera.h's, by place: even line even column, even odd, odd even, odd odd */
	static const uint16_t R = 0x300, G = 0x200, H = 0x180, B = 0x100;       /* G: red's line's green */
	const uint16_t is[4][4] = { { R, G, H, B }, { G, R, B, H }, { H, B, R, G }, { B, H, G, R } };
	struct lga_fe_judged j;
	for (int order = 0; order < 4; order++) {
		for (unsigned shift = 0; shift <= 6; shift += 6) {
			j = flat(is[order], shift);
			CHECK(lga_cam_order(&j) == order, "an order told");
			j.least[2] = (uint16_t)(j.least[2] - (4 << shift));
			CHECK(lga_cam_order(&j) == order, "a little noise in it");
			j.most[1] = (uint16_t)(j.most[1] + (40 << shift));
			CHECK(lga_cam_order(&j) == -1, "a picture of something is no flat colour");
		}
	}
	j = flat((const uint16_t[4]){ R, H, G, B }, 0);
	CHECK(lga_cam_order(&j) == -1, "the greens on each other's lines");
	j = flat((const uint16_t[4]){ R, B, H, G }, 0);
	CHECK(lga_cam_order(&j) == -1, "blue beside red");
	j = flat((const uint16_t[4]){ R, G, B, H }, 0);
	CHECK(lga_cam_order(&j) == -1, "or under it");
	j = flat((const uint16_t[4]){ 64, 64, 64, 64 }, 0);
	CHECK(lga_cam_order(&j) == -1, "a dark picture");
	j = flat((const uint16_t[4]){ R, G, G - 8, B }, 0);
	CHECK(lga_cam_order(&j) == -1, "two greens hardly apart");
	j = flat(is[0], 0);
	j.untouched = 1;
	CHECK(lga_cam_order(&j) == -1, "a line that was not written");
	j = flat(is[0], 0);
	j.shift = -1;
	CHECK(lga_cam_order(&j) == -1, "samples of no known shape");
}

static void
asked(void)
{
	struct lga_cam_asked a = { .now = { .lines = 100, .again = 0x100 } };
	const struct lga_cam_exposure e = { .lines = 200, .again = 0x200 };
	CHECK(lga_cam_asked_was(&a, 5)->lines == 100 && !a.pending, "the first exposure");
	lga_cam_asked(&a, &e, 5);
	CHECK(a.pending && lga_cam_asked_was(&a, 6)->lines == 100 && lga_cam_asked_was(&a, 7)->lines == 100 && a.pending, "frames under way have the old one");
	CHECK(lga_cam_asked_was(&a, 8)->lines == 200 && a.now.again == 0x200 && !a.pending, "then the new one");
	lga_cam_asked(&a, &(struct lga_cam_exposure){ .lines = 300 }, 8);
	CHECK(lga_cam_asked_was(&a, 20)->lines == 300 && !a.pending, "frames that were missed do not keep it back");
}

int
main(void)
{
	numbers();
	views();
	for (unsigned i = 0; i < 4; i++) {
		taken(i / 2 * 6, i % 2);
	}
	orders();
	asked();
	printf("lga_cam_live_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
