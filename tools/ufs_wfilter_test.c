/* SPDX-License-Identifier: MIT-0 */
/*
 * The storage driver's write filter (drivers/storage/ufs/guard/hakios.ufs_wfilter.h, what hakios.ufs.c's ufs_write() and its
 * choice of the write partition ask) on a computer: a Galaxy S9's partition table as the loader gives it (a 64 GB
 * SM-G960F, LUN 0, blocks of 4096: names and block ranges only), hostile writes and hostile tables, and the old
 * decision (ufs_write() and the selection loop as they were before the header, copied below) compared with the new one
 * over a sweep. Built by tools/ufs-write-filter-test.sh under the address and undefined-behaviour sanitizers.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../drivers/storage/ufs/guard/hakios.ufs_wfilter.h"

static int fails, checks;

#define OK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the decisions as hakios.ufs.c made them before hakios.ufs_wfilter.h (ufs_write(), the selection loop) ---- */

static enum ufs_wf
old_check(bool ready, int write_part, uint32_t part, uint64_t nbs, uint64_t part_bytes, uint64_t write_first,
    uint64_t offset, uint64_t len)
{
	if (!ready || write_part < 0 || part != (uint32_t)write_part) {
		return UFS_WF_NO_PART;
	}
	/* (nbs: ufs_page->part[part].block_size; 0 would divide by zero below: never asked of this copy) */
	if (len == 0 || offset % nbs != 0 || len % nbs != 0) {
		return UFS_WF_NOT_WHOLE;
	}
	if (offset / nbs < write_first || offset > part_bytes || len > part_bytes - offset) {
		return UFS_WF_OUTSIDE;
	}
	return UFS_WF_OK;
}

static const char *
old_select(const struct ufs_wf_part *p, uint32_t i, uint32_t offered, uint64_t offered_first, bool *skip)
{
	const char *name = p[i].name;
	bool darwin = strncmp(name, "darwin", 7) == 0;

	*skip = false;
	if (!darwin && strncmp(name, "USERDATA", sizeof("USERDATA")) != 0) {
		*skip = true;
		return "not a partition that takes writes";
	}
	if (i != offered - 1) {
		return "the loader offers another partition";
	} else if (offered_first != (darwin ? 2042368ULL : 0)) {
		return "the loader would write it from another block";
	} else if (p[i].flags & 1u) {
		return "it is a whole logical unit, not the partition";
	} else if (p[i].unit != 0) {
		return "it is not on the first logical unit";
	} else if (p[i].blocks < (darwin ? 5242875ULL : 262144ULL)) {
		return darwin ? "it is smaller than the layout's 20 GiB" : "it is smaller than 1 GiB";
	} else if (p[i].block_size != 4096) {
		return "its blocks are not 4096 bytes";
	}
	return NULL;
}

/* ---- a Galaxy S9 (SM-G960F, 64 GB) as its loader lists LUN 0: name, first block, last block (blocks of 4096) ---- */

static const struct { const char *name; uint64_t first, last; } s9_lun0[] = {
	{ "BOTA0", 1024, 2047 }, { "BOTA1", 2048, 4095 }, { "EFS", 4096, 9215 }, { "PARAM", 9216, 11263 },
	{ "UP_PARAM", 11264, 13311 }, { "KEYSTORAGE", 13312, 13313 }, { "BOTA2", 13314, 15361 }, { "DTB", 15362, 17409 },
	{ "DTBO", 17410, 19457 }, { "BOOT", 19458, 33537 }, { "RECOVERY", 33538, 50175 }, { "RADIO", 50176, 62975 },
	{ "NAD_REFER", 62976, 63231 }, { "PERSISTENT", 63232, 63359 }, { "MISC", 63360, 63615 },
	{ "STEADY", 63616, 64639 }, { "DQMDBG", 64640, 68735 }, { "SYSTEM", 68736, 1604735 },
	{ "VENDOR", 1604736, 1815679 }, { "ODM", 1815680, 1971839 }, { "CACHE", 1971840, 1984127 },
	{ "HIDDEN", 1984128, 1986687 }, { "OMR", 1986688, 1999487 }, { "CP_DEBUG", 1999488, 2000767 },
	{ "USERDATA", 2000768, 15615994 },
};
#define S9_PARTS ((uint32_t)(sizeof(s9_lun0) / sizeof(s9_lun0[0])))

static struct ufs_wf_part tbl[64];
static uint32_t ntbl;

static void
load_s9(void)
{
	ntbl = S9_PARTS;
	for (uint32_t i = 0; i < ntbl; i++) {
		tbl[i] = (struct ufs_wf_part){ .name = s9_lun0[i].name, .block_size = 4096,
			.blocks = s9_lun0[i].last - s9_lun0[i].first + 1, .start_lba = s9_lun0[i].first, .unit = 0, .flags = 0 };
	}
}

static int
find(const char *name)
{
	for (uint32_t i = 0; i < ntbl; i++) {
		if (strcmp(tbl[i].name, name) == 0) {
			return (int)i;
		}
	}
	return -1;
}

/* the partition the selection takes (-1: none), as hakios.ufs.c's loop does: the last one without a reason wins */
static int
choose(uint32_t offered, uint64_t first, bool use_old)
{
	int chosen = -1;

	for (uint32_t i = 0; offered != 0 && i < ntbl; i++) {
		bool skip;
		const char *why = use_old ? old_select(tbl, i, offered, first, &skip) : ufs_wf_select(tbl, ntbl, i, offered, first, &skip);

		if (!skip && why == NULL) {
			chosen = (int)i;
		}
	}
	return chosen;
}

static uint64_t rng = 0x243f6a8885a308d3ULL;
static uint64_t
rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return rng;
}

static const uint64_t edges[] = {
	0, 1, 511, 512, 4095, 4096, 4097, 8192, 0x7fffffffULL, 0x80000000ULL, 0xfffff000ULL, 0xffffffffULL,
	0x100000000ULL, 0x100001000ULL, 0x1fffffffffffULL, 55767969792ULL - 4096, 55767969792ULL, 55767969792ULL + 4096,
	8365539328ULL, 8365539328ULL + 4096, UINT64_MAX / 2, UINT64_MAX - 8191, UINT64_MAX - 4095, UINT64_MAX - 4096,
	UINT64_MAX - 1, UINT64_MAX,
};
#define NEDGES (sizeof(edges) / sizeof(edges[0]))

int
main(void)
{
	load_s9();
	const int ud = find("USERDATA"), efs = find("EFS");
	const uint64_t ud_blocks = tbl[ud].blocks, ud_bytes = ud_blocks * 4096;
	const uint32_t offered = (uint32_t)ud + 1;

	/* ---- the partition chosen on a real S9 table ---- */
	OK(ud_blocks == 13615227, "the S9's USERDATA is 13615227 blocks (%llu)", (unsigned long long)ud_blocks);
	OK(choose(offered, 0, false) == ud && choose(offered, 0, true) == ud, "the S9's USERDATA is chosen, old and new");
	for (uint32_t i = 0; i < ntbl; i++) {
		bool skip;
		const char *why = ufs_wf_select(tbl, ntbl, i, offered, 0, &skip);

		OK((int)i == ud ? why == NULL : skip, "%s: only USERDATA is a candidate", tbl[i].name);
	}
	OK(choose((uint32_t)efs + 1, 0, false) == -1, "the loader offering EFS: nothing chosen");
	OK(choose(offered, 4096, false) == -1, "USERDATA offered from block 1: refused");
	OK(choose(0, 0, false) == -1 && choose(ntbl + 5, 0, false) == -1, "nothing offered, or an index past the table: none");

	/* ---- every write of the S9's run, through the new and the old check ---- */
	struct { const char *what; int part; uint64_t off, len; enum ufs_wf want; } w[] = {
		{ "the first block", ud, 0, 4096, UFS_WF_OK },
		{ "a 1 MiB write in the middle", ud, 4096ULL * 1000000, 1 << 20, UFS_WF_OK },
		{ "the whole partition at once", ud, 0, ud_bytes, UFS_WF_OK },
		{ "the last allowed block", ud, ud_bytes - 4096, 4096, UFS_WF_OK },
		{ "the 4 MiB log ring at the end", ud, ud_bytes - (4 << 20) - 4096, (4 << 20) + 4096, UFS_WF_OK },
		{ "the first block past the end (CP_DEBUG's neighbour on the unit: nothing)", ud, ud_bytes, 4096, UFS_WF_OUTSIDE },
		{ "starts at the last block, runs one past", ud, ud_bytes - 4096, 8192, UFS_WF_OUTSIDE },
		{ "starts inside, runs 1 GiB past", ud, ud_bytes - (1 << 20), 1ULL << 30, UFS_WF_OUTSIDE },
		{ "zero length", ud, 0, 0, UFS_WF_NOT_WHOLE },
		{ "zero length at the end", ud, ud_bytes, 0, UFS_WF_NOT_WHOLE },
		{ "half a block", ud, 0, 2048, UFS_WF_NOT_WHOLE },
		{ "an unaligned start", ud, 512, 4096, UFS_WF_NOT_WHOLE },
		{ "64-bit wrap: offset + len = 2^64", ud, 4096, UINT64_MAX - 4095, UFS_WF_OUTSIDE },
		{ "64-bit wrap: the last block, len 2^64 - 4096", ud, ud_bytes - 4096, UINT64_MAX - 4095, UFS_WF_OUTSIDE },
		{ "64-bit wrap: offset near 2^64", ud, UINT64_MAX - 4095, 8192, UFS_WF_OUTSIDE },
		{ "32-bit edge: a write across byte 2^32 (inside)", ud, 0xfffff000ULL, 8192, UFS_WF_OK },
		{ "32-bit edge: block 2^32 (past the end)", ud, 4096ULL << 32, 4096, UFS_WF_OUTSIDE },
		{ "32-bit edge: len 2^32 + one block from block 0", ud, 0, 0x100001000ULL, UFS_WF_OK },
		{ "EFS", efs, 0, 4096, UFS_WF_NO_PART },
		{ "RADIO", find("RADIO"), 0, 4096, UFS_WF_NO_PART },
		{ "BOOT", find("BOOT"), 0, 4096, UFS_WF_NO_PART },
		{ "the first protected neighbour (CP_DEBUG)", find("CP_DEBUG"), 0, 4096, UFS_WF_NO_PART },
	};
	for (size_t k = 0; k < sizeof(w) / sizeof(w[0]); k++) {
		enum ufs_wf n = ufs_wf_check(true, ud, (uint32_t)w[k].part, 4096,
		    ufs_wf_bound(ud_blocks, 4096, ud_blocks, 4096), 0, w[k].off, w[k].len);
		enum ufs_wf o = old_check(true, ud, (uint32_t)w[k].part, 4096, ud_bytes, 0, w[k].off, w[k].len);

		OK(n == w[k].want && o == n, "%s: new %d, old %d, want %d", w[k].what, n, o, w[k].want);
	}
	OK(ufs_wf_check(false, ud, (uint32_t)ud, 4096, ud_bytes, 0, 0, 4096) == UFS_WF_NO_PART, "not ready: refused");
	OK(ufs_wf_check(true, -1, (uint32_t)ud, 4096, ud_bytes, 0, 0, 4096) == UFS_WF_NO_PART, "nothing takes writes: refused");
	OK(ufs_wf_check(true, ud, (uint32_t)ud, 0, ud_bytes, 0, 0, 4096) == UFS_WF_OUTSIDE,
	    "a block size of 0: refused (the old code divided by it)");

	/* darwin (the POCO's port partition): nothing before block 2042368 */
	OK(ufs_wf_check(true, 3, 3, 4096, 5242875ULL * 4096, UFS_WF_WRITE_FIRST, (UFS_WF_WRITE_FIRST - 1) * 4096, 4096) == UFS_WF_OUTSIDE,
	    "darwin: the last block of the cryptexes: refused");
	OK(ufs_wf_check(true, 3, 3, 4096, 5242875ULL * 4096, UFS_WF_WRITE_FIRST, (UFS_WF_WRITE_FIRST - 1) * 4096, 8192) == UFS_WF_OUTSIDE,
	    "darwin: a write that starts in the cryptexes and runs into the data: refused");
	OK(ufs_wf_check(true, 3, 3, 4096, 5242875ULL * 4096, UFS_WF_WRITE_FIRST, UFS_WF_WRITE_FIRST * 4096, 4096) == UFS_WF_OK,
	    "darwin: the first block a write may reach");

	/* ---- the sweep: new and old decide the same for every block size but 0 ---- */
	static const uint64_t sizes[] = { 512, 4096, 4097, 65536, 3 };
	static const int parts[] = { -1, 0, 7, 24 };
	uint64_t same = 0, diff = 0;

	for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
		for (size_t pb = 0; pb < NEDGES; pb++) {
			for (size_t wf = 0; wf < 6; wf++) {
				uint64_t firsts[] = { 0, 1, UFS_WF_WRITE_FIRST, edges[pb] / sizes[s], UINT64_MAX, 13615226 };
				for (size_t o = 0; o < NEDGES; o++) {
					for (size_t l = 0; l < NEDGES; l++) {
						for (size_t q = 0; q < sizeof(parts) / sizeof(parts[0]); q++) {
							for (int ready = 0; ready < 2; ready++) {
								enum ufs_wf a = ufs_wf_check(ready, parts[q], 24, sizes[s], edges[pb], firsts[wf],
								    edges[o], edges[l]);
								enum ufs_wf b = old_check(ready, parts[q], 24, sizes[s], edges[pb], firsts[wf],
								    edges[o], edges[l]);

								if (a == b) {
									same++;
								} else {
									diff++;
								}
								if (a == UFS_WF_OK) {
									/* whatever is let through lies inside: no wrap, past write_first, before the end */
									OK(edges[o] / sizes[s] >= firsts[wf] && edges[l] <= edges[pb] &&
									    edges[o] <= edges[pb] - edges[l], "an allowed write lies inside");
								}
							}
						}
					}
				}
			}
		}
	}
	for (int i = 0; i < 4000000; i++) {
		uint64_t nbs = (rnd() & 1) ? 4096 : (rnd() % 70000) + 1, pbytes = rnd() >> (rnd() % 64), first = rnd() >> (rnd() % 64);
		uint64_t off = (rnd() & 3) ? (rnd() >> (rnd() % 64)) / nbs * nbs : rnd(), len = (rnd() & 3) ? (rnd() >> (rnd() % 64)) / nbs * nbs : rnd();

		if (ufs_wf_check(true, 1, 1, nbs, pbytes, first, off, len) == old_check(true, 1, 1, nbs, pbytes, first, off, len)) {
			same++;
		} else {
			diff++;
		}
	}
	OK(diff == 0, "the sweep: %llu decisions the same as before, %llu different", (unsigned long long)same,
	    (unsigned long long)diff);

	/* ---- a table that changed since boot (the loader's page is read again at every write) ---- */
	OK(ufs_wf_bound(ud_blocks, 4096, ud_blocks, 4096) == ud_bytes, "an unchanged table: the bound is USERDATA's size");
	{
		uint64_t grown = ufs_wf_bound(ud_blocks, 4096, ud_blocks + 1270, 4096);   /* as if USERDATA's end moved out */

		OK(grown == ud_bytes, "a table grown since boot: the bound stays at boot's end");
		OK(old_check(true, ud, (uint32_t)ud, 4096, (ud_blocks + 1270) * 4096, 0, ud_bytes, 4096) == UFS_WF_OK &&
		    ufs_wf_check(true, ud, (uint32_t)ud, 4096, grown, 0, ud_bytes, 4096) == UFS_WF_OUTSIDE,
		    "FINDING: the block past boot's end of USERDATA, with the table grown since boot: old allowed, new refuses");
	}
	OK(ufs_wf_bound(ud_blocks, 4096, ud_blocks - 100, 4096) == (ud_blocks - 100) * 4096,
	    "a table shrunk since boot: the smaller bound (as before)");
	OK(ufs_wf_bound(ud_blocks, 4096, ud_blocks, 512) == 0 && ufs_wf_bound(ud_blocks, 4096, ud_blocks, 0) == 0,
	    "a block size changed since boot: nothing writable");
	OK(ufs_wf_bound(UINT64_MAX / 1024, 4096, UINT64_MAX / 1024, 4096) == 0, "a size that wraps 64 bits: nothing writable");
	OK(ufs_wf_bytes(UINT64_MAX / 4096, 4096) == (UINT64_MAX / 4096) * 4096 && ufs_wf_bytes(UINT64_MAX / 4096 + 1, 4096) == 0,
	    "the size's multiplication: exact to the last that fits, 0 past it");

	/* ---- hostile tables: what the new selection refuses that the old took ---- */
	load_s9();
	tbl[ud].start_lba = 4096;               /* USERDATA's entry starting at EFS */
	OK(choose(offered, 0, true) == ud && choose(offered, 0, false) == -1,
	    "FINDING: USERDATA's entry over EFS: old chose it, new refuses (\"overlap a protected partition\")");
	load_s9();
	tbl[ud].start_lba = 2000000;            /* USERDATA's first 768 blocks over OMR and CP_DEBUG */
	OK(choose(offered, 0, true) == ud && choose(offered, 0, false) == -1, "FINDING: USERDATA over CP_DEBUG: old chose it, new refuses");
	load_s9();
	tbl[ud].start_lba = UINT64_MAX - 1000;  /* an end that wraps to the unit's start */
	OK(choose(offered, 0, true) == ud && choose(offered, 0, false) == -1, "FINDING: USERDATA whose end wraps: old chose it, new refuses");
	load_s9();
	tbl[efs].flags = 1;                     /* a whole-unit entry is not a partition: not a fence */
	OK(choose(offered, 0, false) == ud, "a whole-unit entry named EFS does not stop USERDATA");
	load_s9();
	tbl[efs].unit = 1;                      /* EFS on another unit: no overlap */
	tbl[efs].start_lba = 2000768;
	OK(choose(offered, 0, false) == ud, "EFS on another unit at the same blocks: USERDATA still chosen");
	load_s9();
	tbl[ud].blocks = 262143;                /* 1 block short of 1 GiB */
	OK(choose(offered, 0, false) == -1 && choose(offered, 0, true) == -1, "USERDATA under 1 GiB: refused, old and new");
	load_s9();
	tbl[ud].unit = 2;
	OK(choose(offered, 0, false) == -1 && choose(offered, 0, true) == -1, "USERDATA on another unit: refused, old and new");
	load_s9();
	tbl[ud].block_size = 512;
	OK(choose(offered, 0, false) == -1 && choose(offered, 0, true) == -1, "USERDATA in blocks of 512: refused, old and new");
	load_s9();
	tbl[ud].flags = 1;
	OK(choose(offered, 0, false) == -1, "USERDATA as a whole unit: refused");
	/* a table with gaps (MISC and DQMDBG gone) and one with two partitions overlapping, neither protected */
	load_s9();
	tbl[find("MISC")].blocks = 0;
	tbl[find("DQMDBG")].blocks = 0;
	OK(choose(offered, 0, false) == ud, "a table with gaps: USERDATA chosen");
	tbl[find("CACHE")].start_lba = 2000768; /* CACHE (not protected) over USERDATA's start */
	OK(choose(offered, 0, false) == ud, "an unprotected partition overlapping USERDATA does not stop it (as before)");
	/* two entries named USERDATA: only the one offered */
	load_s9();
	tbl[ntbl] = tbl[ud];
	tbl[ntbl].start_lba = 4096;
	ntbl++;
	OK(choose(offered, 0, false) == ud, "a second USERDATA over EFS: not offered, not chosen");
	OK(choose(ntbl, 0, false) == -1 && choose(ntbl, 0, true) == (int)ntbl - 1,
	    "FINDING: the second USERDATA (over EFS) offered: old chose it, new refuses");

	/* the old and new selection agree on every table without a protected overlap: the S9's with every offer */
	load_s9();
	for (uint32_t o = 0; o <= ntbl + 1; o++) {
		for (int f = 0; f < 3; f++) {
			uint64_t first = f == 0 ? 0 : f == 1 ? UFS_WF_WRITE_FIRST : 7;

			OK(choose(o, first, false) == choose(o, first, true), "offer %u from %llu: old and new agree", o,
			    (unsigned long long)first);
		}
	}

	/* ---- the names never written ---- */
	static const char *const prot[] = { "EFS", "efs", "SEC_EFS", "CPEFS", "BOOT", "BOOT_a", "boot_b", "RECOVERY", "RADIO",
		"PARAM", "UP_PARAM", "KEYSTORAGE", "PERSISTENT", "STEADY", "BOTA0", "BOTA2", "DTB", "DTBO", "NAD_REFER", "OMR",
		"HIDDEN", "CP_DEBUG", "DQMDBG", "modemst1", "persist", "myefs2" };
	static const char *const open_[] = { "USERDATA", "darwin", "SYSTEM", "VENDOR", "CACHE", "MISC", "ODM", "BOOT_c",
		"BOOTX", "IOS14" };
	for (size_t i = 0; i < sizeof(prot) / sizeof(prot[0]); i++) {
		OK(ufs_wf_protected(prot[i]), "%s is protected", prot[i]);
	}
	for (size_t i = 0; i < sizeof(open_) / sizeof(open_[0]); i++) {
		OK(!ufs_wf_protected(open_[i]), "%s is not on the lists", open_[i]);
	}

	printf("ufs write filter: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
