/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufs_guard_gpt.h: a logical unit's two partition tables as the write guard believes them: the primary and the
 * backup, each header's and each table's CRC, the two saying the same, and every partition inside the usable blocks and
 * over no other. Stricter than hakios.ufs_gpt.h, which is what reading needs (the primary alone); here anything not right
 * means nothing is written. Plain C, no kernel headers (tools/ufs_guard_test.c). The includer provides
 * crc32(seed, buf, len), the IEEE CRC-32 libkern has, whose result can be the next call's seed.
 *
 * ufs_guard_mark is what a table is remembered by from its first reading on: if any of it differs later, the table changed.
 */
#ifndef _HAKIOS_UFS_GUARD_GPT_H_
#define _HAKIOS_UFS_GUARD_GPT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "hakios.ufs_guard.h"

#define UFS_GUARD_BLOCK         4096u
#define UFS_GUARD_ENTRY         128u            /* bytes of a table's entry */

struct ufs_guard_mark {
	uint32_t mbr_crc;                       /* block 0: the protective MBR */
	uint32_t primary_crc, backup_crc;       /* the two headers' blocks, whole */
	uint32_t entries_crc;                   /* the table, as both headers have it */
	uint8_t disk[16];
};

/* a header's fields that matter here */
struct ufs_guard_head {
	uint64_t own, other, first, last, entries;
	uint32_t count, entries_crc;
	uint8_t disk[16];
};

static inline uint64_t
ufs_guard_le(const uint8_t *p, uint32_t bytes)
{
	uint64_t v = 0;

	for (uint32_t i = bytes; i-- > 0;) {
		v = v << 8 | p[i];
	}
	return v;
}

/* the blocks a table of count entries takes */
static inline uint32_t
ufs_guard_table_blocks(uint32_t count)
{
	return (count * UFS_GUARD_ENTRY + UFS_GUARD_BLOCK - 1) / UFS_GUARD_BLOCK;
}

/* the 4096 bytes b of block lba of a unit of unit_blocks blocks as a header; NULL and h filled, or what is wrong */
static inline const char *
ufs_guard_head_read(const uint8_t *b, uint64_t lba, uint64_t unit_blocks, struct ufs_guard_head *h)
{
	static const uint8_t none[4] = { 0 };
	uint32_t size = (uint32_t)ufs_guard_le(b + 12, 4), crc;

	if (memcmp(b, "EFI PART", 8) != 0) {
		return "no GPT header";
	}
	if (ufs_guard_le(b + 8, 4) != 0x00010000 || size < 92 || size > UFS_GUARD_BLOCK) {
		return "a header's revision or size";
	}
	crc = crc32(0, b, 16);
	crc = crc32(crc, none, sizeof(none));   /* (its own CRC's field counts as zero) */
	crc = crc32(crc, b + 20, size - 20);
	if (crc != (uint32_t)ufs_guard_le(b + 16, 4)) {
		return "a header's CRC";
	}
	h->own = ufs_guard_le(b + 24, 8);
	h->other = ufs_guard_le(b + 32, 8);
	h->first = ufs_guard_le(b + 40, 8);
	h->last = ufs_guard_le(b + 48, 8);
	memcpy(h->disk, b + 56, 16);
	h->entries = ufs_guard_le(b + 72, 8);
	h->count = (uint32_t)ufs_guard_le(b + 80, 4);
	h->entries_crc = (uint32_t)ufs_guard_le(b + 88, 4);
	if (h->own != lba) {
		return "a header that says it is at another block";
	}
	if (ufs_guard_le(b + 84, 4) != UFS_GUARD_ENTRY || h->count == 0 || h->count > UFS_GUARD_ENTRIES) {
		return "a table's entries (their size or number)";
	}
	if (h->first > h->last || h->last >= unit_blocks) {
		return "the usable blocks";
	}
	return NULL;
}

/*
 * The primary header p (block 1) and the backup b (the unit's last block) agree, and each one's table lies outside the
 * usable blocks, between them and its header. NULL, or what is wrong.
 */
static inline const char *
ufs_guard_heads_agree(const struct ufs_guard_head *p, const struct ufs_guard_head *b, uint64_t unit_blocks)
{
	uint32_t blocks = ufs_guard_table_blocks(p->count);

	if (p->own != 1 || p->other != unit_blocks - 1 || b->own != unit_blocks - 1 || b->other != 1) {
		return "the two headers do not name each other (or the backup is not in the unit's last block)";
	}
	if (p->first != b->first || p->last != b->last || p->count != b->count || p->entries_crc != b->entries_crc ||
	    memcmp(p->disk, b->disk, sizeof(p->disk)) != 0) {
		return "the primary and the backup say different things";
	}
	if (p->entries < 2 || p->entries >= p->first || p->first - p->entries < blocks) {
		return "the primary's table is not between its header and the usable blocks";
	}
	if (b->entries <= b->last || b->entries >= b->own || b->own - b->entries < blocks) {
		return "the backup's table is not between the usable blocks and its header";
	}
	return NULL;
}

/* an entry's name (UTF-16) as this driver has names: ASCII, anything else a '?' */
static inline void
ufs_guard_entry_name(const uint8_t *e, char name[UFS_GUARD_NAME])
{
	uint32_t n = 0;

	for (; n < 36; n++) {
		uint32_t c = (uint32_t)ufs_guard_le(e + 56 + 2 * n, 2);

		if (c == 0) {
			break;
		}
		name[n] = c > 0x20 && c < 0x7f ? (char)c : '?';
	}
	name[n] = 0;
}

/* the table's bytes e, count entries whose CRC the headers give, into t; NULL, or what is wrong */
static inline const char *
ufs_guard_entries_read(const uint8_t *e, const struct ufs_guard_head *h, uint64_t unit_blocks, struct ufs_guard_table *t)
{
	static const uint8_t unused[16] = { 0 };

	t->count = 0;
	t->unit_blocks = unit_blocks;
	t->first = h->first;
	t->last = h->last;
	if (crc32(0, e, h->count * UFS_GUARD_ENTRY) != h->entries_crc) {
		return "a table's CRC";
	}
	for (uint32_t i = 0; i < h->count; i++, e += UFS_GUARD_ENTRY) {
		uint64_t first = ufs_guard_le(e + 32, 8), last = ufs_guard_le(e + 40, 8);
		struct ufs_guard_range *r = &t->entry[t->count];

		if (memcmp(e, unused, sizeof(unused)) == 0) {
			continue;
		}
		if (first < h->first || last < first || last > h->last) {
			return "a partition outside the usable blocks";
		}
		for (uint32_t k = 0; k < t->count; k++) {
			if (ufs_guard_meets(first, last - first + 1, t->entry[k].first, t->entry[k].blocks)) {
				return "two partitions over each other";
			}
		}
		r->first = first;
		r->blocks = last - first + 1;
		ufs_guard_entry_name(e, r->name);
		t->count++;
	}
	return NULL;
}

/* the four parts a table is remembered by; mbr, primary and backup are whole blocks */
static inline void
ufs_guard_mark_make(struct ufs_guard_mark *m, const uint8_t *mbr, const uint8_t *primary, const uint8_t *backup,
    const struct ufs_guard_head *h)
{
	m->mbr_crc = crc32(0, mbr, UFS_GUARD_BLOCK);
	m->primary_crc = crc32(0, primary, UFS_GUARD_BLOCK);
	m->backup_crc = crc32(0, backup, UFS_GUARD_BLOCK);
	m->entries_crc = h->entries_crc;
	memcpy(m->disk, h->disk, sizeof(m->disk));
}

static inline bool
ufs_guard_mark_same(const struct ufs_guard_mark *a, const struct ufs_guard_mark *b)
{
	return a->mbr_crc == b->mbr_crc && a->primary_crc == b->primary_crc && a->backup_crc == b->backup_crc &&
	       a->entries_crc == b->entries_crc && memcmp(a->disk, b->disk, sizeof(a->disk)) == 0;
}

#endif /* _HAKIOS_UFS_GUARD_GPT_H_ */
