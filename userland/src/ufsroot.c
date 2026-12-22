/* SPDX-License-Identifier: MIT-0 */
/*
 * Process 1 of qemu/lga-ufs-root-test.py: a static arm64 Mach-O with no libc and no dyld. The script starts the kernel
 * several times over one disk; this is process 1 each time, first off a RAM disk, then off the UFS partition itself, and
 * the kernel's arguments say which part it is. Every line it says starts with "ufsroot:". No phone runs it.
 *
 *   ufsroot_fill=1    the root is a RAM disk: the partition's empty HFS Plus volume mounted at /mnt, made a root (/dev,
 *                     /sbin/launchd: this program), and unmounted
 *   otherwise         the root is the partition (rd=ufsroot0). First every file the starts before this one left has to be
 *                     there, byte for byte: ufsroot_have=N says how many of them wrote. Then
 *     ufsroot_uw=1      the root came read only: a file cannot be made; then `mount -uw /` as iOS's mount_hfs does it in
 *                       mount-phase-1: the partition's block device opened (EBUSY: it is mounted), then the update by its path
 *     ufsroot_ro=1      the root has to stay read only: neither a file nor `mount -uw /` may work
 *     (writing)         eight processes at once make, rename and delete files of one byte to 300 KB, all flushed to the disk
 *     ufsroot_restart=1 the machine restarted by reboot(2) at the end, the root unmounted on the way; without it the script
 *                       ends the machine as it stands
 */
#define PID1_NAME "ufsroot"
#include "pid1.h"

#define F_FULLFSYNC     51
#define MNT_RDONLY      0x00000001
#define MNT_UPDATE      0x00010000
#define MNT_JOURNALED   0x00800000
#define EBUSY           16
#define EROFS           30
#define ROOT_DEVICE     "/dev/ufs_ios_root"
#define WRITERS         8
#define FILES           24              /* each writer makes this many; every fourth is deleted again */
#define BIGGEST         300000
#define STATFS_SIZE     2168            /* struct statfs64: f_flags at 64, f_fstypename at 72 */

/* struct hfs_mount_args as user space passes it (bsd/hfs/hfs_mount.h) */
struct hfs_args {
	const char *from;
	u32 uid, gid;
	unsigned short mask, pad;
	u32 encoding;
	int zone[2];
	int flags, journal_buffer, journal_flags, no_journal;
};

static u8 out_buffer[BIGGEST], in_buffer[BIGGEST + 1];

static long
hfs(const char *from, const char *at, u32 flags)
{
	struct hfs_args a = { .from = from };

	return CALL4(SYS_mount, "hfs", at, flags, &a);
}

/* ---- one start's files: /made/RUN/WRITER/FILE, their sizes and contents worked out from those three ---- */

static u32
size_of(u32 run, u32 id, u32 file)
{
	static const u32 sizes[] = { 1, 4096, 70001, 511, BIGGEST, 8192, 12345, 65536 };

	return sizes[(run + id + file) % 8];
}

static u64
seed_of(u32 run, u32 id, u32 file)
{
	return ((u64)run << 40) + ((u64)id << 32) + ((u64)file << 20);
}

/* the path of a file, or of its directory (file < 0), or of the start's (id < 0 too); `last` ends the name */
static const char *
path_of(char *to, u32 run, int id, int file, const char *last)
{
	const char *base = "/made/";
	u32 n = 0;

	while (*base != 0) {
		to[n++] = *base++;
	}
	to[n++] = (char)('0' + run);
	if (id >= 0) {
		to[n++] = '/';
		to[n++] = (char)('0' + id);
	}
	if (file >= 0) {
		to[n++] = '/';
		to[n++] = (char)('0' + file / 10);
		to[n++] = (char)('0' + file % 10);
	}
	while (*last != 0) {
		to[n++] = *last++;
	}
	to[n] = 0;
	return to;
}

/* one writer: each file written under another name, flushed, renamed, and every fourth deleted; 0, or 1 */
static int
writer(u32 id, u64 run)
{
	char as[32], to[32];

	if (CALL3(SYS_mkdir, path_of(to, (u32)run, (int)id, -1, ""), 0755, 0) != 0) {
		return 1;
	}
	for (int file = 0; file < FILES; file++) {
		u32 size = size_of((u32)run, id, (u32)file);
		long fd = CALL3(SYS_open, path_of(as, (u32)run, (int)id, file, ".new"), O_RDWR | O_CREAT | O_TRUNC, 0644);

		fill(out_buffer, seed_of((u32)run, id, (u32)file), size);
		if (fd < 0 || CALL3(SYS_write, fd, out_buffer, size) != (long)size || CALL3(SYS_fsync, fd, 0, 0) != 0 ||
		    CALL3(SYS_close, fd, 0, 0) != 0) {
			return 1;
		}
		if (CALL3(SYS_rename, as, path_of(to, (u32)run, (int)id, file, ""), 0) != 0 ||
		    (file % 4 == 3 && CALL3(SYS_unlink, to, 0, 0) != 0)) {
			return 1;
		}
	}
	return 0;
}

/* one start's files looked at: how many are not what they should be */
static int
wrong_files(u32 run)
{
	char path[32];
	int bad = 0;

	for (int id = 0; id < WRITERS; id++) {
		for (int file = 0; file < FILES; file++) {
			u32 size = size_of(run, (u32)id, (u32)file);
			long fd = CALL3(SYS_open, path_of(path, run, id, file, ""), O_RDONLY, 0);

			if (file % 4 == 3) {
				bad += fd >= 0;
			} else {
				bad += fd < 0 || CALL3(SYS_read, fd, in_buffer, sizeof(in_buffer)) != (long)size ||
				    !right(in_buffer, seed_of(run, (u32)id, (u32)file), size);
			}
			if (fd >= 0) {
				CALL3(SYS_close, fd, 0, 0);
			}
		}
	}
	begin("the files of start ");
	number(run);
	text(": wrong ");
	number(bad);
	say();
	return bad;
}

static int
write_files(u32 run)
{
	char path[32];
	long fd;
	int bad;

	(void)CALL3(SYS_mkdir, "/made", 0755, 0);
	bad = CALL3(SYS_mkdir, path_of(path, run, -1, -1, ""), 0755, 0) != 0;
	bad += side_by_side(WRITERS, writer, run);
	/* the drive's own cache and the journal too: what follows may be the end of the machine */
	fd = CALL3(SYS_open, path_of(path, run, -1, -1, "/done"), O_RDWR | O_CREAT, 0644);
	bad += fd < 0 || CALL3(SYS_fcntl, fd, F_FULLFSYNC, 0) != 0;
	CALL3(SYS_close, fd, 0, 0);
	begin("start ");
	number(run);
	text(" wrote its files, wrong ");
	number(bad);
	say();
	return bad;
}

/* ---- the root ---- */

static u32
root_flags(void)
{
	static u8 about[STATFS_SIZE];
	u32 flags = 0;

	if (CALL3(SYS_statfs64, "/", about, 0) != 0) {
		return MNT_RDONLY;
	}
	for (int i = 3; i >= 0; i--) {
		flags = flags << 8 | about[64 + i];
	}
	begin("the root: ");
	text((const char *)about + 72);
	text(flags & MNT_RDONLY ? ", read only" : ", read-write");
	text(flags & MNT_JOURNALED ? ", journaled" : ", no journal");
	say();
	return flags;
}

/* a file made in the root: 0, or minus errno */
static long
make_one(void)
{
	long fd = CALL3(SYS_open, "/made-one", O_RDWR | O_CREAT, 0644);

	if (fd < 0) {
		return fd;
	}
	CALL3(SYS_close, fd, 0, 0);
	return CALL3(SYS_unlink, "/made-one", 0, 0);
}

/* the root before anything is written to it; how many things were wrong */
static int
check_root(int stays_ro)
{
	int ro = asked("ufsroot_uw=1") || stays_ro, bad = 0;
	long made, device, update;

	bad += ((root_flags() & MNT_RDONLY) != 0) != ro;
	made = make_one();
	begin("a file made in it: ");
	number(made);
	say();
	bad += made != (ro ? -EROFS : 0);
	if (ro) {
		/* XNU opens no block device that is mounted; mount_hfs says "GetMasterBlock: Error 16" and goes on */
		device = CALL3(SYS_open, ROOT_DEVICE, O_RDONLY, 0);
		begin(ROOT_DEVICE " opened: ");
		number(device);
		say();
		bad += device != -EBUSY;
		update = hfs(ROOT_DEVICE, "/", MNT_UPDATE);
		begin("mount -uw " ROOT_DEVICE " /: ");
		number(update);
		say();
		made = make_one();
		begin("a file made in it after that: ");
		number(made);
		say();
		bad += stays_ro ? update != -EROFS || made != -EROFS : update != 0 || made != 0;
		bad += ((root_flags() & MNT_RDONLY) != 0) != stays_ro;
	}
	return bad;
}

/* the partition's empty volume made a root; how many things were wrong */
static int
fill_root(void)
{
	static u8 program[1 << 20];
	long from = CALL3(SYS_open, "/sbin/launchd", O_RDONLY, 0), size = CALL3(SYS_read, from, program, sizeof(program)), to, error;
	int bad = size <= 0 || size == sizeof(program);

	error = hfs(ROOT_DEVICE, "/mnt", 0);
	begin(ROOT_DEVICE " mounted at /mnt: ");
	number(error);
	say();
	if (error != 0) {
		return bad + 1;
	}
	bad += CALL3(SYS_mkdir, "/mnt/dev", 0755, 0) != 0;
	bad += CALL3(SYS_mkdir, "/mnt/sbin", 0755, 0) != 0;
	to = CALL3(SYS_open, "/mnt/sbin/launchd", O_RDWR | O_CREAT, 0755);
	bad += to < 0 || CALL3(SYS_write, to, program, size) != size || CALL3(SYS_close, to, 0, 0) != 0;
	error = CALL3(SYS_unmount, "/mnt", 0, 0);
	begin("/mnt unmounted: ");
	number(error);
	say();
	return bad + (error != 0);
}

static u32
have(void)
{
	char word[] = "ufsroot_have=0";

	for (char c = '9'; c > '0'; c--) {
		word[sizeof(word) - 2] = c;
		if (asked(word)) {
			return (u32)(c - '0');
		}
	}
	return 0;
}

void
start(void)
{
	int bad = 0;

	console = (int)CALL3(SYS_open, "/dev/console", O_RDWR, 0);
	begin("started");
	say();
	if (asked("ufsroot_fill=1")) {
		bad += fill_root();
	} else {
		int stays_ro = asked("ufsroot_ro=1");
		u32 before = have();

		for (u32 run = 1; run <= before; run++) {
			bad += wrong_files(run);
		}
		bad += check_root(stays_ro);
		if (!stays_ro) {
			bad += write_files(before + 1);
			bad += wrong_files(before + 1);
		}
	}
	show("kern.hakios.ufs_guard");
	begin(bad == 0 ? "DONE, nothing wrong" : "DONE, WRONG: ");
	if (bad != 0) {
		number(bad);
	}
	say();
	if (asked("ufsroot_restart=1")) {
		long error = CALL3(SYS_reboot, 0, 0, 0);

		begin("reboot: ");
		number(error);
		say();
	}
	seconds(100000);
	CALL3(SYS_exit, 0, 0, 0);
	for (;;) {
	}
}
