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

static void
run(uint64_t bytes, unsigned seed, uint32_t max_slabs)
{
	size = bytes;
	disk = malloc(size);
	was = malloc(size);
	uint8_t *want = malloc(size), *buf = malloc(size), before = 0;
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
		if (rand() % 3 == 0) {
			for (uint64_t k = 0; k < len; k++) {
				buf[k] = (uint8_t)(rand() >> 5);
			}
			bool full = o.slabs == o.slabs_max;
			int e = overlay_write(&o, at, buf, len);
			if (e == OVL_OK) {
				memcpy(want + at, buf, len);
			} else {
				CHECK(e == OVL_FULL && full, "a write failed (%d) with room left", e);
				/* what was written before the limit was found: whole pieces from the start */
				CHECK(overlay_read(&o, at, want + at, len) == OVL_OK, "read back");
				uint64_t k = 0;
				while (k < len && want[at + k] == buf[k]) {
					k++;
				}
			}
		} else {
			CHECK(overlay_read(&o, at, buf, len) == OVL_OK, "a read");
			CHECK(memcmp(buf, want + at, len) == 0, "a read at %llu gave other bytes (seed %u)", (unsigned long long)at, seed);
		}
	}
	CHECK(overlay_read(&o, 0, buf, size) == OVL_OK && memcmp(buf, want, size) == 0, "the whole disk at the end");
	CHECK(memcmp(disk, was, size) == 0, "the disk below was changed");
	CHECK(overlay_read(&o, size, &before, 1) == OVL_RANGE && overlay_write(&o, size - 1, buf, 2) == OVL_RANGE &&
	    overlay_read(&o, UINT64_MAX, buf, 2) == OVL_RANGE && overlay_write(&o, 1, buf, UINT64_MAX) == OVL_RANGE, "past the end");
	for (int i = 0; i < nmade; i++) {
		free(made[i]);
	}
	free(o.map); free(o.slab); free(disk); free(was); free(want); free(buf);
}

int
main(void)
{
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
