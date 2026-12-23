// SPDX-License-Identifier: MIT-0
/*
 * drivers/display/sweetfb/hakios.sweetfb_scan.h on a computer (tools/sweetfb-scan-test.sh, under the sanitizers): which
 * swaps are one whole surface, and copies that leave out what the buffer already holds but always end in the same picture.
 */
#include <stdio.h>
#include <stdlib.h>
#include "hakios.sweetfb_scan.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

#define W 1080u
#define H 2424u

static uint8_t rec[0x200];

static void
put(uint32_t at, uint32_t v)
{
	memcpy(rec + at, &v, 4);
}

static void
layer(uint32_t shift, uint32_t i, uint32_t id, int32_t dx, int32_t dy, uint32_t w, uint32_t h)
{
	put(0x54 + shift + 4 * i, id);
	put(0x64 + shift + 16 * i + 8, w);
	put(0x64 + shift + 16 * i + 12, h);
	put(0xc4 + shift + 16 * i, (uint32_t)dx);
	put(0xc4 + shift + 16 * i + 4, (uint32_t)dy);
	put(0xc4 + shift + 16 * i + 8, w);
	put(0xc4 + shift + 16 * i + 12, h);
}

static void
fresh(uint32_t shift, uint32_t mask)
{
	memset(rec, 0, sizeof(rec));
	put(0x50 + shift, 77);
	put(0x104 + shift, mask);
}

static void
wholes(void)
{
	for (uint32_t shift = 0; shift <= 0x48; shift += 0x48) {
		for (uint32_t i = 0; i < SFS_LAYERS; i++) {
			fresh(shift, 1u << i);
			layer(shift, i, 9 + i, 0, 0, W, H);
			CHECK(sfs_whole(rec, W, H) == 9 + i, "one surface, the display's size");
			CHECK(sfs_whole(rec, W, H - 1) == 0 && sfs_whole(rec, W - 1, H) == 0, "of another display");
		}
		fresh(shift, 1);
		CHECK(sfs_whole(rec, W, H) == 0, "a layer without a surface");
		layer(shift, 0, 9, 0, 0, W, H);
		put(0x104 + shift, 0);
		CHECK(sfs_whole(rec, W, H) == 0, "a surface whose layer is off");
		put(0x104 + shift, 1);
		layer(shift, 1, 10, 0, 0, W, H);
		CHECK(sfs_whole(rec, W, H) == 9, "a second whose layer is off");
		put(0x104 + shift, 5);
		CHECK(sfs_whole(rec, W, H) == 9, "a second that is on and has no surface is nothing");
		put(0x104 + shift, 1);
		if (shift == 0) {
			put(0x98, 5);
			CHECK(sfs_whole(rec, W, H) == 9, "the short record, with something where the longer one has its swap's number");
			put(0x98, 0);
		}
		put(0x104 + shift, 3);
		CHECK(sfs_whole(rec, W, H) == 0, "two");
		put(0x104 + shift, 1);
		for (uint32_t k = 0; k < 8; k++) {
			uint32_t at = (k < 4 ? 0x64 : 0xc4) + shift + 4 * (k & 3), was;

			memcpy(&was, rec + at, 4);
			for (int32_t d = -1; d <= 1; d += 2) {
				put(at, was + (uint32_t)d);
				CHECK(sfs_whole(rec, W, H) == 0, "moved, cut or scaled by one");
			}
			put(at, was);
		}
		CHECK(sfs_whole(rec, W, H) == 9, "and whole again");
	}
}

static uint32_t a[64][270], b[64][270], c[64][270];
static struct sfs_rows ra, rb;

static void
copies(void)
{
	uint64_t seen;
	uint32_t written = 0;
	bool right = true, differs = true;

	srand(1);
	for (uint32_t y = 0; y < 64; y++) {
		for (uint32_t x = 0; x < 270; x++) {
			a[y][x] = (uint32_t)rand();
		}
	}
	for (uint32_t y = 0; y < 64; y++) {
		written += sfs_row_copy(&ra, y, b[y], a[y], sizeof(a[y]));
	}
	CHECK(written == 64 && memcmp(a, b, sizeof(a)) == 0, "the first time every row is written");
	written = 0;
	for (uint32_t y = 0; y < 64; y++) {
		written += sfs_row_copy(&ra, y, b[y], a[y], sizeof(a[y]));
	}
	CHECK(written == 0, "the second time none");
	/* any one bit of a row changed is seen */
	seen = sfs_hash(a[0], sizeof(a[0]));
	for (uint32_t x = 0; x < 270; x++) {
		for (uint32_t bit = 0; bit < 32; bit++) {
			a[0][x] ^= 1u << bit;
			differs = differs && sfs_hash(a[0], sizeof(a[0])) != seen;
			a[0][x] ^= 1u << bit;
		}
	}
	CHECK(differs, "one bit anywhere in a row");
	/* two words changed places, and rows of one colour that differ in it by one */
	seen = sfs_hash(a[1], sizeof(a[1]));
	for (uint32_t x = 1; x < 270; x++) {
		uint32_t t = a[1][0];

		a[1][0] = a[1][x];
		a[1][x] = t;
		differs = differs && (a[1][0] == a[1][x] || sfs_hash(a[1], sizeof(a[1])) != seen);
		a[1][x] = a[1][0];
		a[1][0] = t;
	}
	for (uint32_t v = 0; v < 256; v++) {
		uint32_t one[270], other[270];

		for (uint32_t x = 0; x < 270; x++) {
			one[x] = 0xff000000u | v;
			other[x] = 0xff000000u | (v + 1);
		}
		differs = differs && sfs_hash(one, sizeof(one)) != sfs_hash(other, sizeof(other)) && sfs_hash(one, sizeof(one)) != 0;
	}
	CHECK(differs, "words that changed places, and plain rows");
	/* two buffers in turn, a few rows changed a frame, now and then somebody else draws into one: always the right picture */
	memset(&ra, 0, sizeof(ra));
	written = 0;
	for (uint32_t frame = 0; frame < 2000; frame++) {
		struct sfs_rows *held = frame & 1 ? &rb : &ra;
		uint32_t (*to)[270] = frame & 1 ? c : b;

		for (uint32_t k = 0; k < 3; k++) {
			a[(unsigned)rand() % 64][(unsigned)rand() % 270] ^= (uint32_t)rand();
		}
		if (frame % 37 == 0) {
			uint32_t y = (unsigned)rand() % 60;

			memset(to[y], (int)frame, sizeof(to[y]) * 4);
			sfs_forget(held, y, 4);
		}
		for (uint32_t y = 0; y < 64; y++) {
			written += sfs_row_copy(held, y, to[y], a[y], sizeof(a[y]));
		}
		right = right && memcmp(to, a, sizeof(a)) == 0;
	}
	CHECK(right, "after every frame the buffer holds that frame");
	CHECK(written < 2000 * 8, "and few rows were written");
	/* the same picture in both? */
	CHECK(!sfs_same(&ra, &rb, 64), "two frames that differ");
	for (uint32_t y = 0; y < 64; y++) {
		(void)sfs_row_copy(&ra, y, b[y], a[y], sizeof(a[y]));
		(void)sfs_row_copy(&rb, y, c[y], a[y], sizeof(a[y]));
	}
	CHECK(sfs_same(&ra, &rb, 64), "two that do not");
	CHECK(!sfs_same(&ra, &rb, 65), "a row nobody knows is not the same");
	CHECK(!sfs_same(&ra, &rb, 0) && !sfs_same(&ra, &rb, SFS_ROWS_MAX + 1), "no rows, or too many");
	sfs_forget(&ra, 63, 1);
	CHECK(!sfs_same(&ra, &rb, 64) && sfs_same(&ra, &rb, 63), "one forgotten, the last");
	{
		struct sfs_rows *one = malloc(sizeof(*one)), *other = malloc(sizeof(*other));

		memset(one, 1, sizeof(*one));
		memset(other, 1, sizeof(*other));
		CHECK(sfs_same(one, other, SFS_ROWS_MAX) && !sfs_same(one, other, SFS_ROWS_MAX + 1), "as many as there are");
		free(one);
		free(other);
	}
	sfs_forget(&ra, SFS_ROWS_MAX - 1, 0xffffffffu);
	sfs_forget(&ra, 0xffffffffu, 9);
	/* a row there is no room for */
	memset(b[0], 0, sizeof(b[0]));
	CHECK(sfs_row_copy(&ra, SFS_ROWS_MAX, b[0], a[0], sizeof(a[0])) && memcmp(b[0], a[0], sizeof(a[0])) == 0, "past the end: copied");
	CHECK(sfs_row_copy(&ra, SFS_ROWS_MAX, b[0], a[0], sizeof(a[0])), "every time");
}

int
main(void)
{
	wholes();
	copies();
	printf("sweetfb-scan-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
