/* SPDX-License-Identifier: MIT-0 */
/*
 * What is in a raw picture, in numbers a log can hold: a first run has no screen to show it on. For each of the four places
 * of the sensor's 2x2 colour pattern the least, the most and the mean; which bits of the samples were ever set, which says
 * whether the ten bits are the low or the high ones; and how many lines still hold what was there before.
 *
 * Plain C, tested as hakios.lga_fe.h says.
 */
#ifndef _HAKIOS_LGA_FE_JUDGE_H_
#define _HAKIOS_LGA_FE_JUDGE_H_

#include <stdbool.h>
#include <stdint.h>

#define LGA_FE_BEFORE           0xa5a5u         /* every sample, before a picture: neither ten low bits nor ten high ones */

struct lga_fe_judged {
	uint16_t least[4], most[4], mean[4];    /* by place: even line even column, even odd, odd even, odd odd */
	uint16_t bits;                          /* of all samples, or-ed */
	uint32_t untouched;                     /* lines */
	int shift;                              /* the ten bits begin here: 0 or 6; -1: neither */
};

static inline struct lga_fe_judged
lga_fe_judge(const uint16_t *picture, uint32_t stride, uint32_t width, uint32_t height)
{
	struct lga_fe_judged j = { .least = { 0xffff, 0xffff, 0xffff, 0xffff } };
	uint64_t sum[4] = { 0, 0, 0, 0 };
	for (uint32_t y = 0; y < height; y++) {
		const uint16_t *line = picture + (uint64_t)y * (stride / 2);
		uint32_t same = 0;
		for (uint32_t x = 0; x < width; x++) {
			const unsigned place = (y & 1) * 2 + (x & 1);
			const uint16_t v = line[x];
			same += v == LGA_FE_BEFORE;
			j.bits |= v;
			sum[place] += v;
			j.least[place] = v < j.least[place] ? v : j.least[place];
			j.most[place] = v > j.most[place] ? v : j.most[place];
		}
		j.untouched += same == width;
	}
	for (unsigned place = 0; place < 4 && width > 1 && height > 1; place++) {
		const uint64_t lines = place < 2 ? (height + 1) / 2 : height / 2, columns = (place & 1) == 0 ? (width + 1) / 2 : width / 2;
		j.mean[place] = (uint16_t)(sum[place] / (lines * columns));
	}
	j.shift = (j.bits & 0xfc00) == 0 ? 0 : (j.bits & 0x003f) == 0 ? 6 : -1;
	return j;
}

/* the picture generator's: each place one value, and those the four asked for (`asked` is of ten bits) */
static inline bool
lga_fe_judge_flat(const struct lga_fe_judged *j, const uint16_t asked[4])
{
	for (unsigned place = 0; place < 4; place++) {
		if (j->shift < 0 || j->least[place] != j->most[place] || j->least[place] >> j->shift != asked[place]) {
			return false;
		}
	}
	return j->untouched == 0;
}

/* the picture in LGA_FE_MAP_X x LGA_FE_MAP_Y patches: each the mean of a square of 32 samples in its middle, ten bits */
#define LGA_FE_MAP_X            8u
#define LGA_FE_MAP_Y            6u
#define LGA_FE_PATCH            32u

static inline void
lga_fe_map(const uint16_t *picture, uint32_t stride, uint32_t width, uint32_t height, int shift, uint16_t map[LGA_FE_MAP_Y][LGA_FE_MAP_X])
{
	for (uint32_t i = 0; i < LGA_FE_MAP_X * LGA_FE_MAP_Y; i++) {
		const uint32_t column = i % LGA_FE_MAP_X, row = i / LGA_FE_MAP_X;
		const uint32_t x0 = (2 * column + 1) * width / (2 * LGA_FE_MAP_X), y0 = (2 * row + 1) * height / (2 * LGA_FE_MAP_Y);
		uint32_t sum = 0, n = 0;
		for (uint32_t y = y0; y < y0 + LGA_FE_PATCH && y < height; y++) {
			for (uint32_t x = x0; x < x0 + LGA_FE_PATCH && x < width; x++) {
				sum += picture[(uint64_t)y * (stride / 2) + x] >> (shift > 0 ? shift : 0);
				n++;
			}
		}
		map[row][column] = (uint16_t)(n != 0 ? sum / n : 0);
	}
}

#endif /* _HAKIOS_LGA_FE_JUDGE_H_ */
