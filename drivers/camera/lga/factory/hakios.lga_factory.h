/* SPDX-License-Identifier: MIT-0 */
/*
 * What the factory measured of each camera's module of the Pixel 10 and left in the module's memory: how the sensor sees a
 * white under three lights, and how bright a flat field is at 17 x 13 points. READ ONLY: nothing here writes to a memory. The
 * one register written is the main lens chip's address to read from, and lga_lens_may() has to allow it.
 *
 *   lga_factory_read()     the two pieces, byte by byte as they lie. The first bytes of the memory, with the module's serial
 *                          number, are not read
 *   lga_factory_judge()    what of it is believable, and that in numbers; LGA_FACTORY_* say why not
 *
 * Where things are, and that a block's checksum is the plain sum of its bytes, was read from the phone's own camera library by
 * a separate reader, who wrote the facts down; nobody who wrote this file has opened it. The library's use of the grid was not
 * found, so whether it holds brightness or gain is taken from the numbers themselves: a lens gives its corners less light,
 * never more, so where the middle is the largest it is brightness, and where it is the smallest it is a gain.
 *
 * The numbers are one phone's own, as good as a name. They go to iOS's camera program and nowhere else: not into the log.
 *
 * Plain C, run on a computer against models of the memories (tools/lga-factory-test.sh). Not run on a phone.
 */
#ifndef _HAKIOS_LGA_FACTORY_H_
#define _HAKIOS_LGA_FACTORY_H_

#include "hakios.lga_lens.h"

#define LGA_FACTORY_WIDE        17u
#define LGA_FACTORY_HIGH        13u
#define LGA_FACTORY_POINTS      (LGA_FACTORY_WIDE * LGA_FACTORY_HIGH)

/* in every module's memory; two bytes a number, the high one first */
#define LGA_FACTORY_WHITE_AT    0x34u           /* 14 bytes for each of 5800, 4000 and 3100 K: R, Gr, Gb, B, R/G, B/G (times 1024), a sum */
#define LGA_FACTORY_WHITE_BYTES 44u             /* the last two are somebody else's: the main chip gives four at a time */
#define LGA_FACTORY_GRID_AT     0xb8u           /* R, Gr, Gb, B, row by row, then the front's sum */
#define LGA_FACTORY_GRID_BYTES  1772u
#define LGA_FACTORY_PIECE       8u              /* in one message: it has to fit the I2C block's queue whole, whose depth no phone has said yet */
#define LGA_FACTORY_SMAUG       0x50u           /* the ultra-wide's memory chip, on its bus */

struct lga_factory_raw {
	uint8_t white[LGA_FACTORY_WHITE_BYTES], grid[LGA_FACTORY_GRID_BYTES];
};

/* why a piece is not believed */
enum lga_factory_doubt {
	LGA_FACTORY_GOOD,
	LGA_FACTORY_EMPTY,              /* 0xffff or 0 somewhere: never written */
	LGA_FACTORY_SUM,                /* its checksum is another one */
	LGA_FACTORY_RATIO,              /* white: a ratio is not that of the levels beside it */
	LGA_FACTORY_ORDER,              /* white: a warmer light that is not redder */
	LGA_FACTORY_STEP,               /* grid: two neighbours too far apart for light */
	LGA_FACTORY_FLAT,               /* grid: as good as no shading, or too much of it */
	LGA_FACTORY_MIDDLE,             /* grid: the extreme is not near the middle, or not the same way in all colours */
};

enum { LGA_FACTORY_NEITHER, LGA_FACTORY_BRIGHTNESS, LGA_FACTORY_GAIN };

/* as sysctl kern.hakios.camera_factory gives it, one for each camera; userland/src/camera_factory.h has the same */
struct lga_factory_facts {
	uint32_t bytes;                                 /* of this structure */
	uint32_t model, sensor;                         /* the sensor's own number; the camera's, as in the frame's header */
	uint32_t whole_width, whole_height;             /* the picture the grid lies over, in pixels */
	uint32_t white_good, grid_is;                   /* 1 or 0; LGA_FACTORY_BRIGHTNESS, _GAIN, or 0: not believed */
	uint16_t white[3][2];                           /* red and blue over green, times 1024, at 5800, 4000, 3100 K */
	uint16_t grid[4][LGA_FACTORY_HIGH][LGA_FACTORY_WIDE];
};

static inline const char *
lga_factory_doubt_is(enum lga_factory_doubt d)
{
	static const char *const is[] = { "believable", "never written", "its checksum does not fit", "its ratios are not its levels'",
		"its lights are out of order", "it jumps between neighbours", "it is flat, or far too steep", "its middle is not where a lens's is" };
	return is[d];
}

/* bytes `at' on of the camera's module, at most LGA_FACTORY_PIECE a message */
static inline const char *
lga_factory_bytes(const struct lga_cam_board *b, unsigned cam, uint32_t at, uint8_t *to, uint32_t length)
{
	const struct lga_lens_chip *c = lga_lens_chip(cam);
	const uint8_t bus = c == NULL ? 13 : c->bus, addr = c == NULL ? LGA_FACTORY_SMAUG : c->memory_addr;
	const char *why = NULL;
	if (cam == LGA_CAM_MAIN) {
		why = lga_lens_wr(b, cam, LGA_OIS_MEMORY_AT, LGA_OIS_MODULE + at / 2);
		for (uint32_t done = 0; why == NULL && done < length; done += 4) {
			why = lga_lens_rd(b, c, LGA_OIS_MEMORY, to + done, 4);
		}
		return why;
	}
	for (uint32_t done = 0; why == NULL && done < length; done += LGA_FACTORY_PIECE) {
		const uint32_t n = length - done < LGA_FACTORY_PIECE ? length - done : LGA_FACTORY_PIECE;
		if (cam == LGA_CAM_TELE) {
			why = lga_lens_rd(b, c, (uint16_t)(LGA_SEM_MODULE + at + done), to + done, n);
		} else {
			const uint8_t tx[2] = { (uint8_t)((at + done) >> 8), (uint8_t)(at + done) };
			why = b->message(b->ctx, bus, addr, tx, 2, to + done, n);
		}
	}
	return why;
}

/* the camera has power and its sensor has answered; the first message waits as long as the module's chip needs */
static inline const char *
lga_factory_read(const struct lga_cam_board *b, unsigned cam, struct lga_factory_raw *raw)
{
	const struct lga_lens l = { .cam = cam, .chip = lga_lens_chip(cam) };
	const char *why = NULL;
	if (l.chip != NULL) {
		b->power->wait_us(b->power->ctx, l.chip->wait_us);
		why = lga_lens_ready(b, &l);
	}
	if (why == NULL) {
		why = lga_factory_bytes(b, cam, LGA_FACTORY_WHITE_AT, raw->white, LGA_FACTORY_WHITE_BYTES);
	}
	return why != NULL ? why : lga_factory_bytes(b, cam, LGA_FACTORY_GRID_AT, raw->grid, LGA_FACTORY_GRID_BYTES);
}

/* swap: 3 where each four bytes lie the other way round, else 0 */
static inline uint16_t
lga_factory_number(const uint8_t *piece, uint32_t at, unsigned swap)
{
	return (uint16_t)(piece[at ^ swap] << 8 | piece[(at + 1) ^ swap]);
}

static inline bool
lga_factory_sum(const uint8_t *piece, uint32_t from, uint32_t length)
{
	uint16_t sum = 0;
	for (uint32_t i = 0; i < length; i++) {
		sum = (uint16_t)(sum + piece[from + i]);
	}
	return sum == lga_factory_number(piece, from + length, 0);
}

static inline enum lga_factory_doubt
lga_factory_white(const uint8_t *piece, unsigned swap, bool sums, uint16_t white[3][2])
{
	for (unsigned k = 0; k < 3; k++) {
		uint32_t n[6];
		for (unsigned i = 0; i < 6; i++) {
			n[i] = lga_factory_number(piece, 14 * k + 2 * i, swap);
			if (n[i] == 0 || n[i] == 0xffff) {
				return LGA_FACTORY_EMPTY;
			}
		}
		if (sums && !lga_factory_sum(piece, 14 * k, 12)) {
			return LGA_FACTORY_SUM;
		}
		for (unsigned i = 0; i < 2; i++) {      /* to a thirty-second part: 1024 x level over the greens' mean */
			const uint32_t is = (i == 0 ? n[0] : n[3]) * 2048u / (n[1] + n[2]), said = n[4 + i];
			if ((is > said ? is - said : said - is) > said / 32 + 1) {
				return LGA_FACTORY_RATIO;
			}
			white[k][i] = (uint16_t)said;
		}
		if (k > 0 && (white[k][0] <= white[k - 1][0] || white[k][1] >= white[k - 1][1])) {
			return LGA_FACTORY_ORDER;
		}
	}
	return LGA_FACTORY_GOOD;
}

/* one colour's grid: which it is, or LGA_FACTORY_NEITHER and why */
static inline unsigned
lga_factory_colour(uint16_t g[LGA_FACTORY_HIGH][LGA_FACTORY_WIDE], enum lga_factory_doubt *doubt)
{
	uint32_t least = 0x10000, most = 0, at[2] = { 0, 0 }, corners = 0;
	*doubt = LGA_FACTORY_STEP;
	for (uint32_t i = 0; i < LGA_FACTORY_POINTS; i++) {
		const uint32_t x = i % LGA_FACTORY_WIDE, y = i / LGA_FACTORY_WIDE, v = g[y][x];
		const uint32_t left = x > 0 ? g[y][x - 1] : v, above = y > 0 ? g[y - 1][x] : v;
		if (v * 2 > left * 3 || left * 2 > v * 3 || v * 2 > above * 3 || above * 2 > v * 3) {
			return LGA_FACTORY_NEITHER;
		}
		if (v < least) {
			least = v;
			at[0] = i;
		}
		if (v > most) {
			most = v;
			at[1] = i;
		}
		corners += (x == 0 || x == LGA_FACTORY_WIDE - 1) && (y == 0 || y == LGA_FACTORY_HIGH - 1) ? v : 0;
	}
	*doubt = LGA_FACTORY_FLAT;
	if (most * 20 < least * 21 || most > least * 10) {
		return LGA_FACTORY_NEITHER;
	}
	*doubt = LGA_FACTORY_MIDDLE;
	const unsigned is = corners / 4 < g[LGA_FACTORY_HIGH / 2][LGA_FACTORY_WIDE / 2] ? LGA_FACTORY_BRIGHTNESS : LGA_FACTORY_GAIN;
	const uint32_t top = at[is == LGA_FACTORY_BRIGHTNESS], x = top % LGA_FACTORY_WIDE, y = top / LGA_FACTORY_WIDE;
	if (x < 4 || x > 12 || y < 3 || y > 9) {        /* the middle half: the picture is not cut from a corner of the lens's */
		return LGA_FACTORY_NEITHER;
	}
	*doubt = LGA_FACTORY_GOOD;
	return is;
}

static inline enum lga_factory_doubt
lga_factory_grid(const uint8_t *piece, unsigned swap, bool sums, struct lga_factory_facts *f)
{
	enum lga_factory_doubt doubt = LGA_FACTORY_GOOD;
	unsigned all = 0;
	for (uint32_t i = 0; i < 4 * LGA_FACTORY_POINTS; i++) {
		const uint16_t v = lga_factory_number(piece, 2 * i, swap);
		if (v == 0 || v == 0xffff) {
			return LGA_FACTORY_EMPTY;
		}
		f->grid[i / LGA_FACTORY_POINTS][i % LGA_FACTORY_POINTS / LGA_FACTORY_WIDE][i % LGA_FACTORY_WIDE] = v;
	}
	/* (that the front's sum is over all four grids is a guess; a grid it does not fit is not used) */
	if (sums && !lga_factory_sum(piece, 0, 8 * LGA_FACTORY_POINTS)) {
		return LGA_FACTORY_SUM;
	}
	for (unsigned c = 0; c < 4 && doubt == LGA_FACTORY_GOOD; c++) {
		const unsigned is = lga_factory_colour(f->grid[c], &doubt);
		if (doubt == LGA_FACTORY_GOOD && c > 0 && is != all) {
			doubt = LGA_FACTORY_MIDDLE;
		}
		all = is;
	}
	f->grid_is = doubt == LGA_FACTORY_GOOD ? all : LGA_FACTORY_NEITHER;
	return doubt;
}

/*
 * What is not believed is zeros in *f. In which order the main chip gives the four bytes of a word the reader could not tell:
 * as they come if that makes sense, else turned round.
 */
static inline void
lga_factory_judge(unsigned cam, const struct lga_factory_raw *raw, struct lga_factory_facts *f, enum lga_factory_doubt *white,
    enum lga_factory_doubt *grid)
{
	const bool white_sums = cam == LGA_CAM_FRONT || cam == LGA_CAM_ULTRAWIDE, grid_sum = cam == LGA_CAM_FRONT;
	*f = (struct lga_factory_facts){ .bytes = sizeof(*f) };
	*white = lga_factory_white(raw->white, 0, white_sums, f->white);
	*grid = lga_factory_grid(raw->grid, 0, grid_sum, f);
	if (cam == LGA_CAM_MAIN && *white != LGA_FACTORY_GOOD) {
		const enum lga_factory_doubt turned = lga_factory_white(raw->white, 3, false, f->white);
		*white = turned == LGA_FACTORY_GOOD ? turned : *white;
	}
	if (cam == LGA_CAM_MAIN && *grid != LGA_FACTORY_GOOD) {
		const enum lga_factory_doubt turned = lga_factory_grid(raw->grid, 3, false, f);
		*grid = turned == LGA_FACTORY_GOOD ? turned : *grid;
	}
	f->white_good = *white == LGA_FACTORY_GOOD;
	for (unsigned i = 0; !f->white_good && i < 6; i++) {
		f->white[i / 2][i % 2] = 0;
	}
	for (uint32_t i = 0; f->grid_is == LGA_FACTORY_NEITHER && i < 4 * LGA_FACTORY_POINTS; i++) {
		f->grid[i / LGA_FACTORY_POINTS][i % LGA_FACTORY_POINTS / LGA_FACTORY_WIDE][i % LGA_FACTORY_WIDE] = 0;
	}
}

#endif /* _HAKIOS_LGA_FACTORY_H_ */
