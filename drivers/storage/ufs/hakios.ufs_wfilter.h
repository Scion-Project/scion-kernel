/*
 * Which writes the storage driver (hakios.ufs.c) lets through to the flash, in plain C with no kernel headers, so that
 * tools/ufs_wfilter_test.c checks it on a computer (tools/ufs-write-filter-test.sh) against a real Galaxy S9 partition
 * table and hostile requests. Nothing in here touches hardware, keeps state or says anything: hakios.ufs.c includes it
 * and asks it, and says the reason itself when a write or a partition is refused.
 *
 *   ufs_wf_check()      every write of ufs_write(): the run's write partition, whole blocks, inside the blocks it takes
 *                       writes in. The decisions of ufs_write() before this header, unchanged (the test compares the two
 *                       over a sweep), with one exception: a block size of 0 is refused here where ufs_write() divided
 *                       by it (a trap in the kernel, not a write).
 *   ufs_wf_bound()      the partition's size that ufs_wf_check() is given: the smaller of what the table said when the
 *                       partition was chosen and what it says now, and nothing at all when its block size has changed.
 *                       The table is the loader's shared page, read again at every write: a table changed after boot
 *                       could move the bound outward (not any more).
 *   ufs_wf_select()     whether a partition of the table may be the run's write partition (ufs_write=1). The checks of
 *                       before, unchanged, plus one: its blocks may not overlap a protected partition of the same unit
 *                       (EFS, RADIO, BOOT ... ufs_wf_protected()), and its end may not wrap.
 *   ufs_wf_protected()  a name the storage driver never writes (the lists hakios.ufs.c had, moved here unchanged).
 *
 * strncasecmp() is the includer's to declare (the kernel's libkern; <strings.h> on a computer).
 */
#ifndef _HAKIOS_UFS_WFILTER_H_
#define _HAKIOS_UFS_WFILTER_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum ufs_wf {
	UFS_WF_OK = 0,
	UFS_WF_NO_PART,         /* not ready, nothing takes writes, or another partition: EROFS, counted as refused */
	UFS_WF_NOT_WHOLE,       /* zero length or not whole blocks: EINVAL, not counted (nothing is read before a write) */
	UFS_WF_OUTSIDE,         /* before the first block it takes writes in, or past its end: EROFS, counted */
};

/*
 * A write of bytes [offset, offset + len) to partition part. write_part: the run's write partition (-1: none); nbs: its
 * block size; part_bytes: its size in bytes (ufs_wf_bound()); write_first: its first block a write may reach.
 */
static inline enum ufs_wf
ufs_wf_check(bool ready, int write_part, uint32_t part, uint64_t nbs, uint64_t part_bytes, uint64_t write_first,
    uint64_t offset, uint64_t len)
{
	if (!ready || write_part < 0 || part != (uint32_t)write_part) {
		return UFS_WF_NO_PART;
	}
	if (nbs == 0) {
		return UFS_WF_OUTSIDE;  /* (a table whose block size is 0: before this header, a division by zero) */
	}
	if (len == 0 || offset % nbs != 0 || len % nbs != 0) {
		return UFS_WF_NOT_WHOLE;
	}
	if (offset / nbs < write_first || offset > part_bytes || len > part_bytes - offset) {
		return UFS_WF_OUTSIDE;
	}
	return UFS_WF_OK;
}

/* blocks * block_size, or 0 (nothing writable) when that does not fit 64 bits */
static inline uint64_t
ufs_wf_bytes(uint64_t blocks, uint64_t block_size)
{
	if (block_size != 0 && blocks > UINT64_MAX / block_size) {
		return 0;
	}
	return blocks * block_size;
}

/*
 * The write partition's size for ufs_wf_check(): the table as it was when the partition was chosen (boot_*) and as it
 * is now (now_*). Never larger than either; 0 when the block size is not the one it was chosen with.
 */
static inline uint64_t
ufs_wf_bound(uint64_t boot_blocks, uint32_t boot_bs, uint64_t now_blocks, uint32_t now_bs)
{
	uint64_t a, b;

	if (now_bs != boot_bs) {
		return 0;
	}
	a = ufs_wf_bytes(boot_blocks, boot_bs);
	b = ufs_wf_bytes(now_blocks, now_bs);
	return a < b ? a : b;
}

/*
 * Never written, whatever is asked. The Galaxy S9's: EFS (the IMEI and the radio's calibration: losing it is
 * permanent), SEC_EFS, BOOT, RECOVERY, PARAM -- and with them, as a precaution, the other partitions of a Samsung
 * phone's boot chain and device-unique data. The POCO's: its modem file systems, persist and the boot chain's images.
 * Compared without case; a slot suffix (_a, _b) does not make a name another. Any name with "efs" in it is refused
 * too. (hakios.ufs.c's ufs_never_written and ufs_nufs_protected, moved here.)
 */
static const char *const ufs_never_written[] = {
	"EFS", "SEC_EFS", "CPEFS", "BOOT", "RECOVERY", "PARAM", "UP_PARAM", "BOTA0", "BOTA1", "RADIO", "CP_DEBUG",
	"PERSISTENT", "STEADY", "KEYSTORAGE", "KEYREFUGE", "DNT", "NAD_REFER", "DQMDBG", "VBMETA", "DTBO", "DTB",
	"modemst1", "modemst2", "fsg", "fsc", "persist", "modem", "xbl", "xbl_config", "abl", "aop", "tz", "hyp",
	"devcfg", "keymaster", "cmnlib", "cmnlib64", "qupfw", "uefisecapp", "imagefv", "shrm", "cpucp", "vendor_boot",
	"init_boot", "vbmeta_system", "frp", "devinfo", "secdata", "logdump",
};

/* The partitions that are never written, whatever is asked (and ufs_never_written's besides) */
static const char *const ufs_nufs_protected[] = {
	"EFS", "SEC_EFS", "CPEFS", "RADIO", "CP_DEBUG", "PERSISTENT", "KEYSTORAGE", "PARAM", "UP_PARAM", "STEADY",
	"BOTA0", "BOTA1", "BOTA2", "DTB", "DTBO", "BOOT", "RECOVERY", "NAD_REFER", "OMR", "HIDDEN",
};

static inline bool
ufs_name_is(const char *name, const char *ref)
{
	size_t n = strlen(ref);

	if (strncasecmp(name, ref, n) != 0) {
		return false;
	}
	return name[n] == 0 || (name[n] == '_' && (name[n + 1] == 'a' || name[n + 1] == 'b') && name[n + 2] == 0);
}

/* "efs" anywhere in the name, without case */
static inline bool
ufs_wf_has_efs(const char *name)
{
	for (const char *c = name; *c != 0; c++) {
		if (strncasecmp(c, "efs", 3) == 0) {
			return true;
		}
	}
	return false;
}

/* a partition no write may ever reach: either list, or "efs" in its name */
static inline bool
ufs_wf_protected(const char *name)
{
	for (size_t i = 0; i < sizeof(ufs_nufs_protected) / sizeof(ufs_nufs_protected[0]); i++) {
		if (ufs_name_is(name, ufs_nufs_protected[i])) {
			return true;
		}
	}
	for (size_t i = 0; i < sizeof(ufs_never_written) / sizeof(ufs_never_written[0]); i++) {
		if (ufs_name_is(name, ufs_never_written[i])) {
			return true;
		}
	}
	return ufs_wf_has_efs(name);
}

/* One partition of the table, as ufs_wf_select() needs it (struct loader_block_part's fields) */
struct ufs_wf_part {
	const char *name;       /* NUL-terminated within its 36 bytes */
	uint32_t block_size;
	uint64_t blocks;
	uint64_t start_lba;
	uint16_t unit;
	uint8_t flags;          /* 1: a whole logical unit (BLOCK_PART_UNIT) */
};

#define UFS_WF_WRITE_FIRST   2042368ULL      /* darwin's first block a write may reach (UFS_WRITE_FIRST) */
#define UFS_WF_DARWIN_MIN    5242875ULL      /* UFS_DARWIN_MIN */
#define UFS_WF_DATA_PART     "USERDATA"      /* UFS_DATA_PART */
#define UFS_WF_DATA_MIN      262144ULL       /* UFS_DATA_PART_MIN */

/*
 * May partition i of the table (n partitions, p) be the run's write partition? offered: the loader's
 * write_part_plus_one; offered_first: the loader's write_first. Returns NULL when it may, else why not (a sentence,
 * the same words hakios.ufs.c said); *skip is set when the partition is not a candidate at all (neither darwin nor
 * USERDATA: nothing is said of it).
 */
static inline const char *
ufs_wf_select(const struct ufs_wf_part *p, uint32_t n, uint32_t i, uint32_t offered, uint64_t offered_first, bool *skip)
{
	const struct ufs_wf_part *c = &p[i];
	bool darwin = strncmp(c->name, "darwin", 7) == 0;

	*skip = false;
	if (!darwin && strncmp(c->name, UFS_WF_DATA_PART, sizeof(UFS_WF_DATA_PART)) != 0) {
		*skip = true;
		return "not a partition that takes writes";
	}
	if (i != offered - 1) {
		return "the loader offers another partition";
	}
	if (offered_first != (darwin ? UFS_WF_WRITE_FIRST : 0)) {
		return "the loader would write it from another block";
	}
	if (c->flags & 1u) {
		return "it is a whole logical unit, not the partition";
	}
	if (c->unit != 0) {
		return "it is not on the first logical unit";
	}
	if (c->blocks < (darwin ? UFS_WF_DARWIN_MIN : UFS_WF_DATA_MIN)) {
		return darwin ? "it is smaller than the layout's 20 GiB" : "it is smaller than 1 GiB";
	}
	if (c->block_size != 4096) {
		return "its blocks are not 4096 bytes";
	}
	/* (new, 9 Dec 2026) its blocks on the unit: no wrap, and no protected partition of the same unit among them */
	if (c->start_lba + c->blocks < c->start_lba) {
		return "its end is past the last block a unit can have";
	}
	for (uint32_t j = 0; j < n; j++) {
		const struct ufs_wf_part *o = &p[j];

		if (j == i || (o->flags & 1u) || o->unit != c->unit || o->blocks == 0 || !ufs_wf_protected(o->name)) {
			continue;
		}
		if (o->start_lba + o->blocks < o->start_lba || o->block_size != c->block_size ||
		    (o->start_lba < c->start_lba + c->blocks && c->start_lba < o->start_lba + o->blocks)) {
			return "its blocks overlap a protected partition";
		}
	}
	return NULL;
}

#endif /* _HAKIOS_UFS_WFILTER_H_ */
