// SPDX-License-Identifier: MIT-0
/*
 * drivers/modem/hakios.ext4ro.h over images mke2fs made of the folder tools/modem/ext4ro-test.sh fills: usage
 * ext4ro_test IMAGE FOLDER. Files whole and in parts, by their names and through symbolic links, each compared with the
 * folder's own; and the image with bytes bent: any answer will do, inside the memory given (the sanitizers), with an end.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "hakios.ext4ro.h"

static uint8_t *image;
static uint64_t image_size;
static unsigned reads;
static int failed;

#define CHECK(c, ...) do { \
	if (!(c)) { \
		printf("ext4ro_test: %d: ", __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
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

static uint8_t *
load(const char *path, uint64_t *size)
{
	FILE *f = fopen(path, "rb");
	uint8_t *p;

	if (f == NULL) {
		perror(path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	*size = (uint64_t)ftell(f);
	rewind(f);
	p = malloc(*size + 1);
	if (p == NULL || fread(p, 1, *size, f) != *size) {
		exit(2);
	}
	fclose(f);
	return p;
}

/* the file at `path` of the image is the folder's, whole and in parts */
static void
same(struct ext4ro *fs, const char *folder, const char *path, const char *as)
{
	char name[600];
	uint8_t inode[256], *want, *out;
	uint64_t want_size, size;
	uint32_t seed = 7;
	int e;

	snprintf(name, sizeof(name), "%s/%s", folder, as);
	want = load(name, &want_size);
	out = malloc(want_size == 0 ? 1 : want_size);           /* exactly that */
	e = ext4ro_read_file(fs, path, out, want_size, &size);
	CHECK(e == 0 && size == want_size && memcmp(out, want, size) == 0, "%s: error %d, %llu bytes", path, e, (unsigned long long)size);
	CHECK(want_size == 0 || ext4ro_read_file(fs, path, out, want_size - 1, &size) == ENOSPC, "%s: a file larger than its place", path);
	CHECK(ext4ro_find(fs, path, inode) == 0 && ext4ro_size(inode) == want_size, "%s found", path);
	for (int i = 0; i < 200 && want_size != 0; i++) {
		uint64_t at, n;
		uint8_t *part;

		seed = seed * 1664525u + 1013904223u;
		at = (seed >> 3) % (want_size + 1);
		seed = seed * 1664525u + 1013904223u;
		n = (seed >> 3) % (want_size - at + 1);
		part = malloc(n + 1);
		CHECK((e = ext4ro_read_at(fs, inode, at, part, n)) == 0 && memcmp(part, want + at, n) == 0, "%s: %llu bytes from %llu: error %d", path,
		    (unsigned long long)n, (unsigned long long)at, e);
		free(part);
	}
	CHECK(ext4ro_read_at(fs, inode, want_size, out, 1) == EINVAL && ext4ro_read_at(fs, inode, ~0ull, out, 2) == EINVAL, "%s: past its end", path);
	free(want);
	free(out);
}

int
main(int argc, char **argv)
{
	struct ext4ro fs = { .read = rd };
	uint8_t inode[256];
	uint64_t size;
	uint32_t seed = 0x5400;

	if (argc != 3) {
		return 2;
	}
	image = load(argv[1], &image_size);
	CHECK(ext4ro_open(&fs) == 0, "opened");
	fs.blk = malloc(fs.block_size);
	fs.blk2 = malloc(fs.block_size);
	same(&fs, argv[2], "/one/small", "one/small");
	same(&fs, argv[2], "/one/large", "one/large");
	same(&fs, argv[2], "/one/holes", "one/holes");
	same(&fs, argv[2], "/one/empty", "one/empty");
	same(&fs, argv[2], "/two/default/small", "one/small");          /* default -> ../one */
	same(&fs, argv[2], "/two/file", "one/large");                   /* -> /one/large */
	same(&fs, argv[2], "/two/far", "one/small");                    /* a target too long for the inode */
	CHECK(ext4ro_find(&fs, "/two/round", inode) == ELOOP, "a link to itself");
	CHECK(ext4ro_find(&fs, "/two/longest", inode) == ENAMETOOLONG, "a target longer than there is room for");
	CHECK(ext4ro_find(&fs, "/two/none", inode) == ENOENT && ext4ro_find(&fs, "/one/none", inode) == ENOENT, "nothing there");
	CHECK(ext4ro_find(&fs, "/one", inode) == EISDIR && ext4ro_find(&fs, "/one/small/x", inode) == ENOTDIR, "a folder, and a file as one");
	reads = 0;
	CHECK(ext4ro_find(&fs, "/one/large", inode) == 0, "found");
	for (int round = 0; round < 3000; round++) {
		uint64_t at[3];
		uint8_t was[3];
		static uint8_t out[5u << 20];

		for (int k = 0; k < 3; k++) {
			do {
				seed = seed * 1664525u + 1013904223u;
				at[k] = (seed >> 4) % (image_size / 8);         /* (where the tables are) */
			} while (image[at[k]] == 0);
			was[k] = image[at[k]];
			image[at[k]] = (uint8_t)(seed >> 13);
		}
		reads = 0;
		if (ext4ro_open(&fs) == 0 && fs.block_size <= 4096) {
			struct ext4ro bent = fs;

			bent.blk = malloc(bent.block_size);
			bent.blk2 = malloc(bent.block_size);
			(void)ext4ro_read_file(&bent, round & 1 ? "/two/file" : "/two/far", out, sizeof(out), &size);
			free(bent.blk);
			free(bent.blk2);
		}
		CHECK(reads < 100000, "no end to it");
		for (int k = 2; k >= 0; k--) {
			image[at[k]] = was[k];
		}
	}
	CHECK(ext4ro_open(&fs) == 0 && ext4ro_find(&fs, "/one/small", inode) == 0 && ext4ro_size(inode) == 5001, "as it was");
	if (!failed) {
		printf("ext4ro_test: files, parts, links, 3000 bent images: right\n");
	}
	return failed;
}
