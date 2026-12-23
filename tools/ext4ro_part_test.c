// SPDX-License-Identifier: MIT-0
/*
 * tools/ext4ro_part_test.c: ext4ro_read_part() (drivers/modem/hakios.ext4ro.h), a file of a file system no one mounted read
 * piece by piece, against the same file as it is on this computer. The images are tools/ext4ro-part-test.sh's.
 *
 *   ext4ro_part_test <image> <path in it> <the file> <most reads a whole pass may take>
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "hakios.ext4ro.h"

static unsigned checks, failed, reads;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failed++; printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int
from_image(void *ctx, uint64_t at, void *dst, uint32_t length)
{
	reads++;
	return fseek(ctx, (long)at, SEEK_SET) == 0 && fread(dst, 1, length, ctx) == length ? 0 : EIO;
}

/* len bytes from `at' on, into a block of exactly that size, the same as the file's */
static bool
same(struct ext4ro *fs, const uint8_t *inode, const uint8_t *file, uint64_t at, uint32_t len)
{
	uint8_t *got = malloc(len == 0 ? 1 : len);
	const int e = ext4ro_read_part(fs, inode, at, got, len);
	const bool ok = e == 0 && memcmp(got, file + at, len) == 0;

	free(got);
	return ok;
}

int
main(int argc, char **argv)
{
	FILE *image, *f;
	struct ext4ro fs = { .read = from_image };
	uint8_t inode[256], byte;
	uint8_t *file;
	long size;

	if (argc != 5 || (image = fopen(argv[1], "rb")) == NULL || (f = fopen(argv[3], "rb")) == NULL) {
		return 2;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	rewind(f);
	file = malloc((size_t)size);
	if (fread(file, 1, (size_t)size, f) != (size_t)size) {
		return 2;
	}
	fs.ctx = image;
	CHECK(ext4ro_open(&fs) == 0, "not a file system");
	fs.blk = malloc(fs.block_size);
	fs.blk2 = malloc(fs.block_size);
	CHECK(ext4ro_find(&fs, argv[2], inode) == 0 && ext4ro_size(inode) == (uint64_t)size, "the file or its size");
	for (uint32_t blocks = 1; blocks <= 64; blocks = blocks * 2 + 1) {
		const uint32_t piece = blocks * fs.block_size;

		for (uint64_t at = 0; at < (uint64_t)size; at += piece) {
			const uint64_t left = (uint64_t)size - at;

			CHECK(same(&fs, inode, file, at, left < piece ? (uint32_t)left : piece), "%u bytes at %llu", piece, (unsigned long long)at);
		}
	}
	CHECK(same(&fs, inode, file, fs.block_size, 1) && same(&fs, inode, file, 0, fs.block_size + 7), "a part of a block");
	reads = 0;
	CHECK(same(&fs, inode, file, 0, (uint32_t)size), "the whole file");
	CHECK(reads <= (unsigned)atoi(argv[4]), "%u reads for the whole file: the blocks were not joined", reads);
	CHECK(ext4ro_read_part(&fs, inode, 1, &byte, 1) == EINVAL, "a start inside a block");
	CHECK(ext4ro_read_part(&fs, inode, ((uint64_t)size / fs.block_size + 1) * fs.block_size, &byte, 0) == EINVAL, "a start past the end");
	CHECK(ext4ro_read_part(&fs, inode, (uint64_t)size / fs.block_size * fs.block_size, &byte, (uint32_t)((uint64_t)size % fs.block_size) + 1) == EINVAL,
	    "a byte past the end");
	CHECK(ext4ro_find(&fs, "/dir", inode) == EISDIR && ext4ro_find(&fs, "/dir/none", inode) == ENOENT, "a directory, and what is not there");
	free(file);
	free(fs.blk);
	free(fs.blk2);
	fclose(f);
	fclose(image);
	printf("ext4ro_part_test: %u checks, %u failed; %u reads\n", checks, failed, reads);
	return failed != 0;
}
