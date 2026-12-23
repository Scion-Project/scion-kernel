// SPDX-License-Identifier: MIT-0
/*
 * drivers/modem/hakios.f2fsro.h on a computer, over an image the file system's own tools made: usage f2fsro_test IMAGE (see
 * tools/modem/f2fsro-test.sh, which has it and says what is in it). The image is in memory that cannot be written. Every kind of
 * file is read and compared; a file system that was not closed is refused; and with bytes bent, a few thousand times: any
 * answer will do, but nothing may be read outside the memory given (the sanitizers), and it has to end.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "hakios.f2fsro.h"

#define MOST            (5u << 20)
#define PACK            (512u * 4096u)          /* the second checkpoint is a segment behind the first */

static uint8_t *image;
static uint64_t image_size;
static unsigned reads;
static uint8_t *out;
static int failed;

#define CHECK(c, what) do { \
	if (!(c)) { \
		printf("f2fsro_test: %d: %s\n", __LINE__, what); \
		failed = 1; \
	} \
} while (0)

static int
rd(void *ctx, uint64_t off, void *dst, uint32_t len)
{
	(void)ctx;
	reads++;
	if (off > image_size || len > image_size - off) {
		return EIO;
	}
	memcpy(dst, image + off, len);
	return 0;
}

static int
take(const char *name, uint64_t most, uint64_t *size)
{
	struct f2fsro fs = { .read = rd, .scratch = malloc(F2FSRO_SCRATCH) };
	int e = f2fsro_open(&fs);

	*size = 0;
	if (e == 0) {
		e = f2fsro_read_file(&fs, name, out, most, size);
	}
	free(fs.scratch);
	return e;
}

/* the image's files are made up: block b of file f is the word f + b * 0x9e3779b1 over and over */
static bool
is_file(uint32_t f, uint64_t size)
{
	for (uint64_t i = 0; i < size; i += 4) {
		uint32_t w;

		memcpy(&w, out + i, 4);
		if (w != f + (uint32_t)(i / 4096) * 0x9e3779b1u) {
			return false;
		}
	}
	return true;
}

static void
files(void)
{
	uint64_t size;
	unsigned all = 0;

	CHECK(take("nv_normal.bin", MOST, &size) == 0 && size == 524288 && is_file(1, size), "nv_normal.bin");
	CHECK(take("nv_protected.bin", MOST, &size) == 0 && size == 524288 && is_file(2, size), "nv_protected.bin");
	CHECK(take("long.bin", MOST, &size) == 0 && size == 4718592 && is_file(3, size), "a file with blocks of addresses of its own");
	CHECK(take("small.txt", MOST, &size) == 0 && size == 8 && memcmp(out, "made up\n", 8) == 0, "a file inside its inode");
	for (unsigned i = 0; i < 300; i++) {
		char name[40];

		snprintf(name, sizeof(name), "a_name_of_some_length_%u", i);
		all += take(name, MOST, &size) == 0 && size == 0;
	}
	CHECK(all == 300, "every name of a long directory");
	CHECK(take("nv_normal.bin", 524287, &size) == ENOSPC && size == 524288, "a file larger than its place");
	CHECK(take("nv_none.bin", MOST, &size) == ENOENT && take("", MOST, &size) != 0 && take("nv_normal", MOST, &size) == ENOENT, "a file that is not there");
}

/* a checkpoint's outer block with its checksum right again */
static void
seal(uint8_t *block)
{
	uint32_t at = f2fsro_le32(block + 164), crc = f2fsro_crc(0xF2F52010u, block, at);

	if (at < 4092) {
		crc = f2fsro_crc(crc, block + at + 4, 4096 - at - 4);
	}
	memcpy(block + at, &crc, 4);
}

/* the node table's block for a file in its second place, as the checkpoint's bitmap can say */
static void
second_table(void)
{
	struct f2fsro fs = { .read = rd, .scratch = malloc(F2FSRO_SCRATCH) };
	uint8_t *first = image + f2fsro_le32(image + 1024 + 76) * 4096ull, *table;
	uint32_t ino = 0, bits;
	uint64_t size;

	CHECK(f2fsro_open(&fs) == 0 && f2fsro_lookup(&fs, "nv_normal.bin", &ino) == 0, "opened");
	bits = (uint32_t)(fs.nat_bits - fs.scratch) + ino / 455 / 8;
	table = image + 4096ull * (fs.nat + ino / 455);
	mprotect(image, image_size, PROT_READ | PROT_WRITE);
	memcpy(table + PACK, table, 4096);
	memset(table, 0, 4096);
	for (int pack = 0; pack < 2; pack++, first += PACK) {
		if (f2fsro_le32(first + 136) >= 2 && f2fsro_le32(first + 136) <= 512) {
			first[bits] |= (uint8_t)(0x80u >> (ino / 455 & 7));
			seal(first);
		}
	}
	mprotect(image, image_size, PROT_READ);
	CHECK(take("nv_normal.bin", MOST, &size) == 0 && size == 524288 && is_file(1, size), "a file through the table's second copy");
	free(fs.scratch);
}

/* a node's place that only the checkpoint's journal knows */
static void
journal(void)
{
	struct f2fsro fs = { .read = rd, .scratch = malloc(F2FSRO_SCRATCH) };
	uint32_t ino = 0, at, block, cp;
	uint8_t *entry[2], *j = NULL;
	uint64_t size;

	CHECK(f2fsro_open(&fs) == 0 && f2fsro_lookup(&fs, "nv_normal.bin", &ino) == 0, "opened");
	cp = f2fsro_le32(image + 1024 + 76);
	for (block = cp; block < cp + 1024 && j == NULL; block++) {
		j = memcmp(image + block * 4096ull, fs.scratch + 4096, 4096) == 0 ? image + block * 4096ull : NULL;
	}
	CHECK(j != NULL, "the journal's block");
	if (j == NULL) {
		exit(1);
	}
	entry[0] = image + 4096ull * (fs.nat + ino / 455) + ino % 455 * 9;
	entry[1] = entry[0] + PACK;
	at = f2fsro_le32(entry[0] + 5) != 0 ? f2fsro_le32(entry[0] + 5) : f2fsro_le32(entry[1] + 5);
	j += fs.journal - (fs.scratch + 4096);
	mprotect(image, image_size, PROT_READ | PROT_WRITE);
	memset(entry[0], 0, 9);
	memset(entry[1], 0, 9);
	CHECK(take("nv_normal.bin", MOST, &size) == EIO, "a node that is nowhere");
	j[0] = 1;
	j[1] = 0;
	memset(j + 2, 0, 13);
	memcpy(j + 2, &ino, 4);
	memcpy(j + 2 + 5, &ino, 4);
	memcpy(j + 2 + 9, &at, 4);
	mprotect(image, image_size, PROT_READ);
	CHECK(take("nv_normal.bin", MOST, &size) == 0 && size == 524288 && is_file(1, size), "a node the journal has");
	free(fs.scratch);
}

/* what Android leaves when the power goes: the last checkpoint does not say that it was closed */
static void
not_closed(void)
{
	uint32_t cp = f2fsro_le32(image + 1024 + 76);
	uint64_t size;

	mprotect(image, image_size, PROT_READ | PROT_WRITE);
	for (uint32_t pack = 0; pack < 2; pack++) {
		uint8_t *first = image + cp * 4096ull + pack * PACK, *both[2] = { first, first };

		if (f2fsro_le32(first + 136) < 2 || f2fsro_le32(first + 136) > 512) {
			continue;                       /* (never written) */
		}
		both[1] += (f2fsro_le32(first + 136) - 1) * 4096ull;
		for (int i = 0; i < 2; i++) {
			both[i][132] &= (uint8_t)~1u;
			seal(both[i]);
		}
	}
	mprotect(image, image_size, PROT_READ);
	CHECK(take("nv_normal.bin", MOST, &size) == EBUSY, "a file system that was not closed is refused");
}

/* a file's inode says another size */
static void
resize(const char *name, uint64_t to)
{
	uint32_t length = (uint32_t)strlen(name);

	for (uint64_t b = 0; b < image_size / 4096; b++) {
		uint8_t *inode = image + b * 4096;

		if (f2fsro_le32(inode + 88) == length && memcmp(inode + 92, name, length) == 0) {
			mprotect(image, image_size, PROT_READ | PROT_WRITE);
			memcpy(inode + 16, &to, 8);
			mprotect(image, image_size, PROT_READ);
			return;
		}
	}
	CHECK(false, "no such inode");
}

/* a file that does not end where a block does, into a place that is exactly its size; one that says it is longer than it can be */
static void
odd_sizes(void)
{
	uint8_t *all = out;
	uint64_t size, odd = 524288 - 4000;

	resize("nv_protected.bin", odd);
	out = malloc(odd);
	CHECK(take("nv_protected.bin", odd, &size) == 0 && size == odd && is_file(2, odd), "a file that ends inside a block");
	free(out);
	out = all;
	resize("small.txt", 4000);
	CHECK(take("small.txt", MOST, &size) == EIO, "a file inside its inode, longer than there is room");
	resize("small.txt", 8);
}

/* a byte of both checkpoints' first blocks another one */
static void
damaged(void)
{
	uint8_t *first = image + f2fsro_le32(image + 1024 + 76) * 4096ull + 8;
	uint64_t size;

	for (int again = 0; again < 2; again++) {
		mprotect(image, image_size, PROT_READ | PROT_WRITE);
		first[0] ^= 1;
		first[PACK] ^= 1;
		mprotect(image, image_size, PROT_READ);
		CHECK(take("small.txt", MOST, &size) == (again ? 0 : EIO), "a damaged checkpoint is no checkpoint");
	}
}

static void
bent(void)
{
	uint32_t seed = 0x5400;
	uint64_t size;

	mprotect(image, image_size, PROT_READ | PROT_WRITE);
	for (int round = 0; round < 3000; round++) {
		uint64_t at[3];
		uint8_t was[3];

		for (int k = 0; k < 3; k++) {
			do {
				seed = seed * 1664525u + 1013904223u;
				at[k] = ((uint64_t)(seed >> 4) * 4099) % image_size;
			} while (image[at[k]] == 0);
			was[k] = image[at[k]];
			image[at[k]] = (uint8_t)(seed >> 13);
		}
		reads = 0;
		(void)take(round & 1 ? "long.bin" : "nv_normal.bin", MOST, &size);
		if (reads > 20000) {
			CHECK(false, "no end to it");
			break;
		}
		for (int k = 2; k >= 0; k--) {
			image[at[k]] = was[k];
		}
	}
	mprotect(image, image_size, PROT_READ);
}

int
main(int argc, char **argv)
{
	FILE *f = argc == 2 ? fopen(argv[1], "rb") : NULL;

	if (f == NULL) {
		return 2;
	}
	fseek(f, 0, SEEK_END);
	image_size = (uint64_t)ftell(f);
	rewind(f);
	image = mmap(NULL, image_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	out = malloc(MOST);
	if (image == MAP_FAILED || out == NULL || fread(image, 1, image_size, f) != image_size) {
		return 2;
	}
	fclose(f);
	mprotect(image, image_size, PROT_READ);
	files();
	odd_sizes();
	damaged();
	bent();
	second_table();
	journal();
	not_closed();
	printf("f2fsro_test: %s\n", failed ? "FAILED" : "every kind of file, both node tables, a journal, one not closed, 3000 bent images");
	return failed;
}
