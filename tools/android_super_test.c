// SPDX-License-Identifier: MIT-0
/*
 * drivers/storage/super/hakios.lpro.h on a computer (tools/android-super-test.sh, under the sanitizers): a "super" made here
 * the way Android's liblp lays one out (two geometries, two slots, each metadata twice, SHA-256 sums), its partitions found
 * and read back; then the same with one thing after another broken, down to every byte of the tables turned over. A read past
 * the end of super fails, as the driver's does. The offsets here are written out, not taken from the header.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.lpro.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* ---- SHA-256 (FIPS 180-4), for this test alone ---- */
static uint32_t
ror(uint32_t x, int n)
{
	return x >> n | x << (32 - n);
}

static void
sha256(const void *data, size_t length, uint8_t sum[32])
{
	static uint32_t k[64], first[8];
	uint32_t h[8];
	uint8_t *m;
	size_t whole = (length + 9 + 63) / 64 * 64;

	if (k[0] == 0) {        /* the fractions of the cube (and square) roots of the first primes */
		for (int n = 2, i = 0; i < 64; n++) {
			int prime = 1;

			for (int d = 2; d * d <= n; d++) {
				prime &= n % d != 0;
			}
			if (prime) {
				unsigned __int128 lo = 0, hi = (unsigned __int128)8 << 32;

				while (hi - lo > 1) {   /* floor(cbrt(n) * 2^32) */
					unsigned __int128 mid = (lo + hi) / 2;

					if (mid * mid * mid <= (unsigned __int128)n << 96) lo = mid; else hi = mid;
				}
				k[i] = (uint32_t)lo;
				if (i < 8) {
					lo = 0;
					hi = (unsigned __int128)8 << 32;
					while (hi - lo > 1) {
						unsigned __int128 mid = (lo + hi) / 2;

						if (mid * mid <= (unsigned __int128)n << 64) lo = mid; else hi = mid;
					}
					first[i] = (uint32_t)lo;
				}
				i++;
			}
		}
	}
	memcpy(h, first, sizeof(h));
	m = calloc(1, whole);
	memcpy(m, data, length);
	m[length] = 0x80;
	for (int i = 0; i < 8; i++) {
		m[whole - 1 - i] = (uint8_t)((uint64_t)length * 8 >> (8 * i));
	}
	for (size_t at = 0; at < whole; at += 64) {
		uint32_t w[64], v[8];

		for (int i = 0; i < 16; i++) {
			w[i] = (uint32_t)m[at + 4 * i] << 24 | (uint32_t)m[at + 4 * i + 1] << 16 | (uint32_t)m[at + 4 * i + 2] << 8 | m[at + 4 * i + 3];
		}
		for (int i = 16; i < 64; i++) {
			w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] +
			    (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
		}
		memcpy(v, h, sizeof(v));
		for (int i = 0; i < 64; i++) {
			uint32_t t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
			uint32_t t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));

			memmove(v + 1, v, 28);
			v[4] += t1;
			v[0] = t1 + t2;
		}
		for (int i = 0; i < 8; i++) {
			h[i] += v[i];
		}
	}
	free(m);
	for (int i = 0; i < 32; i++) {
		sum[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
	}
}

/* ---- a super of 8 MB ---- */
#define SIZE            (8u << 20)
#define MOST            65536u
#define META(slot, copy) (12288u + MOST * ((slot) + 2 * (copy)))

static uint8_t *disk;
static uint8_t scratch[262144];
static uint32_t reads_outside;

static int
disk_read(void *ctx, uint64_t at, void *dst, uint32_t length)
{
	(void)ctx;
	if (at > SIZE || length > SIZE - at) {
		reads_outside++;
		return 5;
	}
	memcpy(dst, disk + at, length);
	return 0;
}

static void le16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void le32(uint8_t *p, uint32_t v) { le16(p, v); le16(p + 2, v >> 16); }
static void le64(uint8_t *p, uint64_t v) { le32(p, (uint32_t)v); le32(p + 4, (uint32_t)(v >> 32)); }

struct extent { uint64_t sectors, at; uint32_t kind, device; };
struct part { const char *name; uint32_t first, count; };

/* the sums of a metadata made again, after something in it was changed on purpose */
static void
sums(uint8_t *h)
{
	uint8_t *tables = h + 256;

	sha256(tables, (uint32_t)h[44] | (uint32_t)h[45] << 8, h + 48);
	memset(h + 12, 0, 32);
	sha256(h, 256, h + 12);
}

static void
metadata(uint8_t *h, const struct part *parts, unsigned np, const struct extent *ext, unsigned ne)
{
	uint8_t *t = h + 256;

	memset(h, 0, MOST);
	le32(h, 0x414c5030);
	le16(h + 4, 10);
	le16(h + 6, 2);
	le32(h + 8, 256);
	le32(h + 80, 0);
	le32(h + 84, np);
	le32(h + 88, 52);
	for (unsigned i = 0; i < np; i++, t += 52) {
		strncpy((char *)t, parts[i].name, 36);
		le32(t + 36, 1);
		le32(t + 40, parts[i].first);
		le32(t + 44, parts[i].count);
	}
	le32(h + 92, 52 * np);
	le32(h + 96, ne);
	le32(h + 100, 24);
	for (unsigned i = 0; i < ne; i++, t += 24) {
		le64(t, ext[i].sectors);
		le32(t + 8, ext[i].kind);
		le64(t + 12, ext[i].at);
		le32(t + 20, ext[i].device);
	}
	le32(h + 44, 52 * np + 24 * ne);
	sums(h);
}

static void
geometry(uint8_t *g)
{
	memset(g, 0, 4096);
	le32(g, 0x616c4467);
	le32(g + 4, 52);
	le32(g + 40, MOST);
	le32(g + 44, 2);
	le32(g + 48, 4096);
	sha256(g, 52, g + 8);
}

static const struct part parts_a[] = { { "system_a", 0, 1 }, { "vendor_a", 1, 3 }, { "vendor_b", 0, 0 }, { "vendor_dlkm_a", 4, 1 } };
static const struct part parts_b[] = { { "system_b", 0, 1 }, { "vendor_b", 1, 3 }, { "vendor_a", 0, 0 }, { "vendor_dlkm_b", 4, 1 } };
/* the vendor in three pieces, out of order, the one in the middle zeroes: sectors 4000.., zeroes, 2100.. */
static const struct extent ext_a[] = { { 100, 9000, 0, 0 }, { 16, 4000, 0, 0 }, { 8, 0, 1, 0 }, { 24, 2100, 0, 0 }, { 8, 2200, 0, 0 } };
static const struct extent ext_b[] = { { 100, 9000, 0, 0 }, { 16, 5000, 0, 0 }, { 8, 0, 1, 0 }, { 24, 3100, 0, 0 }, { 8, 2200, 0, 0 } };

static void
make(void)
{
	for (uint32_t i = 0; i < SIZE; i++) {
		disk[i] = (uint8_t)(i ^ i >> 9 ^ i >> 17);
	}
	memset(disk, 0, 1u << 20);
	geometry(disk + 4096);
	geometry(disk + 8192);
	for (unsigned copy = 0; copy < 2; copy++) {
		metadata(disk + META(0, copy), parts_a, 4, ext_a, 5);
		metadata(disk + META(1, copy), parts_b, 4, ext_b, 5);
	}
}

static void
scratch_sha256(const void *data, size_t length, uint8_t sum[32])
{
	if (length > (size_t)(scratch + sizeof(scratch) - (const uint8_t *)data)) {
		reads_outside++;        /* (said here: a compiler may fold the copy the sanitizer would have seen) */
		return;
	}
	sha256(data, length, sum);
}

static const struct lpro lp = { disk_read, scratch_sha256, NULL, scratch };

static int
find(unsigned slot, const char *name, struct lpro_partition *p)
{
	memset(p, 0, sizeof(*p));
	return lpro_find(&lp, SIZE, slot, name, p);
}

static uint8_t
expect(uint32_t at, uint32_t one, uint32_t two)
{
	uint32_t from = at < 16 * 512 ? one * 512 + at : at < 24 * 512 ? 0 : two * 512 + (at - 24 * 512);

	return from == 0 ? 0 : disk[from];
}

int
main(void)
{
	static const uint8_t abc[32] = { 0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
		0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad };
	struct lpro_partition p;
	uint8_t sum[32], *whole = malloc(48 * 512), save;

	sha256("abc", 3, sum);
	CHECK(memcmp(sum, abc, 32) == 0, "this test's own SHA-256");
	disk = malloc(SIZE);
	make();

	CHECK(find(0, "vendor_a", &p) == 0 && p.extents == 3 && p.bytes == 24576, "vendor_a by slot 0's tables");
	CHECK(p.extent[0].at == 2048000 && p.extent[0].bytes == 8192 && !p.extent[0].zero && p.extent[1].zero && p.extent[1].bytes == 4096 &&
	    p.extent[2].at == 1075200 && p.extent[2].bytes == 12288, "... its three pieces");
	CHECK(lpro_read(&lp, &p, 0, whole, 24576) == 0, "all of it read");
	for (uint32_t i = 0; i < 24576; i++) {
		if (whole[i] != expect(i, 4000, 2100)) {
			CHECK(0, "a byte of it");
			break;
		}
	}
	srand(27);
	for (int i = 0; i < 5000; i++) {
		uint32_t at = (uint32_t)rand() % 24577, n = (uint32_t)rand() % (24577 - at), bad = 0;

		CHECK(lpro_read(&lp, &p, at, whole, n) == 0, "a piece of it read");
		for (uint32_t b = 0; b < n; b++) {
			bad += whole[b] != expect(at + b, 4000, 2100);
		}
		CHECK(bad == 0, "... right");
	}
	CHECK(lpro_read(&lp, &p, 24576, whole, 0) == 0 && lpro_read(&lp, &p, 24576, whole, 1) == 22 && lpro_read(&lp, &p, 24000, whole, 577) == 22 &&
	    lpro_read(&lp, &p, ~0ull, whole, 2) == 22, "nothing past its end");
	CHECK(find(1, "vendor_b", &p) == 0 && p.extent[0].at == 2560000, "vendor_b by slot 1's");
	CHECK(find(0, "vendor_b", &p) == 2, "an empty one is not there");
	CHECK(find(0, "vendor", &p) == 2 && find(0, "vendor_a2", &p) == 2 && find(0, "odm_a", &p) == 2, "a name is matched whole");
	CHECK(find(2, "vendor_a", &p) == 2, "no third slot");

	/* one copy broken: the other is taken; both: nothing */
	disk[4096 + 41]++;
	CHECK(find(0, "vendor_a", &p) == 0, "the first geometry broken");
	disk[8192 + 41]++;
	CHECK(find(0, "vendor_a", &p) == 22, "both");
	make();
	disk[META(0, 0) + 256 + 60]++;
	CHECK(find(0, "vendor_a", &p) == 0 && p.extent[0].at == 2048000, "the first tables broken");
	disk[META(0, 1) + 256 + 60]++;
	CHECK(find(0, "vendor_a", &p) == 22, "both");
	CHECK(find(1, "vendor_b", &p) == 0, "... and slot 1 as good as before");
	make();
	disk[META(0, 0) + 100]++;       /* the size of an extent's entry: the header's own sum says no */
	disk[META(0, 1) + 100]++;
	CHECK(find(0, "vendor_a", &p) == 22, "a header changed");

	/* tables that say something they may not, with right sums */
	static const struct { uint32_t at, value; const char *what; } wild[] = {
		{ 256 + 52 + 44, 17, "seventeen pieces" },
		{ 256 + 52 + 44, 0xffffffff, "four thousand million pieces" },
		{ 256 + 52 + 40, 4, "pieces past the end of their table" },
		{ 256 + 52 + 40, 0xffffffff, "a first piece that wraps around" },
		{ 256 + 208 + 24, 0, "a piece of no sectors" },
		{ 256 + 208 + 24, 12385, "a piece past the end of super" },
		{ 256 + 208 + 24 + 4, 1, "a piece larger than super" },
		{ 256 + 208 + 24 + 12, 16369, "a piece that begins too late" },
		{ 256 + 208 + 24 + 16, 0x80000000, "a piece that begins where sums wrap" },
		{ 256 + 208 + 24 + 8, 2, "a kind nobody knows" },
		{ 256 + 208 + 24 + 20, 1, "a piece on another disk" },
		{ 84, 1261, "more partitions than the tables hold" },
		{ 88, 0, "partitions of no size" },
		{ 88, 48, "partitions too small" },
		{ 96, 0x10000000, "extents without end" },
		{ 92, 0xfffffff0, "extents before the tables" },
		{ 92, 208 + 120 + 24, "extents after the tables, good ones" },
		{ 4, 11, "a version nobody knows" },
	};
	for (unsigned i = 0; i < sizeof(wild) / sizeof(wild[0]); i++) {
		make();
		for (unsigned copy = 0; copy < 2; copy++) {
			uint8_t *h = disk + META(0, copy);

			/* what lies after the tables looks like more pieces, good ones: only their count says they are not */
			for (unsigned x = 0; x < 4; x++) {
				le64(h + 256 + 208 + 120 + 24 * x, 1);
				le64(h + 256 + 208 + 120 + 24 * x + 12, 3000);
			}
			if (wild[i].at == 4) le16(h + 4, 11); else le32(h + wild[i].at, wild[i].value);
			sums(h);
		}
		CHECK(find(0, "vendor_a", &p) == 22, wild[i].what);
	}
	make();
	for (unsigned n = 16; n <= 17; n++) {
		struct extent many[17];
		const struct part one = { "vendor_a", 0, n };

		for (unsigned i = 0; i < n; i++) {
			many[i] = (struct extent){ 1, 3000 + i, 0, 0 };
		}
		metadata(disk + META(0, 0), &one, 1, many, n);
		metadata(disk + META(0, 1), &one, 1, many, n);
		CHECK(find(0, "vendor_a", &p) == (n == 16 ? 0 : 22), "sixteen pieces, and not seventeen");
	}
	{
		static const struct extent some = { 1, 3000, 0, 0 };
		static const struct part one = { "a_name_that_fills_all_36_of_its_char", 0, 1 };

		metadata(disk + META(0, 0), &one, 1, &some, 1);
		CHECK(find(0, "a_name_that_fills_all_36_of_its_char", &p) == 0 && find(0, "a_name_that_fills_all_36_of_its_characters", &p) == 2,
		    "a name as long as its field, and a longer one");
	}
	make();
	for (unsigned copy = 0; copy < 2; copy++) {
		uint8_t *h = disk + META(0, copy);

		le32(h + 44, 0x40000);
		memset(h + 12, 0, 32);
		sha256(h, 256, h + 12);
	}
	CHECK(find(0, "vendor_a", &p) == 22, "tables larger than their room");
	make();
	for (unsigned copy = 0; copy < 2; copy++) {
		uint8_t *g = disk + 4096 + 4096 * copy;

		le32(g + 40, 0x10000000);
		memset(g + 8, 0, 32);
		sha256(g, 52, g + 8);
	}
	CHECK(find(0, "vendor_a", &p) == 22, "a geometry that asks for 256 MB of tables");

	/* every byte of the first copies turned over, one at a time: the second is as good, and nothing is read outside */
	make();
	for (uint32_t at = 4096; at < 4096 + 52; at++) {
		save = disk[at];
		disk[at] ^= 0xff;
		CHECK(find(0, "vendor_a", &p) == 0 && p.extent[2].at == 1075200, "a byte of the geometry");
		disk[at] = save;
	}
	for (uint32_t at = META(0, 0); at < META(0, 0) + 256 + 208 + 120; at++) {
		save = disk[at];
		disk[at] ^= 0xff;
		CHECK(find(0, "vendor_a", &p) == 0 && p.extent[2].at == 1075200, "a byte of the tables");
		disk[at] = save;
	}
	CHECK(reads_outside == 0, "nothing outside super, or the caller's room, was asked for");

	free(whole);
	free(disk);
	printf("android-super-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
