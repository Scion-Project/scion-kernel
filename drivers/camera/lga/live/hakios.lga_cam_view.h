/* SPDX-License-Identifier: MIT-0 */
/*
 * From the receiver's pictures of the Pixel 10's cameras to the frames iOS's capture stack reads (hakios.lga_cam_live.c),
 * everything of it that is arithmetic:
 *
 *   lga_cam_numbered()      which camera a reader means: the numbers are sys/hakios.camera.h's
 *   lga_cam_view()          how big its frames are: half the sensor's picture each way, or the whole of it
 *   lga_cam_halve()         two lines from four: each sample the mean of the four nearest of its own colour, so the pattern
 *                           of colours stays and a quarter of the samples does the work of all of them against noise
 *   lga_cam_whole()         a line as it is, the ten bits brought down where the hardware stores them high
 *   lga_cam_order()         the order of the colours, from a picture of the sensor's own flat ones (lga_cam_test_colours())
 *   lga_cam_asked()         the exposure a frame was taken with: a sensor takes a new one two frames after it was told
 *
 * Plain C, tested on a computer (tools/lga-cam-live-test.sh). Not run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_VIEW_H_
#define _HAKIOS_LGA_CAM_VIEW_H_

#include "hakios.lga_cam_run.h"
#include "hakios.lga_fe_judge.h"

#define LGA_CAM_VIEW_WIDE       4032u           /* the whole ultra-wide picture is wider than the reader's lines may be */
#define LGA_CAM_VIEW_HIGH       3024u

/* sys/hakios.camera.h's numbers: 1 the wide camera, 2 the front, 3 the ultra-wide, 4 the telephoto */
static inline unsigned
lga_cam_numbered(uint32_t which)
{
	return which == 1 ? LGA_CAM_MAIN : which == 2 ? LGA_CAM_FRONT : which == 3 ? LGA_CAM_ULTRAWIDE : which == 4 ? LGA_CAM_TELE : LGA_CAMS;
}

static inline uint32_t
lga_cam_number(unsigned cam)
{
	return cam == LGA_CAM_MAIN ? 1 : cam == LGA_CAM_FRONT ? 2 : cam == LGA_CAM_ULTRAWIDE ? 3 : 4;
}

struct lga_cam_view {
	uint32_t taken_width, taken_height;     /* of the sensor's picture, its middle */
	uint32_t width, height;                 /* the frame's; the width a multiple of four, which RAW10 needs */
	bool half;
};

static inline struct lga_cam_view
lga_cam_view(const struct lga_cam_mode *m, bool half)
{
	struct lga_cam_view v = { .taken_width = m->width, .taken_height = m->height, .half = half };
	if (!half && m->width > LGA_CAM_VIEW_WIDE) {
		v.taken_width = LGA_CAM_VIEW_WIDE;
		v.taken_height = LGA_CAM_VIEW_HIGH;
	}
	v.width = half ? v.taken_width / 2 : v.taken_width;
	v.height = half ? v.taken_height / 2 : v.taken_height;
	return v;
}

/* four samples of ten bits in a register, wherever in their sixteen they were (shift: lga_fe_judge()'s, 0 or 6) */
static inline uint64_t
lga_cam_four(const uint64_t *p, unsigned shift)
{
	return *p >> shift & 0x03ff03ff03ff03ffULL;
}

/*
 * Lines y and y + 2 of the picture (the same colours) to one of the frame, `width' samples of it, a multiple of four. All
 * three pointers are at the start of eight bytes. Rounded to the nearest.
 */
static inline void
lga_cam_halve(uint64_t *out, const uint64_t *line, const uint64_t *under, uint32_t width, unsigned shift)
{
	for (uint32_t x = 0; x < width; x += 4, line += 2, under += 2) {
		const uint64_t a = lga_cam_four(line, shift) + lga_cam_four(under, shift);
		const uint64_t b = lga_cam_four(line + 1, shift) + lga_cam_four(under + 1, shift);
		const uint64_t both = ((a + (a >> 32)) & 0xffffffffULL) | (b + (b >> 32)) << 32;
		*out++ = (both + 0x0002000200020002ULL) >> 2 & 0x03ff03ff03ff03ffULL;
	}
}

static inline void
lga_cam_whole(uint64_t *out, const uint64_t *line, uint32_t width, unsigned shift)
{
	for (uint32_t x = 0; x < width; x += 4) {
		*out++ = lga_cam_four(line++, shift);
	}
}

/* the receiver's picture (`stride' bytes a line) as a frame, its lines one after another */
static inline void
lga_cam_take(uint16_t *frame, const uint16_t *picture, uint32_t stride, const struct lga_cam_view *v, unsigned shift)
{
	const uint8_t *in = (const uint8_t *)picture;
	for (uint32_t y = 0; y < v->height; y++, frame += v->width) {
		if (v->half) {                          /* line 0 from 0 and 2, 1 from 1 and 3, 2 from 4 and 6 ... */
			const uint8_t *line = in + (uint64_t)(y / 2 * 4 + (y & 1)) * stride;
			lga_cam_halve((uint64_t *)(void *)frame, (const uint64_t *)(const void *)line,
			    (const uint64_t *)(const void *)(line + 2 * (uint64_t)stride), v->width, shift);
		} else {
			lga_cam_whole((uint64_t *)(void *)frame, (const uint64_t *)(const void *)(in + (uint64_t)y * stride), v->width, shift);
		}
	}
}

/*
 * 0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR, or -1 when these are not the test's four colours. The levels asked for are 0x300 red, 0x200
 * the green beside it, 0x180 the other green, 0x100 blue. What a sensor does to them on the way (its gain, its black level)
 * keeps which is more, so only that is asked, and that each place is one flat level.
 */
static inline int
lga_cam_order(const struct lga_fe_judged *j)
{
	unsigned red = 0, blue = 0;
	if (j->shift < 0 || j->untouched != 0) {
		return -1;
	}
	for (unsigned place = 0; place < 4; place++) {
		if ((j->most[place] - j->least[place]) >> j->shift > 16) {
			return -1;
		}
		red = j->mean[place] > j->mean[red] ? place : red;
		blue = j->mean[place] < j->mean[blue] ? place : blue;
	}
	/* red, the green on its line, the other green, blue: each a good step darker, so blue is across from red */
	if (j->mean[red ^ 1] <= j->mean[red ^ 2] || (j->mean[red ^ 2] - j->mean[blue]) >> j->shift < 16 ||
	    (j->mean[red ^ 1] - j->mean[red ^ 2]) >> j->shift < 16 || (j->mean[red] - j->mean[red ^ 1]) >> j->shift < 16) {
		return -1;
	}
	return (int)red;
}

/* the exposure on its way to the sensor and the one its frames have now */
#define LGA_CAM_EXPOSURE_LATE   2u              /* frames, MIPI's camera command set: written during one, taken by the one after the next */

struct lga_cam_asked {
	struct lga_cam_exposure now, next;
	uint64_t from;                          /* the first frame with `next' */
	bool pending;
};

/* told to the sensor after frame `number' was seen, so while the next one or the one after is exposed */
static inline void
lga_cam_asked(struct lga_cam_asked *a, const struct lga_cam_exposure *e, uint64_t number)
{
	a->next = *e;
	a->from = number + 1 + LGA_CAM_EXPOSURE_LATE;
	a->pending = true;
}

/* frame `number' was taken with this */
static inline const struct lga_cam_exposure *
lga_cam_asked_was(struct lga_cam_asked *a, uint64_t number)
{
	if (a->pending && number >= a->from) {
		a->now = a->next;
		a->pending = false;
	}
	return &a->now;
}

#endif /* _HAKIOS_LGA_CAM_VIEW_H_ */
