// SPDX-License-Identifier: MIT-0
/*
 * Files of the phone's own /vendor, on a phone whose Android keeps it as a logical partition inside "super" (the Pixel 10;
 * hakios.ext4.c is for one that has a partition of its own, the Galaxy S9). Three readers, one on the other: super's bytes
 * through the kernel's own UFS driver (hakios_ufs_read_partition(), which only reads), the logical partition's place in it
 * (hakios.lpro.h, tools/android-super-test.sh), and one file of its ext4 file system (hakios.ext4ro.h). Nothing is written.
 *
 * Which half: Android has two of everything (_a, _b) and its loader says which one it runs from; the caller passes that on.
 * The tables of that half say where its vendor lies. An Android update whose merge is not over yet keeps part of the new
 * vendor elsewhere (a snapshot), which this does not follow: the old bytes, or a file system that does not add up, are what
 * is found then. Such a phone has to have finished its update (one boot of Android, some minutes) first.
 *
 *   vendor: vendor_a: 1 piece(s), 812 MB
 *   vendor: /firmware/fw_bcmdhd.bin_4383_a3: 1268401 bytes in 41 ms
 *
 * Compiled only; the parts below it are tested on a computer. Not run on a phone.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <libkern/crypto/sha2.h>
#include <libkern/libkern.h>
#include <sys/errno.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/systm.h>
#include "hakios.ext4ro.h"
#include "hakios.lpro.h"
#include "hakios.vendor_file.h"

#define BLOCK_MOST      (64u << 10)     /* of an ext4 file system */
#define SCRATCH         (LPRO_METADATA_MOST + 2 * BLOCK_MOST)

struct hakios_vendor {
	struct lpro super;
	struct lpro_partition where;
	struct ext4ro fs;
	uint8_t *scratch;                       /* SCRATCH bytes: super's tables, then two blocks of the file system */
};

static int
read_super(__unused void *ctx, uint64_t at, void *dst, uint32_t length)
{
	return hakios_ufs_read_partition("super", at, dst, length, NULL);
}

static void
sum_of(const void *data, size_t length, uint8_t sum[32])
{
	SHA256_CTX c;

	SHA256_Init(&c);
	SHA256_Update(&c, data, length);
	SHA256_Final(sum, &c);
}

static int
read_vendor(void *ctx, uint64_t at, void *dst, uint32_t length)
{
	const struct hakios_vendor *v = ctx;

	return lpro_read(&v->super, &v->where, at, dst, length);
}

static int
open_half(struct hakios_vendor *v, uint64_t size, char slot)
{
	const char name[] = { 'v', 'e', 'n', 'd', 'o', 'r', '_', slot, 0 };
	int error = lpro_find(&v->super, size, slot == 'a' ? 0 : 1, name, &v->where);

	if (error != 0) {
		say("vendor: %s: %s (%d)\n", name, error == ENOENT ? "not in the tables of its half" : "super's tables cannot be read", error);
		return error;
	}
	error = ext4ro_open(&v->fs);
	say("vendor: %s: %u piece(s), %llu MB%s\n", name, v->where.extents, v->where.bytes >> 20,
	    error == 0 ? "" : ", not a file system this reads");
	return error;
}

int
hakios_vendor_open(char slot, struct hakios_vendor **vendor)
{
	struct hakios_vendor *v;
	uint64_t size = 0;
	int error = hakios_ufs_read_partition("super", 0, NULL, 0, &size);

	if (error != 0) {
		return error;
	}
	v = kalloc_type(struct hakios_vendor, Z_WAITOK | Z_ZERO | Z_NOFAIL);
	v->scratch = kalloc_data(SCRATCH, Z_WAITOK);
	if (v->scratch == NULL) {
		kfree_type(struct hakios_vendor, v);
		return ENOMEM;
	}
	v->super = (struct lpro){ .read = read_super, .sha256 = sum_of, .scratch = v->scratch };
	v->fs.read = read_vendor;
	v->fs.ctx = v;
	v->fs.blk = v->scratch + LPRO_METADATA_MOST;
	v->fs.blk2 = v->fs.blk + BLOCK_MOST;
	error = open_half(v, size, slot == 0 ? 'a' : slot);
	if (error != 0 && slot == 0) {
		error = open_half(v, size, 'b');
	}
	if (error != 0) {
		hakios_vendor_close(v);
		return error;
	}
	*vendor = v;
	return 0;
}

int
hakios_vendor_file(struct hakios_vendor *v, const char *path, uint64_t most, const uint8_t **data, uint64_t *size)
{
	uint64_t length = 0, begun, over, ns;
	uint8_t *file = NULL;
	int error;

	clock_get_uptime(&begun);
	/* asked with no room first: its size (ENOSPC), or that it is not there */
	error = ext4ro_read_file(&v->fs, path, NULL, 0, &length);
	if (error == 0) {
		error = ENODATA;                        /* an empty file is of no use to anybody here */
	} else if (error == ENOSPC && length > most) {
		error = EFBIG;
	} else if (error == ENOSPC) {
		file = kalloc_data((vm_size_t)length, Z_WAITOK);
		error = file == NULL ? ENOMEM : ext4ro_read_file(&v->fs, path, file, length, size);
		if (error == 0 && *size != length) {
			error = EIO;
		}
		if (error != 0 && file != NULL) {
			kfree_data(file, (vm_size_t)length);
		}
	}
	clock_get_uptime(&over);
	absolutetime_to_nanoseconds(over - begun, &ns);
	if (error != 0) {
		say("vendor: %s: %s (%d; %llu bytes)\n", path, error == ENOENT ? "not there" : "not read", error, length);
		return error;
	}
	say("vendor: %s: %llu bytes in %llu ms\n", path, length, ns / NSEC_PER_MSEC);
	*data = file;
	return 0;
}

int
hakios_vendor_part(struct hakios_vendor *v, const char *path, uint64_t at, void *dst, uint32_t length, uint64_t *size)
{
	uint8_t inode[256];
	int error = ext4ro_find(&v->fs, path, inode);

	if (error == 0) {
		*size = ext4ro_size(inode);
		error = length == 0 ? 0 : ext4ro_read_part(&v->fs, inode, at, dst, length);
	}
	return error;
}

void
hakios_vendor_close(struct hakios_vendor *v)
{
	kfree_data(v->scratch, SCRATCH);
	kfree_type(struct hakios_vendor, v);
}
