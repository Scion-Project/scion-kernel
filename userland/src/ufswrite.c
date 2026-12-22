/* SPDX-License-Identifier: MIT-0 */
/*
 * Process 1 of qemu/lga-ufs-write-test.py: a static arm64 Mach-O with no libc and no dyld, as hello.c. It writes the UFS
 * partition `scion` through its devices the way a file system and its tools would, tries to write everything else, and
 * leaves a pattern in all of `scion` for the computer to find in the disk's image afterwards. Every line it says starts
 * with "ufswrite:"; the script reads them. No phone runs it.
 *
 *   refused     /dev/ufs_userdata, /dev/ufs_super and the whole unit's device opened for writing, and written raw
 *   load        eight processes at once, each its own eighth of /dev/rufs_scion, in writes of 4 KB to 1 MB, one of them
 *               flushing the cache after each write; every one read back
 *   blocks      /dev/ufs_scion opened for writing (the partition tables are read again), its ioctls, writes that begin and
 *               end inside a block, fsync and the cache flush
 *   changed     with ufs_change=1 in the command line: it waits while the script changes the disk's backup table under it;
 *               the next opening for writing must fail, and so must every write after it
 */
#define PID1_NAME "ufswrite"
#include "pid1.h"

/* sys/disk.h: _IOR('d', n, type), _IO('d', 22) */
#define DKIOCGETBLOCKSIZE       0x40046418ul
#define DKIOCGETBLOCKCOUNT      0x40086419ul
#define DKIOCISWRITABLE         0x4004641dul
#define DKIOCGETFEATURES        0x4004644cul
#define DKIOCSYNCHRONIZECACHE   0x20006416ul

#define SMALL       4096
#define BIG         (1u << 20)
#define WRITERS     8

static u8 out_buffer[BIG] __attribute__((aligned(4096))), in_buffer[BIG] __attribute__((aligned(4096)));

/* ---- the parts ---- */

/* what must not be writable: opened for writing, and a block written if it opened; how many let something through */
static int
refused(void)
{
	static const char *const paths[] = {
		"/dev/ufs_userdata", "/dev/rufs_userdata", "/dev/ufs_super", "/dev/rufs_super", "/dev/ufs_metadata", "/dev/rufs_metadata",
		"/dev/ufs_unit0", "/dev/rufs_unit0", "/dev/ufs_spare", "/dev/rufs_spare",
	};
	int bad = 0;

	for (u32 i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		long fd = CALL3(SYS_open, paths[i], O_RDWR, 0), wrote = 0;

		if (fd >= 0) {
			fill(out_buffer, 0, SMALL);
			wrote = CALL4(SYS_pwrite, fd, out_buffer, SMALL, 0);
			CALL3(SYS_close, fd, 0, 0);
		}
		bad += fd >= 0 && wrote > 0;
		begin(paths[i]);
		text(fd < 0 ? " opened for writing: refused " : wrote > 0 ? " WRITTEN " : " opened, and a write refused ");
		number(fd < 0 ? -fd : wrote > 0 ? wrote : -wrote);
		say();
	}
	return bad;
}

/* one writer: its eighth of the raw device's bytes, in writes of changing sizes, each read back; 0, or 1 */
static int
writer(u32 id, u64 bytes)
{
	u64 each = bytes / WRITERS / BIG * BIG, from = id * each, to = id + 1 == WRITERS ? bytes : from + each;
	static const u32 sizes[] = { SMALL, BIG, 16384, 262144, 8192, 65536, 524288, 12288 };
	long fd = CALL3(SYS_open, "/dev/rufs_scion", O_RDWR, 0);
	u32 k = id;

	if (fd < 0) {
		return 1;
	}
	for (u64 at = from; at < to; k++) {
		u32 n = sizes[k % 8] < to - at ? sizes[k % 8] : (u32)(to - at);

		fill(out_buffer, at, n);
		if (CALL4(SYS_pwrite, fd, out_buffer, n, at) != (long)n || CALL4(SYS_pread, fd, in_buffer, n, at) != (long)n ||
		    !right(in_buffer, at, n)) {
			return 1;
		}
		if (id == 0 && CALL3(SYS_ioctl, fd, DKIOCSYNCHRONIZECACHE, 0) != 0) {
			return 1;
		}
		at += n;
	}
	return CALL3(SYS_close, fd, 0, 0) != 0;
}

static int
load(u64 bytes)
{
	int bad = side_by_side(WRITERS, writer, bytes);

	begin("load: ");
	number(WRITERS);
	text(" writers side by side, ");
	number((long)bytes);
	text(" bytes, wrong ");
	number(bad);
	say();
	return bad;
}

/* the block device: its ioctls, and writes that begin and end inside a block; the pattern is as it was afterwards */
static int
blocks(u64 bytes)
{
	static const struct { u64 at; u32 len; } odd[] = { { 1000, 100 }, { 4000, 200 }, { 8191, 2 }, { 12345, 70000 }, { 1048576 - 7, 15 } };
	long fd = CALL3(SYS_open, "/dev/ufs_scion", O_RDWR, 0);
	u32 writable = 0, features = 0;
	int bad = 0;

	if (fd < 0) {
		begin("blocks: not opened, errno ");
		number(-fd);
		say();
		return 1;
	}
	bad += CALL3(SYS_ioctl, fd, DKIOCISWRITABLE, &writable) != 0 || writable != 1;
	bad += CALL3(SYS_ioctl, fd, DKIOCGETFEATURES, &features) != 0 || features != 1;
	for (u32 i = 0; i < sizeof(odd) / sizeof(odd[0]); i++) {
		/* zeros first, so that the pattern's coming back is this device's doing */
		for (u32 k = 0; k < odd[i].len; k++) {
			out_buffer[k] = 0;
		}
		bad += CALL4(SYS_pwrite, fd, out_buffer, odd[i].len, odd[i].at) != (long)odd[i].len;
		bad += CALL3(SYS_fsync, fd, 0, 0) != 0;
		fill(out_buffer, odd[i].at, odd[i].len);
		bad += CALL4(SYS_pwrite, fd, out_buffer, odd[i].len, odd[i].at) != (long)odd[i].len;
	}
	bad += CALL3(SYS_fsync, fd, 0, 0) != 0;
	bad += CALL3(SYS_ioctl, fd, DKIOCSYNCHRONIZECACHE, 0) != 0;
	/* past the end */
	bad += CALL4(SYS_pwrite, fd, out_buffer, SMALL, bytes) > 0;
	bad += CALL3(SYS_close, fd, 0, 0) != 0;
	begin("blocks: wrong ");
	number(bad);
	say();
	return bad;
}

/* all of the partition read back through the raw device */
static int
all_right(u64 bytes)
{
	long fd = CALL3(SYS_open, "/dev/rufs_scion", O_RDONLY, 0);
	int bad = fd < 0;

	for (u64 at = 0; fd >= 0 && at < bytes; at += BIG) {
		u32 n = bytes - at < BIG ? (u32)(bytes - at) : BIG;

		bad += CALL4(SYS_pread, fd, in_buffer, n, at) != (long)n || !right(in_buffer, at, n);
	}
	CALL3(SYS_close, fd, 0, 0);
	return bad;
}

/* the script changes the disk's backup table while this waits: no opening for writing after it, and no write */
static int
changed(void)
{
	long raw = CALL3(SYS_open, "/dev/rufs_scion", O_RDWR, 0), fd, wrote;

	begin("change the tables now");
	say();
	seconds(8);
	fd = CALL3(SYS_open, "/dev/ufs_scion", O_RDWR, 0);
	fill(out_buffer, 0, SMALL);
	wrote = CALL4(SYS_pwrite, raw, out_buffer, SMALL, 0);
	begin("changed: opened for writing ");
	number(fd);
	text(", written through the descriptor open before ");
	number(wrote);
	say();
	return fd >= 0 || wrote >= 0;
}

void
start(void)
{
	u64 count = 0;
	int bad = 0;
	long fd;

	console = (int)CALL3(SYS_open, "/dev/console", O_RDWR, 0);
	begin("started");
	say();
	bad += refused();
	fd = CALL3(SYS_open, "/dev/rufs_scion", O_RDWR, 0);
	if (fd >= 0) {
		u32 size = 0;

		(void)CALL3(SYS_ioctl, fd, DKIOCGETBLOCKSIZE, &size);
		(void)CALL3(SYS_ioctl, fd, DKIOCGETBLOCKCOUNT, &count);
		count *= size;
		CALL3(SYS_close, fd, 0, 0);
	}
	begin("/dev/rufs_scion opened for writing: ");
	number(fd);
	text(", bytes ");
	number((long)count);
	say();
	if (fd >= 0 && count != 0) {
		bad += load(count);
		bad += blocks(count);
		bad += all_right(count);
		if (asked("ufs_change=1")) {
			bad += changed();
		}
	}
	fd = CALL3(SYS_open, "/dev/rufs_scion", O_RDONLY, 0);
	begin("a read of scion: ");
	number(CALL4(SYS_pread, fd, in_buffer, SMALL, 0));
	say();
	show("kern.hakios.ufs_encrypt");
	show("kern.hakios.ufs_guard");
	begin(bad == 0 ? "DONE, nothing wrong" : "DONE, WRONG: ");
	if (bad != 0) {
		number(bad);
	}
	say();
	seconds(100000);
	CALL3(SYS_exit, 0, 0, 0);
	for (;;) {
	}
}
