/*
 * hakios.ufs_gpt.h: a logical unit's GPT header at LBA 1, checked before anything of its table is believed (pure:
 * no kernel state; tools/ufs-pure-test.sh runs it on this machine). The includer provides crc32(seed, buf, len), the
 * IEEE CRC-32 libkern has.
 */
#ifndef HAKIOS_UFS_GPT_H
#define HAKIOS_UFS_GPT_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct ufs_gpt_head {
	uint32_t count;         /* partition entries */
	uint32_t tblocks;       /* 4 KB blocks the entries take */
	uint64_t elba;          /* the entries' first block */
	uint64_t first, last;   /* the usable blocks */
	uint64_t backup;        /* the backup header's block */
};

static inline uint32_t
ufs_gpt_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint64_t
ufs_gpt_le64(const uint8_t *p)
{
	return (uint64_t)ufs_gpt_le32(p) | (uint64_t)ufs_gpt_le32(p + 4) << 32;
}

/*
 * h: the 4096 bytes of LBA 1 of a unit of unit_blocks blocks of 4 KB. NULL and g filled when it is a GPT header of
 * revision 1.0 whose CRC holds, at LBA 1, with 1 to 256 entries of 128 bytes after LBA 1 and before the usable
 * blocks, and its backup past them on the unit; else what is wrong. The header's CRC field is left zero (the CRC
 * is taken over the header with that field zero). The entries' end is compared without a sum that can wrap: an
 * entries' block near 2^64 is refused, not taken as one before the usable blocks.
 */
static inline const char *
ufs_gpt_head_check(uint8_t *h, uint64_t unit_blocks, struct ufs_gpt_head *g)
{
	uint32_t hsize = ufs_gpt_le32(h + 12), esize = ufs_gpt_le32(h + 84), crc;

	g->count = ufs_gpt_le32(h + 80);
	g->elba = ufs_gpt_le64(h + 72);
	g->first = ufs_gpt_le64(h + 40);
	g->last = ufs_gpt_le64(h + 48);
	g->backup = ufs_gpt_le64(h + 32);
	if (memcmp(h, "EFI PART", 8) != 0) {
		return "no GPT header";
	}
	if (ufs_gpt_le32(h + 8) != 0x00010000 || hsize < 92 || hsize > 4096 || ufs_gpt_le64(h + 24) != 1) {
		return "the header's revision, size or own LBA";
	}
	crc = ufs_gpt_le32(h + 16);
	*(uint32_t *)(h + 16) = 0;
	if (crc32(0, h, hsize) != crc) {
		return "the header's CRC";
	}
	g->tblocks = (g->count * 128 + 4095) / 4096;
	if (esize != 128 || g->count == 0 || g->count > 256 || g->elba < 2 || g->first < g->elba ||
	    g->first - g->elba < g->tblocks ||
	    g->last < g->first || g->last >= unit_blocks || g->backup <= g->last || g->backup >= unit_blocks) {
		return "its geometry (entries, usable range, backup header)";
	}
	return NULL;
}

#endif /* HAKIOS_UFS_GPT_H */
