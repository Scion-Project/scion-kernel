/* SPDX-License-Identifier: MIT-0 */
/* What camera_fast.h says. Tested against camera_isp.c's own pictures by tools/camera-fast-test.sh, which also measures it. */
#include "camera_clean.h"
#include "camera_fast.h"

#if defined(__ARM_NEON) || defined(CAMERA_FAST_NEON)    /* (the latter: tools/neon/, NEON's functions in plain C for a test) */
#include <arm_neon.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define WHITE           959             /* 1023 less the black level of 64 */
#define LUT_WHITE       3836            /* ... in the curve's steps */
#define PAD             32              /* samples past a line's end that may be read or written: whole eights */
#define MOST_LEVELS     3
#define MOST_WIDTH      8192

/* a line of a source: red, green and blue, 16 a step above black, so that means keep what they gain */
struct planes {
	int16_t         *c[3];
	int32_t         at;             /* which line, -1 none */
};

struct fast {
	const struct isp *isp;
	const struct hakios_camera_frame *f;
	const uint8_t   *raw;
	uint32_t        width, height;
	int             red, blue;      /* their places in a cell */
	int             level;          /* -1 every sample, 0 cells, 1 to MOST_LEVELS: 2, 4, 8 of them each way */
	uint32_t        lines, columns; /* the source's */
	uint32_t        lo, hi;         /* the columns any pixel reads */
	float           top, step;      /* a picture line's place in the source: top + (line + 0.5) * step - 0.5 */
	/* eight pixels: the first column they read, where in the sixteen from it each finds its two, how much of the second */
	struct eight {
		uint32_t        base;
		uint8_t         left[16], right[16];
		int16_t         part[8];
	} *eights;
	float           *shade_x;       /* each pixel's place across the shading's grid */
	int16_t         *gain[2][3];    /* shading, white balance and digital gain along two of the grid's lines, 1/256ths */
	int             gain_at;        /* the first of the two, -1 none */
	int16_t         *samples[4];    /* lines of the sensor, over black */
	int32_t         sample_at[4];
	struct planes   source[2], mixed, half[MOST_LEVELS + 1][2];
	uint16_t        *bent;          /* a line's colours before the curve, one after the other */
	uint8_t         *rgb[2][3], *out[3];
	int16_t         m[3][3], cut;
	float           down;           /* the line drawn last: how far it is from the first of the two lines of gains to the second */
	void            *memory;
};

/* what camera_clean.c needs at once: eight pairs of lines, pair n in place n % 8, of which it wants five */
#define PAIRS           8
struct kept {
	struct isp_clean clean;
	int32_t         at[PAIRS];
	uint8_t         *line[PAIRS][3];        /* two of Y, one of Cb and Cr */
	uint8_t         *share[PAIRS];          /* each block's noise by the shading there, 16 where it is 1 */
	uint8_t         *out;
};

static void
places(uint32_t bayer, int *r, int *b)
{
	*r = (int)(bayer & 3);
	*b = 3 - *r;
}

/* RAW10, four samples in five bytes, the fifth their low bits: columns from to end, into out by column */
static void
unpack(const struct fast *w, uint32_t line, uint32_t from, uint32_t end, int16_t *out)
{
	static const uint8_t high[16] = { 0, 1, 2, 3, 5, 6, 7, 8, 6, 7, 8, 9, 11, 12, 13, 14 };
	static const uint8_t low[16] = { 4, 4, 4, 4, 9, 9, 9, 9, 10, 10, 10, 10, 15, 15, 15, 15 };
	static const int8_t down[16] = { 0, -2, -4, -6, 0, -2, -4, -6, 0, -2, -4, -6, 0, -2, -4, -6 };
	const uint8_t *in = w->raw + (size_t)line * w->f->stride;
	const uint8x16_t at_high = vld1q_u8(high), at_low = vld1q_u8(low), two = vdupq_n_u8(3);
	const int8x16_t shift = vld1q_s8(down);
	const int16x8_t black = vdupq_n_s16((int16_t)w->f->black);
	uint32_t x = from & ~7u;

	/* sixteen from twenty bytes; the second eight's are bytes 6 to 15 of a load four on, so nothing past the twenty is read */
	for (; x + 16 <= w->f->width && x < end; x += 16) {
		const uint8_t *p = in + x / 4 * 5;
		const uint8x16_t a = vld1q_u8(p), b = vld1q_u8(p + 4);
		const uint8x16_t h = vcombine_u8(vget_low_u8(vqtbl1q_u8(a, at_high)), vget_high_u8(vqtbl1q_u8(b, at_high)));
		const uint8x16_t l = vcombine_u8(vget_low_u8(vqtbl1q_u8(a, at_low)), vget_high_u8(vqtbl1q_u8(b, at_low)));
		const uint8x16_t bits = vandq_u8(vshlq_u8(l, shift), two);

		vst1q_s16(out + x, vsubq_s16(vreinterpretq_s16_u16(vaddw_u8(vshll_n_u8(vget_low_u8(h), 2), vget_low_u8(bits))), black));
		vst1q_s16(out + x + 8, vsubq_s16(vreinterpretq_s16_u16(vaddw_u8(vshll_n_u8(vget_high_u8(h), 2), vget_high_u8(bits))), black));
	}
	for (; x < w->f->width && x < end; x++) {
		const uint8_t *four = in + x / 4 * 5;

		out[x] = (int16_t)((four[x % 4] << 2 | (four[4] >> (x % 4 * 2) & 3)) - (int)w->f->black);
	}
}

/* one of the frame's lines, kept from the last use where it can be: line n is in place n % 4, and three are wanted at most */
static const int16_t *
samples(struct fast *w, uint32_t line, uint32_t from, uint32_t end)
{
	if (w->sample_at[line % 4] != (int32_t)line) {
		unpack(w, line, from, end, w->samples[line % 4]);
		w->sample_at[line % 4] = (int32_t)line;
	}
	return w->samples[line % 4];
}

static void
cells_line(struct fast *w, uint32_t line, uint32_t lo, uint32_t hi, struct planes *to)
{
	const int16_t *row[2] = { samples(w, 2 * line, 2 * lo, 2 * hi + 2), samples(w, 2 * line + 1, 2 * lo, 2 * hi + 2) };
	const int r = w->red, b = w->blue;

	for (uint32_t x = lo & ~7u; x <= hi; x += 8) {
		const int16x8x2_t t = vld2q_s16(row[0] + 2 * x), u = vld2q_s16(row[1] + 2 * x);
		const int16x8_t site[4] = { t.val[0], t.val[1], u.val[0], u.val[1] };

		vst1q_s16(to->c[0] + x, vshlq_n_s16(site[r], 4));
		vst1q_s16(to->c[1] + x, vshlq_n_s16(vaddq_s16(site[r ^ 1], site[b ^ 1]), 3));
		vst1q_s16(to->c[2] + x, vshlq_n_s16(site[b], 4));
	}
}

/* line n of 2^level cells together: the mean of two lines of the level before, and of two columns of each */
static void
together(struct fast *w, int level, uint32_t line, uint32_t lo, uint32_t hi, struct planes *to)
{
	if (level == 0) {
		cells_line(w, line, lo, hi, to);
		return;
	}
	struct planes *two = w->half[level];

	together(w, level - 1, 2 * line, 2 * lo, 2 * hi + 1, &two[0]);
	together(w, level - 1, 2 * line + 1, 2 * lo, 2 * hi + 1, &two[1]);
	for (int c = 0; c < 3; c++) {
		for (uint32_t x = lo & ~7u; x <= hi; x += 8) {
			const int16x8x2_t a = vld2q_s16(two[0].c[c] + 2 * x), b = vld2q_s16(two[1].c[c] + 2 * x);

			vst1q_s16(to->c[c] + x, vhaddq_s16(vrhaddq_s16(a.val[0], a.val[1]), vrhaddq_s16(b.val[0], b.val[1])));
		}
	}
}

/*
 * Every sample of a line with the two colours it lacks: at a green one, one colour is left and right and the other above and
 * below; at a red or blue one, green is in those four places and the last colour in the four corners. Past an edge of the
 * frame the lines and columns go back the way they came, which keeps every colour in its place.
 */
static void
sample_line(struct fast *w, uint32_t line, uint32_t lo, uint32_t hi, struct planes *to)
{
	const uint32_t h = w->f->height, last = w->f->width - 1, from = lo > 0 ? lo - 1 : 0, end = hi + 2;
	int16_t *row[3];
	const uint32_t rows[3] = { line > 0 ? line - 1 : 1, line, line + 1 < h ? line + 1 : h - 2 };
	const bool reds = (uint32_t)w->red >> 1 == (line & 1);          /* this line's own colour is red, else blue */
	const uint32_t own = (uint32_t)(reds ? w->red : w->blue) & 1;     /* the first column that has it */
	static const uint16_t odd[8] = { 0, 0xffff, 0, 0xffff, 0, 0xffff, 0, 0xffff };
	const uint16x8_t green = own ? vmvnq_u16(vld1q_u16(odd)) : vld1q_u16(odd);
	int16_t *mine = to->c[reds ? 0 : 2], *other = to->c[reds ? 2 : 0];

	for (int i = 0; i < 3; i++) {
		row[i] = (int16_t *)(uintptr_t)samples(w, rows[i], from, end);
		row[i][-1] = row[i][1];
		row[i][last + 1] = row[i][last - 1];
	}
	for (uint32_t x = lo & ~7u; x <= hi; x += 8) {
		const int16x8_t here = vshlq_n_s16(vld1q_s16(row[1] + x), 4);
		const int16x8_t sides = vaddq_s16(vld1q_s16(row[1] + x - 1), vld1q_s16(row[1] + x + 1));
		const int16x8_t ends = vaddq_s16(vld1q_s16(row[0] + x), vld1q_s16(row[2] + x));
		const int16x8_t corners = vaddq_s16(vaddq_s16(vld1q_s16(row[0] + x - 1), vld1q_s16(row[0] + x + 1)),
		    vaddq_s16(vld1q_s16(row[2] + x - 1), vld1q_s16(row[2] + x + 1)));

		vst1q_s16(mine + x, vbslq_s16(green, vshlq_n_s16(sides, 3), here));
		vst1q_s16(to->c[1] + x, vbslq_s16(green, here, vshlq_n_s16(vaddq_s16(sides, ends), 2)));
		vst1q_s16(other + x, vbslq_s16(green, vshlq_n_s16(ends, 3), vshlq_n_s16(corners, 2)));
	}
}

static const struct planes *
source(struct fast *w, uint32_t line, uint32_t beside)
{
	int slot = w->source[1].at == (int32_t)line || (w->source[0].at != (int32_t)line && w->source[0].at == (int32_t)beside);
	struct planes *p = &w->source[slot];

	if (p->at != (int32_t)line) {
		if (w->level < 0) {
			sample_line(w, line, w->lo, w->hi, p);
		} else {
			together(w, w->level, line, w->lo, w->hi, p);
		}
		p->at = (int32_t)line;
	}
	return p;
}

/* the shading's gains along two of its grid's lines, each pixel's own, with the gains that are everywhere the same */
static void
gains(struct fast *w, int first)
{
	const struct isp *isp = w->isp;

	for (int k = 0; k < 2 && w->gain_at != first; k++) {
		for (int c = 0; c < 3; c++) {
			const float all = isp->wb[c] * isp->digital * 256, *g = isp->lsc.gain[c][first + k];

			for (uint32_t x = 0; x < w->width; x++) {
				const int at = (int)w->shade_x[x];
				const float u = w->shade_x[x] - at, v = all * (isp->lsc.on ? g[at] + u * (g[at + 1] - g[at]) : 1);

				w->gain[k][c][x] = (int16_t)(v < 32767 ? v + 0.5f : 32767);
			}
		}
	}
	w->gain_at = first;
}

/* one line of the picture, up to the curve and through it */
static void
draw_line(struct fast *w, uint32_t line, uint8_t *const rgb[3])
{
	const uint32_t row = w->isp->turned ? w->height - 1 - line : line, last = w->lines - 1;
	const float at = w->top + (row + 0.5f) * w->step - 0.5f;
	const uint32_t first = at <= 0 ? 0 : (uint32_t)at > last ? last : (uint32_t)at, second = first < last ? first + 1 : last;
	const float part = at <= (float)first ? 0 : at - first;
	const struct planes *a = source(w, first, second), *b = part > 0 ? source(w, second, first) : a, *from = a;
	const float down = last > 0 ? (float)first / last * (LSC_H - 1) : 0;
	const int grid = (int)down > LSC_H - 2 ? LSC_H - 2 : (int)down;
	const int16x8_t shade = vdupq_n_s16((int16_t)fminf((down - grid) * 32768, 32767)), cut = vdupq_n_s16(w->cut);
	const uint16x8_t most = vdupq_n_u16(4095);
	uint16_t *bent = w->bent;

	w->down = down - grid;
	if (a != b) {
		const int16x8_t share = vdupq_n_s16((int16_t)fminf(part * 32768 + 0.5f, 32767));

		for (int c = 0; c < 3; c++) {
			for (uint32_t x = w->lo & ~7u; x <= w->hi; x += 8) {
				const int16x8_t is = vld1q_s16(a->c[c] + x);

				vst1q_s16(w->mixed.c[c] + x, vaddq_s16(is, vqrdmulhq_s16(vsubq_s16(vld1q_s16(b->c[c] + x), is), share)));
			}
		}
		from = &w->mixed;
	}
	gains(w, grid);
	for (uint32_t x = 0; x < w->width; x += 8, bent += 24) {
		const struct eight *e = &w->eights[x / 8];
		const uint8x16_t left = vld1q_u8(e->left), right = vld1q_u8(e->right);
		const int16x8_t share = vld1q_s16(e->part);
		int16x8_t v[3];

		for (int c = 0; c < 3; c++) {
			const uint8x16x2_t from16 = { { vreinterpretq_u8_s16(vld1q_s16(from->c[c] + e->base)),
				vreinterpretq_u8_s16(vld1q_s16(from->c[c] + e->base + 8)) } };
			const int16x8_t l = vreinterpretq_s16_u8(vqtbl2q_u8(from16, left)), r = vreinterpretq_s16_u8(vqtbl2q_u8(from16, right));
			const int16x8_t is = vaddq_s16(l, vqrdmulhq_s16(vsubq_s16(r, l), share));
			const int16x8_t above = vld1q_s16(w->gain[0][c] + x), below = vld1q_s16(w->gain[1][c] + x);
			const int16x8_t gain = vaddq_s16(above, vqrdmulhq_s16(vsubq_s16(below, above), shade));

			/* 16 a step times 256ths, to four steps of the curve a step */
			v[c] = vminq_s16(vcombine_s16(vqrshrn_n_s32(vmull_s16(vget_low_s16(is), vget_low_s16(gain)), 10),
			    vqrshrn_n_s32(vmull_s16(vget_high_s16(is), vget_high_s16(gain)), 10)), cut);
		}
		for (int c = 0; c < 3; c++) {
			int32x4_t lo = vmull_n_s16(vget_low_s16(v[0]), w->m[c][0]), hi = vmull_n_s16(vget_high_s16(v[0]), w->m[c][0]);

			lo = vmlal_n_s16(vmlal_n_s16(lo, vget_low_s16(v[1]), w->m[c][1]), vget_low_s16(v[2]), w->m[c][2]);
			hi = vmlal_n_s16(vmlal_n_s16(hi, vget_high_s16(v[1]), w->m[c][1]), vget_high_s16(v[2]), w->m[c][2]);
			vst1q_u16(bent + 8 * c, vminq_u16(vcombine_u16(vqrshrun_n_s32(lo, 12), vqrshrun_n_s32(hi, 12)), most));
		}
	}
	/* (a table of 4096 has no quicker way than one at a time) */
	bent = w->bent;
	for (uint32_t x = 0; x < w->width; x += 8, bent += 24) {
		for (int k = 0; k < 8; k++) {
			rgb[0][x + k] = w->isp->gamma[bent[k]];
			rgb[1][x + k] = w->isp->gamma[bent[8 + k]];
			rgb[2][x + k] = w->isp->gamma[bent[16 + k]];
		}
	}
}

/* BT.601 in 1/65536ths, the numbers of nv12_pair() in camera_isp.c: Y's three, then what Cb and Cr take from and give to 128 */
static const uint16_t full[9] = { 19595, 38470, 7471, 11058, 21710, 32768, 32768, 27439, 5329 };
static const uint16_t video[9] = { 16829, 33039, 6416, 9714, 19070, 28784, 28784, 24103, 4681 };

static uint16x8_t
luma(uint16x8_t r, uint16x8_t g, uint16x8_t b, const uint16_t k[9], uint32x4_t least)
{
	uint32x4_t lo = vmlal_n_u16(least, vget_low_u16(r), k[0]), hi = vmlal_n_u16(least, vget_high_u16(r), k[0]);

	lo = vmlal_n_u16(vmlal_n_u16(lo, vget_low_u16(g), k[1]), vget_low_u16(b), k[2]);
	hi = vmlal_n_u16(vmlal_n_u16(hi, vget_high_u16(g), k[1]), vget_high_u16(b), k[2]);
	return vcombine_u16(vshrn_n_u32(lo, 16), vshrn_n_u32(hi, 16));
}

static uint8x8_t
chroma(uint16x8_t gives, uint16x8_t one, uint16x8_t two, uint16_t k, uint16_t k1, uint16_t k2)
{
	const uint32x4_t middle = vdupq_n_u32((128u << 18) + (1u << 17) - 1);
	uint32x4_t lo = vmlal_n_u16(middle, vget_low_u16(gives), k), hi = vmlal_n_u16(middle, vget_high_u16(gives), k);

	lo = vmlsl_n_u16(vmlsl_n_u16(lo, vget_low_u16(one), k1), vget_low_u16(two), k2);
	hi = vmlsl_n_u16(vmlsl_n_u16(hi, vget_high_u16(one), k1), vget_high_u16(two), k2);
	return vqmovn_u16(vshrq_n_u16(vcombine_u16(vshrn_n_u32(lo, 16), vshrn_n_u32(hi, 16)), 2));
}

/* two lines of colours to two of Y and one of Cb and Cr, in lines of our own: the picture's memory is slow byte by byte */
static void
to_nv12(struct fast *w, const uint16_t k[9], bool video_range)
{
	const uint32x4_t least = vdupq_n_u32((video_range ? 16u << 16 : 0) + (1u << 15));

	for (int l = 0; l < 2; l++) {
		for (uint32_t x = 0; x < w->width; x += 16) {
			const uint8x16_t r = vld1q_u8(w->rgb[l][0] + x), g = vld1q_u8(w->rgb[l][1] + x), b = vld1q_u8(w->rgb[l][2] + x);

			vst1q_u8(w->out[l] + x, vcombine_u8(
			    vmovn_u16(luma(vmovl_u8(vget_low_u8(r)), vmovl_u8(vget_low_u8(g)), vmovl_u8(vget_low_u8(b)), k, least)),
			    vmovn_u16(luma(vmovl_u8(vget_high_u8(r)), vmovl_u8(vget_high_u8(g)), vmovl_u8(vget_high_u8(b)), k, least))));
		}
	}
	for (int i = 0; i < 6 && (w->width & 1) != 0; i++) {            /* an odd last column is the pair's other half too */
		w->rgb[i / 3][i % 3][w->width] = w->rgb[i / 3][i % 3][w->width - 1];
	}
	for (uint32_t x = 0; x < w->width; x += 16) {
		uint16x8_t sum[3];
		uint8x8x2_t both;

		for (int c = 0; c < 3; c++) {
			sum[c] = vpadalq_u8(vpaddlq_u8(vld1q_u8(w->rgb[0][c] + x)), vld1q_u8(w->rgb[1][c] + x));
		}
		both.val[0] = chroma(sum[2], sum[0], sum[1], k[5], k[3], k[4]);
		both.val[1] = chroma(sum[0], sum[1], sum[2], k[6], k[7], k[8]);
		vst2_u8(w->out[2] + x, both);
	}
}

/* which source, and where in it each pixel lies; false when eight pixels lie further apart than sample_line() can fetch at once,
 * which a picture narrower than about a sixteenth of its part of the sensor's has */
static bool
plan(struct fast *w)
{
	uint32_t x0, y0, cw, ch;
	float scale;

	isp_part(w->isp, w->f, w->width, w->height, &x0, &y0, &cw, &ch);
	w->level = cw < w->width ? -1 : 0;
	while (w->level >= 0 && w->level < MOST_LEVELS && cw >> (w->level + 1) >= w->width) {
		w->level++;
	}
	scale = w->level < 0 ? 2 : 1.0f / (1 << w->level);
	w->columns = w->level < 0 ? w->f->width : w->f->width / 2 >> w->level;
	w->lines = w->level < 0 ? w->f->height : w->f->height / 2 >> w->level;
	w->top = y0 * scale;
	w->step = scale * ch / w->height;
	w->lo = w->columns;
	w->hi = 0;
	for (uint32_t x = 0; x < w->width; x += 8) {
		struct eight *e = &w->eights[x / 8];
		uint32_t left[8], right[8];

		e->base = w->columns;
		for (uint32_t k = 0; k < 8; k++) {
			const uint32_t to = x + k < w->width ? x + k : w->width - 1;      /* (past the end: the last again) */
			const float at = x0 * scale + ((w->isp->turned ? w->width - 1 - to : to) + 0.5f) * scale * cw / w->width - 0.5f;

			left[k] = at <= 0 ? 0 : (uint32_t)at > w->columns - 1 ? w->columns - 1 : (uint32_t)at;
			right[k] = left[k] + 1 < w->columns ? left[k] + 1 : left[k];
			e->part[k] = (int16_t)(at <= (float)left[k] ? 0 : fminf((at - left[k]) * 32768 + 0.5f, 32767));
			e->base = left[k] < e->base ? left[k] : e->base;
			w->lo = left[k] < w->lo ? left[k] : w->lo;
			w->hi = right[k] > w->hi ? right[k] : w->hi;
			w->shade_x[x + k] = w->columns > 1 ? fminf((float)left[k] / (w->columns - 1) * (LSC_W - 1), LSC_W - 1.001f) : 0;
		}
		for (int k = 0; k < 8; k++) {
			if (right[k] - e->base > 15) {
				return false;
			}
			e->left[2 * k] = (uint8_t)(2 * (left[k] - e->base));
			e->right[2 * k] = (uint8_t)(2 * (right[k] - e->base));
			e->left[2 * k + 1] = e->left[2 * k] + 1;
			e->right[2 * k + 1] = e->right[2 * k] + 1;
		}
	}
	return true;
}

/* everything in one piece of memory; each line with room before its first column and after its last */
static bool
prepare(struct fast *w)
{
	const size_t wide = w->f->width + 2 * PAD, out = w->width + 2 * PAD, line = wide * sizeof(int16_t);
	const size_t eights = (w->width + 7) / 8 * sizeof(struct eight);
	const size_t all = eights + out * sizeof(float) + 6 * out * sizeof(int16_t) + (4 + 9 + 6 * MOST_LEVELS) * line + 3 * out * sizeof(uint16_t) + 9 * out;
	uint8_t *at = calloc(1, all);

	if ((w->memory = at) == NULL) {
		return false;
	}
	w->eights = (void *)at, at += eights;
	w->shade_x = (void *)at, at += out * sizeof(float);
	for (int i = 0; i < 6; i++, at += out * sizeof(int16_t)) {
		w->gain[i / 3][i % 3] = (void *)at;
	}
	for (int i = 0; i < 4; i++, at += line) {
		w->samples[i] = (int16_t *)(void *)at + PAD;
		w->sample_at[i] = -1;
	}
	for (int i = 0; i < 3 + 2 * MOST_LEVELS; i++) {
		struct planes *p = i < 2 ? &w->source[i] : i == 2 ? &w->mixed : &w->half[1 + (i - 3) / 2][(i - 3) % 2];

		for (int c = 0; c < 3; c++, at += line) {
			p->c[c] = (int16_t *)(void *)at + PAD;
		}
		p->at = -1;
	}
	w->bent = (void *)at, at += 3 * out * sizeof(uint16_t);
	for (int i = 0; i < 9; i++, at += out) {
		if (i < 6) {
			w->rgb[i / 3][i % 3] = at;
		} else {
			w->out[i - 6] = at;
		}
	}
	return true;
}

/* two lines of the picture, a pair, into w->out */
static void
draw_pair(struct fast *w, uint32_t pair, bool video_range)
{
	draw_line(w, 2 * pair, w->rgb[0]);
	draw_line(w, 2 * pair + 1 < w->height ? 2 * pair + 1 : 2 * pair, w->rgb[1]);
	to_nv12(w, video_range ? video : full, video_range);
}

/* how much of its noise's square a pixel keeps that is taken from between two, PART off the first of them */
static float
noise_between(float part)
{
	return (1 - part) * (1 - part) + part * part;
}

static struct kept *
keep(struct fast *w, bool video_range)
{
	const size_t line = w->width + 2 * PAD, blocks = w->width / CLEAN_BLOCK + 1;
	struct kept *k = calloc(1, sizeof(*k) + (3 * PAIRS + 3) * line + PAIRS * blocks);
	float across = 0, along = 0;

	if (k == NULL) {
		return NULL;
	}
	uint8_t *at = (uint8_t *)(k + 1) + PAD;

	for (int i = 0; i < 3 * PAIRS; i++, at += line) {
		k->line[i / 3][i % 3] = at;
	}
	k->out = at;
	at += 3 * line - PAD;
	for (int i = 0; i < PAIRS; i++, at += blocks) {
		k->share[i] = at;
		k->at[i] = -1;
	}
	for (uint32_t x = 0; x < w->width; x++) {
		across += noise_between(w->eights[x / 8].part[x % 8] / 32768.0f) / w->width;
	}
	for (int i = 0; i < 64; i++) {
		const float place = w->top + (i + 0.5f) * w->step - 0.5f;

		along += noise_between(place - floorf(place)) / 64;
	}
	isp_clean_plan(&k->clean, w->isp, w->f, (w->level < 0 ? 1 : (float)(1 << (2 * w->level))) / (across * along), video_range);
	return k;
}

/* a pair as it was drawn, one of those kept or made now: the place it is in. Past the picture's ends, the outermost */
static int
kept_pair(struct fast *w, struct kept *k, int32_t pair, bool video_range)
{
	const int32_t last = (int32_t)(w->height + 1) / 2 - 1;
	const float all = w->isp->wb[1] * w->isp->digital * 256;
	const uint32_t wide = (w->width + 1) & ~1u;

	pair = pair < 0 ? 0 : pair > last ? last : pair;
	const int in = pair % PAIRS;

	if (k->at[in] == pair) {
		return in;
	}
	k->at[in] = pair;
	memcpy(w->out, k->line[in], sizeof(w->out));
	draw_pair(w, (uint32_t)pair, video_range);
	for (uint32_t b = 0; b * CLEAN_BLOCK < w->width; b++) {
		const uint32_t middle = b * CLEAN_BLOCK + CLEAN_BLOCK / 2, x = middle < w->width ? middle : w->width - 1;
		const float above = w->gain[0][1][x], below = w->gain[1][1][x];

		/* (what is raised to the same brightness has more noise than its gain's root and less than its gain: between the two) */
		k->share[in][b] = (uint8_t)fminf(8 + 8 * (above + (below - above) * w->down) / all + 0.5f, 255);
	}
	for (int i = 0; i < CLEAN_BESIDE; i++) {
		w->out[0][-1 - i] = w->out[0][0];
		w->out[1][-1 - i] = w->out[1][0];
		w->out[0][w->width + i] = w->out[0][w->width - 1];
		w->out[1][w->width + i] = w->out[1][w->width - 1];
		w->out[2][-1 - i] = w->out[2][1 - i % 2];
		w->out[2][wide + i] = w->out[2][wide - 2 + i % 2];
	}
	return in;
}

/* a pair with its noise out and its edges clearer, into w->out */
static void
clean_pair(struct fast *w, struct kept *k, uint32_t pair, bool video_range)
{
	const size_t line = w->width + 2 * PAD;
	const uint8_t *y[4], *uv[5];
	int in[5];

	for (int i = 0; i < 5; i++) {
		in[i] = kept_pair(w, k, (int32_t)pair - 2 + i, video_range);
		uv[i] = k->line[in[i]][2];
	}
	/* (above the first line and below the last are those themselves; of an odd height, the last pair's two are one) */
	y[1] = k->line[in[2]][0];
	y[2] = k->line[in[2]][1];
	y[0] = pair > 0 ? k->line[in[1]][1] : y[1];
	y[3] = 2 * pair + 2 < w->height ? k->line[in[3]][0] : y[2];
	for (int i = 0; i < 3; i++) {
		w->out[i] = k->out + (size_t)i * line;
	}
	isp_clean_y(&k->clean, y, k->share[in[2]], w->out[0], w->width);
	isp_clean_y(&k->clean, y + 1, k->share[in[2]], w->out[1], w->width);
	isp_clean_uv(&k->clean, uv, y[1], k->share[in[2]], w->out[2], (w->width + 1) & ~1u);
}

bool
isp_fast_nv12(const struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw, uint8_t *y, size_t y_stride,
    uint8_t *uv, size_t uv_stride, uint32_t width, uint32_t height, uint32_t first_row, uint32_t end_row, bool video_range)
{
	struct fast w = { .isp = isp, .f = f, .raw = raw, .width = width, .height = height, .gain_at = -1 };
	const float least = fminf(isp->wb[0], fminf(isp->wb[1], isp->wb[2]));

	if (width == 0 || height == 0 || width > MOST_WIDTH || f->width < 32 || f->height < 32 || f->width % 4 != 0 || f->height % 2 != 0 || !prepare(&w)) {
		return false;
	}
	places(f->bayer, &w.red, &w.blue);
	if (!plan(&w)) {
		free(w.memory);
		return false;
	}
	w.cut = (int16_t)fminf(LUT_WHITE * least * isp->digital + 0.5f, 32767);
	for (int i = 0; i < 9; i++) {
		const float v = isp->ccm[i / 3][i % 3] * 4096;

		w.m[i / 3][i % 3] = (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : lrintf(v));
	}
	/* (without the memory for it, the picture as it is) */
	struct kept *kept = isp->noise != NULL ? keep(&w, video_range) : NULL;

	for (uint32_t row = first_row & ~1u; row < end_row && row < height; row += 2) {
		if (kept != NULL) {
			clean_pair(&w, kept, row / 2, video_range);
		} else {
			draw_pair(&w, row / 2, video_range);
		}
		memcpy(y + (size_t)row * y_stride, w.out[0], width);
		if (row + 1 < height) {
			memcpy(y + (size_t)(row + 1) * y_stride, w.out[1], width);
		}
		memcpy(uv + (size_t)(row / 2) * uv_stride, w.out[2], (width + 1) & ~1u);
	}
	free(kept);
	free(w.memory);
	return true;
}

#else

bool
isp_fast_nv12(const struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw, uint8_t *y, size_t y_stride,
    uint8_t *uv, size_t uv_stride, uint32_t width, uint32_t height, uint32_t first_row, uint32_t end_row, bool video_range)
{
	(void)isp, (void)f, (void)raw, (void)y, (void)y_stride, (void)uv, (void)uv_stride, (void)width, (void)height, (void)first_row, (void)end_row;
	(void)video_range;
	return false;
}

#endif
