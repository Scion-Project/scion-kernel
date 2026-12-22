/*
 * hakios.ufs_verify.c: ufs=3's references: each unit's GPT and blocks read through the loader, checked, and what this kernel's own driver reads compared against them.
 */
#include "hakios.ufs_internal.h"

/* The partitions that are never written, whatever is asked: ufs_wf_protected() (hakios.ufs_wfilter.h) */
bool
ufs_nufs_is_protected(const char *name)
{
	return ufs_wf_protected(name);
}

#define NUFS_HEAD_MAX      64u                  /* blocks of a unit's head kept: MBR, header, table */
#define NUFS_RAW_HEAD      6u                   /* a unit with no GPT: its blocks 0-5 */

struct nufs_unit ufs_nufs_units[BLOCK_MAX_UNITS];
uint32_t ufs_nufs_nunits;
uint8_t *ufs_nufs_spots;                 /* each partition's NUFS_SPOTS blocks through the loader */
#define ufs_nufs_spot(part, s)  (ufs_nufs_spots + ((size_t)(part) * NUFS_SPOTS + (s)) * 4096)

/* the loader's unit (its index among the units) of a partition: ufs_nufs_units[] index, or -1 */
int
nufs_unit_of(uint32_t part)
{
	for (uint32_t k = 0; k < ufs_nufs_nunits; k++) {
		if (ufs_page->part[ufs_nufs_units[k].part].unit == ufs_page->part[part].unit) {
			return (int)k;
		}
	}
	return -1;
}

uint64_t
nufs_fnv(const uint8_t *p, uint64_t n)
{
	return ufs_fnv(0xcbf29ce484222325ULL, p, n);
}

void
nufs_free_units(void)
{
	for (uint32_t k = 0; k < ufs_nufs_nunits; k++) {
		struct nufs_unit *u = &ufs_nufs_units[k];

		if (u->ref != NULL) {
			kfree_data(u->ref, (vm_size_t)u->head * 4096);
		}
		if (u->bref != NULL) {
			kfree_data(u->bref, (vm_size_t)u->backup * 4096);
		}
		u->ref = u->bref = NULL;
	}
}

/* The references: a unit's head and backup GPT through the loader (UEFI's list in). NULL: kept; else why not. */
static const char *
nufs_reference_unit(struct nufs_unit *u)
{
	volatile struct loader_block_part *e = &ufs_page->part[u->part];
	static uint8_t h[4096];         /* (bsd_init's thread alone: no 4 KB on its stack) */
	uint64_t count, esize;

	if (e->block_size != 4096 || e->blocks < 64) {
		return "not 4096-byte blocks, or too small";
	}
	if (ufs_read_mailbox(u->part, 4096, h, 4096) != 0) {
		return "its block 1 could not be read through the loader";
	}
	u->gpt = memcmp(h, "EFI PART", 8) == 0;
	if (!u->gpt) {
		u->head = NUFS_RAW_HEAD;
	} else {
		u->elba = ufs_le64(h + 72);
		count = ufs_le32(h + 80);
		esize = ufs_le32(h + 84);
		u->alt = ufs_le64(h + 32);
		u->first = ufs_le64(h + 40);
		u->last = ufs_le64(h + 48);
		u->count = (uint32_t)count;
		if (esize != 128 || count == 0 || count > 1024 || u->elba < 2 || u->alt >= e->blocks || u->alt < 3) {
			return "its GPT header's geometry (through the loader)";
		}
		u->tblocks = (count * esize + 4095) / 4096;
		/* (elba first, by itself: the sum of an entries' block near 2^64 wraps to a small one) */
		if (u->elba > NUFS_HEAD_MAX || u->elba + u->tblocks > NUFS_HEAD_MAX) {
			return "its GPT's table is further in than this keeps";
		}
		u->head = (uint32_t)(u->elba + u->tblocks);
		if (u->head < NUFS_RAW_HEAD) {
			u->head = NUFS_RAW_HEAD;
		}
	}
	u->ref = kalloc_data((vm_size_t)u->head * 4096, Z_WAITOK);
	if (u->ref == NULL || ufs_read_mailbox(u->part, 0, u->ref, (uint64_t)u->head * 4096) != 0) {
		return "its head could not be read through the loader";
	}
	if (u->gpt) {
		if (ufs_read_mailbox(u->part, u->alt * 4096, h, 4096) != 0 || memcmp(h, "EFI PART", 8) != 0) {
			return "no backup GPT header where the primary says";
		}
		u->alt_elba = ufs_le64(h + 72);
		if (u->alt_elba > u->alt || u->alt - u->alt_elba + 1 > NUFS_HEAD_MAX || u->alt_elba <= u->last) {
			return "the backup GPT's geometry";
		}
		u->backup = (uint32_t)(u->alt - u->alt_elba + 1);
		u->bref = kalloc_data((vm_size_t)u->backup * 4096, Z_WAITOK);
		if (u->bref == NULL || ufs_read_mailbox(u->part, u->alt_elba * 4096, u->bref, (uint64_t)u->backup * 4096) != 0) {
			return "the backup GPT could not be read through the loader";
		}
	}
	return NULL;
}

/*
 * The self-test, a unit: which of this kernel's logical units it is -- the one of the same capacity whose head reads
 * the same, and no other. 0xff: none, or more than one.
 */
static uint8_t
nufs_map_unit(struct nufs_unit *u, uint8_t *buf)
{
	uint8_t found = 0xff;
	uint32_t matches = 0;

	for (uint8_t lun = 0; lun < UFSHC_LUNS; lun++) {
		const struct ufshc_unit *n = ufshc_unit(lun);

		if (n == NULL || n->block_size != 4096 || n->blocks != ufs_page->part[u->part].blocks) {
			continue;
		}
		if (ufshc_read(lun, 0, buf, (uint64_t)u->head * 4096) != 0) {
			nufs_say("ufs: nufs: LUN %u: its head could not be read here\n", lun);
			continue;
		}
		if (memcmp(buf, u->ref, (size_t)u->head * 4096) == 0) {
			found = lun;
			matches++;
		}
	}
	return matches == 1 ? found : 0xff;
}

/* The self-test, a mapped unit with a GPT: the GPT read here is right and has the loader's partitions. NULL: it does */
static const char *
nufs_check_gpt(const struct nufs_unit *u, const uint8_t *head, const uint8_t *backup)
{
	uint8_t h[512];
	uint32_t hsize, crc;

	memcpy(h, head + 4096, sizeof(h));
	hsize = ufs_le32(h + 12);
	crc = ufs_le32(h + 16);
	if (memcmp(h, "EFI PART", 8) != 0 || ufs_le32(h + 8) != 0x00010000 || hsize < 92 || hsize > sizeof(h) ||
	    ufs_le64(h + 24) != 1) {
		return "the GPT header (signature, revision, size, own LBA)";
	}
	*(uint32_t *)(h + 16) = 0;
	if (crc32(0, h, hsize) != crc) {
		return "the GPT header's CRC";
	}
	if (crc32(0, head + u->elba * 4096, (size_t)u->count * 128) != ufs_le32(h + 88)) {
		return "the GPT table's CRC";
	}
	/* the backup: its header at alt, saying the same table */
	memcpy(h, backup + (u->alt - u->alt_elba) * 4096, sizeof(h));
	if (memcmp(h, "EFI PART", 8) != 0 || ufs_le64(h + 24) != u->alt || ufs_le64(h + 32) != 1 ||
	    crc32(0, backup, (size_t)u->count * 128) != ufs_le32(h + 88)) {
		return "the backup GPT (its header's own LBA, the primary's, its table's CRC)";
	}
	for (uint32_t i = 0; i < ufs_parts; i++) {
		volatile struct loader_block_part *e = &ufs_page->part[i];
		bool found = false;

		if ((e->flags & BLOCK_PART_UNIT) || e->unit != ufs_page->part[u->part].unit) {
			continue;
		}
		for (uint32_t j = 0; j < u->count && !found; j++) {
			const uint8_t *g = head + u->elba * 4096 + 128 * j;
			char name[36];
			uint32_t n = 0;

			for (; n < 35 && (g[56 + 2 * n] | g[57 + 2 * n]) != 0; n++) {
				uint16_t ch = (uint16_t)(g[56 + 2 * n] | g[57 + 2 * n] << 8);

				name[n] = ch < 0x80 ? (char)ch : '?';
			}
			name[n] = 0;
			if (strncmp(name, (const char *)e->name, sizeof(name)) != 0) {
				continue;
			}
			found = true;
			if (ufs_le64(g + 32) != e->start_lba || ufs_le64(g + 40) - ufs_le64(g + 32) + 1 != e->blocks) {
				nufs_say("ufs: nufs: %s: the GPT read here says blocks %llu..%llu, the loader's table %llu..%llu\n",
				    name, ufs_le64(g + 32), ufs_le64(g + 40), e->start_lba, e->start_lba + e->blocks - 1);
				return "a partition is not where the loader's table has it";
			}
		}
		if (!found) {
			nufs_say("ufs: nufs: %s: not in the GPT read here\n", (const char *)e->name);
			return "a partition of the loader's table is not in the GPT read here";
		}
	}
	return NULL;
}

/* The self-test: everything the loader read, read again here and compared. NULL: the same; else what differs */
const char *
nufs_selftest(void)
{
	uint8_t *buf = kalloc_data(NUFS_HEAD_MAX * 4096, Z_WAITOK), *mine = NULL;
	uint64_t spots = 0, bytes = 0;
	const char *why = NULL;
	bool main_unit = false;

	if (buf == NULL) {
		return "no memory";
	}
	for (uint32_t k = 0; why == NULL && k < ufs_nufs_nunits; k++) {
		struct nufs_unit *u = &ufs_nufs_units[k];
		volatile struct loader_block_part *e = &ufs_page->part[u->part];

		u->lun = nufs_map_unit(u, buf);
		if (u->lun == 0xff) {
			nufs_say("ufs: nufs: the loader's unit %u (%llu blocks%s): no one logical unit here reads the same: not read, "
			    "never written\n", e->unit, e->blocks, u->gpt ? ", a GPT" : ", no GPT");
			if (e->unit == 0) {
				why = "the loader's first unit (SYSTEM's, USERDATA's) is no logical unit here";
			}
			continue;
		}
		main_unit |= e->unit == 0;
		/* (buf holds its head as read here, the same as the loader's) */
		nufs_say("ufs: nufs: the loader's unit %u is LUN %u: blocks 0..%u read both ways, the same (fnv %llx)\n",
		    e->unit, u->lun, u->head - 1, nufs_fnv(u->ref, (uint64_t)u->head * 4096));
		bytes += (uint64_t)u->head * 4096;
		if (!u->gpt) {
			continue;
		}
		if (ufshc_read(u->lun, u->alt_elba * 4096, buf, (uint64_t)u->backup * 4096) != 0) {
			why = "the backup GPT could not be read here";
			break;
		}
		if (memcmp(buf, u->bref, (size_t)u->backup * 4096) != 0) {
			why = "the backup GPT read here is not what the loader read";
			break;
		}
		bytes += (uint64_t)u->backup * 4096;
		nufs_say("ufs: nufs: LUN %u: backup GPT (blocks %llu..%llu) the same both ways\n", u->lun, u->alt_elba, u->alt);
		why = nufs_check_gpt(u, u->ref, u->bref);
		if (why == NULL) {
			nufs_say("ufs: nufs: LUN %u: GPT right (header and table CRCs, backup at %llu) and every partition of the "
			    "loader's table in it at the same blocks\n", u->lun, u->alt);
		}
	}
	if (why == NULL && !main_unit) {
		why = "the loader lists no first unit";
	}
	/* each partition of a unit found here: its logical unit, and where it begins there */
	for (uint32_t i = 0; why == NULL && i < ufs_parts; i++) {
		int k = nufs_unit_of(i);

		ufs_lun[i] = 0xff;
		if (k >= 0 && ufs_nufs_units[k].lun != 0xff && ufs_page->part[i].block_size == 4096) {
			ufs_lun[i] = ufs_nufs_units[k].lun;
			ufs_lun_offset[i] = (ufs_page->part[i].flags & BLOCK_PART_UNIT) ? 0 : ufs_page->part[i].start_lba * 4096;
		}
	}
	/* every partition's first, middle and last block, both ways */
	mine = kalloc_data(4096, Z_WAITOK);
	if (why == NULL && mine == NULL) {
		why = "no memory";
	}
	for (uint32_t i = 0; why == NULL && i < ufs_parts; i++) {
		volatile struct loader_block_part *e = &ufs_page->part[i];
		int k = nufs_unit_of(i);
		uint64_t at[NUFS_SPOTS];

		if ((e->flags & BLOCK_PART_UNIT) || k < 0 || ufs_nufs_units[k].lun == 0xff || e->block_size != 4096 ||
		    e->blocks == 0) {
			continue;
		}
		at[0] = 0;
		at[1] = e->blocks / 2;
		at[2] = e->blocks - 1;
		for (uint32_t s = 0; why == NULL && s < NUFS_SPOTS; s++) {
			if (s > 0 && at[s] == at[s - 1]) {
				continue;
			}
			if (ufs_read_native(i, at[s] * 4096, mine, 4096) != 0) {
				why = "a partition's block could not be read here";
			} else if (memcmp(mine, ufs_nufs_spot(i, s), 4096) != 0) {
				nufs_say("ufs: nufs: %s block %llu (LUN %u block %llu): NOT what the loader read\n", (const char *)e->name,
				    at[s], ufs_nufs_units[k].lun, e->start_lba + at[s]);
				why = "a partition's block reads differently here";
			}
			spots++;
		}
	}
	if (why == NULL) {
		nufs_say("ufs: nufs: self-test passed: %u unit(s), %llu KB of heads and GPTs and %llu partition blocks read both "
		    "ways, all the same\n", ufs_nufs_nunits, bytes >> 10, spots);
	}
	kfree_data(buf, NUFS_HEAD_MAX * 4096);
	if (mine != NULL) {
		kfree_data(mine, 4096);
	}
	return why;
}

/* The references, through the loader (the caller holds nothing; UEFI's list is in) */
const char *
nufs_references(void)
{
	uint64_t spots = 0;

	ufs_nufs_nunits = 0;
	for (uint32_t i = 0; i < ufs_parts && ufs_nufs_nunits < BLOCK_MAX_UNITS; i++) {
		volatile struct loader_block_part *e = &ufs_page->part[i];
		struct nufs_unit *u;
		const char *why;

		if ((e->flags & BLOCK_PART_UNIT) == 0 || e->unit >= UFSHC_LUNS) {
			continue;
		}
		u = &ufs_nufs_units[ufs_nufs_nunits++];
		bzero(u, sizeof(*u));
		u->part = i;
		u->lun = 0xff;
		why = nufs_reference_unit(u);
		if (why != NULL) {
			nufs_say("ufs: nufs: the loader's unit %u (%s): %s\n", e->unit, (const char *)e->name, why);
			if (e->unit == 0) {
				return "the first unit's head or GPT could not be read through the loader";
			}
			/* (another unit: kept out; it is not read here and never written) */
			if (u->ref != NULL) {
				kfree_data(u->ref, (vm_size_t)u->head * 4096);
			}
			if (u->bref != NULL) {
				kfree_data(u->bref, (vm_size_t)u->backup * 4096);
			}
			ufs_nufs_nunits--;
			continue;
		}
		nufs_say("ufs: nufs: the loader's unit %u (%s, %llu blocks): %s; blocks 0..%u read through the loader (fnv %llx)%s\n",
		    e->unit, (const char *)e->name, e->blocks, u->gpt ? "a GPT" : "no GPT", u->head - 1,
		    nufs_fnv(u->ref, (uint64_t)u->head * 4096), u->gpt ? ", and its backup GPT" : "");
	}
	ufs_nufs_spots = kalloc_data(NUFS_SPOTS_SIZE, Z_WAITOK);
	if (ufs_nufs_spots == NULL) {
		return "no memory";
	}
	for (uint32_t i = 0; i < ufs_parts; i++) {
		volatile struct loader_block_part *e = &ufs_page->part[i];
		uint64_t at[NUFS_SPOTS];

		if ((e->flags & BLOCK_PART_UNIT) || nufs_unit_of(i) < 0 || e->block_size != 4096 || e->blocks == 0) {
			continue;
		}
		at[0] = 0;
		at[1] = e->blocks / 2;
		at[2] = e->blocks - 1;
		for (uint32_t s = 0; s < NUFS_SPOTS; s++) {
			if (s > 0 && at[s] == at[s - 1]) {
				continue;
			}
			if (ufs_read_mailbox(i, at[s] * 4096, ufs_nufs_spot(i, s), 4096) != 0) {
				nufs_say("ufs: nufs: %s block %llu could not be read through the loader\n", (const char *)e->name, at[s]);
				return "a partition's block could not be read through the loader";
			}
			spots++;
		}
	}
	nufs_say("ufs: nufs: references through the loader: %u unit(s), %llu partition blocks\n", ufs_nufs_nunits, spots);
	return NULL;
}
