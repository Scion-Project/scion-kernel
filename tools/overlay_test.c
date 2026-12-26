/* SPDX-License-Identifier: MIT-0 */
/* overlay_test.c: drivers/storage/overlay/hakios.overlay.h against a plain copy of the disk, by random reads and writes (tools/overlay-test.sh) */
#include <stdio.h>
#include <stdlib.h>
#include "hakios.overlay.h"

#define CHECK(c, ...) do { if (!(c)) { printf("overlay-test: FAIL: " __VA_ARGS__); printf("\n"); exit(1); } } while (0)

static uint8_t *disk, *was;
static uint64_t size, below_reads;
static int fail_in = -1, slabs_left = 1000;
static void *made[64];
static int nmade;

static int
below(void *ctx, uint64_t offset, uint8_t *to, uint64_t len)
{
	CHECK(ctx == &size, "the context");
	CHECK(offset <= size && len <= size - offset, "a read below outside the disk: %llu + %llu", (unsigned long long)offset, (unsigned long long)len);
	below_reads++;
	if (fail_in >= 0 && fail_in-- == 0) {
		memset(to, 0xa5, len);          /* a read that fails may have done a part of it */
		return 5;
	}
	memcpy(to, disk + offset, len);
	return 0;
}

static uint8_t *
slab_new(uint32_t bytes)
{
	CHECK(bytes == OVL_SLAB, "a slab's size");
	if (slabs_left-- <= 0) {
		return NULL;
	}
	uint8_t *p = malloc(bytes);
	memset(p, 0xee, bytes);         /* what was there before must not come out */
	made[nmade++] = p;
	return p;
}

/* the same where the file system has something: what it freed may read as anything until it is written again */
static bool
same(const uint8_t *a, const uint8_t *b, const uint8_t *known, uint64_t len)
{
	for (uint64_t i = 0; i < len; i++) {
		if (known[i] && a[i] != b[i]) {
			return false;
		}
	}
	return true;
}

static void
run(uint64_t bytes, unsigned seed, uint32_t max_slabs)
{
	size = bytes;
	disk = malloc(size);
	was = malloc(size);
	uint8_t *want = malloc(size), *buf = malloc(size), *known = malloc(size), before = 0;
	memset(known, 1, size);
	srand(seed);
	for (uint64_t i = 0; i < size; i++) {
		disk[i] = was[i] = want[i] = (uint8_t)(rand() >> 7);
	}
	struct overlay o = { .below = below, .ctx = &size, .slab_new = slab_new };
	uint32_t n = overlay_pieces(size);
	overlay_init(&o, size, calloc(n, 4), calloc(max_slabs, sizeof(uint8_t *)), max_slabs);
	nmade = 0;
	for (int i = 0; i < 4000; i++) {
		uint64_t at = (uint64_t)rand() % (size + 1), len = (uint64_t)rand() % (rand() % 4 ? 9000 : 200000);

		if (rand() % 2) {
			at &= ~(uint64_t)4095;
		}
		len = len > size - at ? size - at : len;
		if (rand() % 8 == 0) {
			uint64_t a = (at + 4095) & ~4095ull, b = (at + len) & ~4095ull;
			uint32_t used = o.used, freed = overlay_unmap(&o, at, len);

			CHECK(o.used == used - freed, "freed %u of %u and %u are left", freed, used, o.used);
			if (a < b) {
				memset(known + a, 0, b - a);
			}
		} else if (rand() % 3 == 0) {
			for (uint64_t k = 0; k < len; k++) {
				buf[k] = (uint8_t)(rand() >> 5);
			}
			int e = overlay_write(&o, at, buf, len);
			if (e == OVL_OK) {
				memcpy(want + at, buf, len);
				memset(known + at, 1, len);
			} else {
				CHECK(e == OVL_FULL && o.spare == 0 && o.taken == o.slabs_max * OVL_SLAB_PIECES, "a write failed (%d) with room left", e);
				/* what was written before the limit was found: whole pieces from the start */
				CHECK(overlay_read(&o, at, want + at, len) == OVL_OK, "read back");
				uint64_t k = 0;
				while (k < len && want[at + k] == buf[k]) {
					k++;
				}
			}
		} else {
			CHECK(overlay_read(&o, at, buf, len) == OVL_OK, "a read");
			CHECK(same(buf, want + at, known + at, len), "a read at %llu gave other bytes (seed %u)", (unsigned long long)at, seed);
		}
	}
	CHECK(overlay_read(&o, 0, buf, size) == OVL_OK && same(buf, want, known, size), "the whole disk at the end");
	CHECK(memcmp(disk, was, size) == 0, "the disk below was changed");
	CHECK(overlay_read(&o, size, &before, 1) == OVL_RANGE && overlay_write(&o, size - 1, buf, 2) == OVL_RANGE &&
	    overlay_read(&o, UINT64_MAX, buf, 2) == OVL_RANGE && overlay_write(&o, 1, buf, UINT64_MAX) == OVL_RANGE, "past the end");
	for (int i = 0; i < nmade; i++) {
		free(made[i]);
	}
	free(o.map); free(o.slab); free(disk); free(was); free(want); free(known); free(buf);
}

/* files made and deleted again and again: 4 KB at a time in any order, and never more on the disk than the memory holds */
static void
files(void)
{
	enum { BLOCKS = 40 * 256, AT_ONCE = 200 };              /* 40 MB in blocks of 4 KB; 200 pieces in 4 slabs */
	static uint32_t mine[AT_ONCE];
	uint8_t *b = malloc(OVL_PIECE), *slab[4];
	uint32_t next = 0;

	size = BLOCKS * 4096ull;
	disk = calloc(1, size);
	struct overlay o = { .below = below, .ctx = &size, .slab_new = slab_new };
	overlay_init(&o, size, calloc(overlay_pieces(size), 4), slab, 4);
	nmade = 0;
	for (int i = 0; i < 20000; i++) {
		int k = rand() % AT_ONCE;
		uint32_t first = (unsigned)rand() % 4;

		for (uint32_t q = 0; mine[k] != 0 && q < 4; q++) {      /* the file here goes, a block at a time */
			uint64_t at = (uint64_t)(mine[k] - 1) * OVL_PIECE;

			CHECK(overlay_read(&o, at, b, 4096) == OVL_OK && (q != 0 || (b[0] == (uint8_t)mine[k] && b[4095] == b[0])), "a file's bytes");
			CHECK(overlay_unmap(&o, at + (first + q) % 4 * 4096, 4096) == (q == 3), "a piece is free with its last block, and not before");
		}
		uint32_t looked = 0;
		while (o.map[next = (next + 1) % overlay_pieces(size)] != 0) {
			CHECK(++looked < overlay_pieces(size), "no place left");
		}
		mine[k] = next + 1;                             /* and a new one comes, in a new place: HFS goes on from the last one */
		memset(b, (uint8_t)mine[k], OVL_PIECE);
		for (uint32_t q = 0; q < 4; q++) {
			CHECK(overlay_write(&o, (uint64_t)next * OVL_PIECE + q * 4096, b, 4096) == OVL_OK, "full after %d files, %u pieces used", i, o.used);
		}
	}
	CHECK(o.used <= AT_ONCE && o.slabs <= 4, "%u pieces in %u slabs for %d files", o.used, o.slabs, AT_ONCE);
	/* freed, then a part of it written again: that part is there, and the rest does not go with the next free */
	uint64_t at = (uint64_t)(mine[0] - 1) * OVL_PIECE;
	(void)overlay_unmap(&o, at, 3 * 4096);
	CHECK(overlay_write(&o, at + 4100, (const uint8_t *)"again", 5) == OVL_OK && overlay_unmap(&o, at + 3 * 4096, 4096) == 0, "freed with a new block in it");
	CHECK(overlay_read(&o, at + 4100, b, 5) == OVL_OK && memcmp(b, "again", 5) == 0, "the new block");
	CHECK(overlay_unmap(&o, at + 4097, 4095) == 0 && overlay_unmap(&o, at + 4096, 4096) == 1, "a part of a block is not a block");
	/* a failed read below does not lose the memory that was free */
	uint32_t spare = o.spare;
	fail_in = 0;
	CHECK(overlay_write(&o, at + 5, b, 1) == OVL_BELOW && o.spare == spare && o.map[at / OVL_PIECE] == 0, "free memory lost by a failed read");
	fail_in = 0;
	CHECK(overlay_write(&o, at + 5, b, 1) == OVL_BELOW && overlay_write(&o, at + 5, b, 1) == OVL_OK && o.spare != spare, "and taken after it");
	(void)overlay_unmap(&o, 0, size);
	CHECK(o.used == 0, "all freed, and %u pieces are left", o.used);
	for (uint32_t i = 0; i < overlay_pieces(size); i++) {   /* all the memory there is can still be had */
		(void)overlay_write(&o, (uint64_t)i * OVL_PIECE, b, OVL_PIECE);
	}
	CHECK(o.used == 4 * OVL_SLAB_PIECES && o.spare == 0, "%u pieces of %u had, after a failed read", o.used, 4 * OVL_SLAB_PIECES);
	/* the file system stops when it is told that there is no room; its journal goes on */
	(void)overlay_unmap(&o, 0, size);
	uint32_t n = 0;
	for (; overlay_room(&o) != 0; n++) {
		uint64_t room = overlay_room(&o);

		CHECK(overlay_write(&o, (uint64_t)n * OVL_PIECE, b, 1) == OVL_OK && overlay_room(&o) == room - OVL_PIECE, "the room after a write");
	}
	uint64_t none = o.refused;
	for (uint32_t i = 0; i < 4 * OVL_SLAB_PIECES / 8; i++) {
		CHECK(overlay_write(&o, (uint64_t)(n + i) * OVL_PIECE, b, 1) == OVL_OK && overlay_room(&o) == 0, "the journal's part");
	}
	CHECK(n == 4 * OVL_SLAB_PIECES * 7 / 8 && o.refused == none, "%u pieces were the files'", n);
	CHECK(overlay_unmap(&o, 0, OVL_PIECE) == 1 && overlay_room(&o) == 0 && overlay_unmap(&o, OVL_PIECE, 40 * OVL_PIECE) == 40 &&
	    overlay_room(&o) == 9 * OVL_PIECE, "and there is room again after a free");
	CHECK(overlay_unmap(&o, size, 1) == 0 && overlay_unmap(&o, 1, UINT64_MAX) == 0, "a free past the end");
	for (int i = 0; i < nmade; i++) {
		free(made[i]);
	}
	free(o.map); free(disk); free(b);
}

int
main(void)
{
	files();
	for (unsigned s = 1; s <= 6; s++) {
		run(s % 2 ? 3 * 1024 * 1024 + 512 * s : 2 * 1024 * 1024, s, 8);         /* room for all of it */
	}
	run(5 * 1024 * 1024, 9, 2);                                                     /* the limit found on the way */

	/* a failure below: said, and the piece stays what it was; then it works */
	static uint8_t d[OVL_PIECE * 3], b[OVL_PIECE * 3];
	disk = d; size = sizeof(d); nmade = 0;
	memset(d, 7, sizeof(d));
	uint32_t map[3] = { 0 };
	uint8_t *slab[1];
	struct overlay o = { .below = below, .ctx = &size, .slab_new = slab_new };
	overlay_init(&o, size, map, slab, 1);
	fail_in = 0;
	CHECK(overlay_write(&o, 5, (const uint8_t *)"x", 1) == OVL_BELOW && map[0] == 0 && o.used == 0, "a failed read below left a piece behind");
	fail_in = 0;
	CHECK(overlay_read(&o, 0, b, 10) == OVL_BELOW, "a failed read is said");
	CHECK(overlay_write(&o, 5, (const uint8_t *)"x", 1) == OVL_OK && overlay_read(&o, 4, b, 3) == OVL_OK && b[0] == 7 && b[1] == 'x' && b[2] == 7, "and then it works");
	/* a whole piece needs no read below; pieces side by side are read in one */
	below_reads = 0;
	CHECK(overlay_write(&o, OVL_PIECE, b, OVL_PIECE) == OVL_OK && below_reads == 0, "a whole piece was read before it was written");
	map[0] = map[1] = 0;
	CHECK(overlay_read(&o, 0, b, sizeof(b)) == OVL_OK && below_reads == 1, "three pieces side by side took %llu reads", (unsigned long long)below_reads);
	/* no memory */
	overlay_init(&o, size, map, slab, 1);
	slabs_left = 0;
	CHECK(overlay_write(&o, 0, b, 1) == OVL_FULL && o.refused == 1 && map[0] == 0, "no memory");
	CHECK(overlay_pieces(0) == 0 && overlay_pieces(1) == 1 && overlay_pieces(OVL_PIECE) == 1 && overlay_pieces(UINT64_MAX) == 0, "pieces");
	free(made[0]);
	printf("overlay-test: PASS\n");
	return 0;
}
