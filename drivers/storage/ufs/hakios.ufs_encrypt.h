/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufs_encrypt.h: which reads and writes of the flash are encrypted, in plain C: the partitions that are read and
 * written encrypted or not at all, and the rule every command is judged by, twice, before its doorbell is rung
 * (hc_command_refusal, hakios.ufshc_upiu.h). It stands beside the write guard and loosens nothing of it: what may be
 * written is still the guard's to say, of the same command.
 *
 *   outside the partitions   never encrypted: a command that names a key slot is refused, a read of Android's too
 *   a partition's data       only with this kernel's slot and the right data unit number, and only once its key has been
 *                            proven (UFS_ENCRYPT_OPEN). Written in the clear: never, in no state; read so only while
 *                            it is looked at whether anything is there (UFS_ENCRYPT_LOOKING)
 *   its last four blocks     the witness (a known text, encrypted: how a key is proven), one never used, and two copies of
 *                            the record that holds the wrapped key, in the clear (hakios.ufs_encrypt_open.h)
 *
 * A key that is missing, refused or wrong leaves the partition closed: nothing of it is read or written.
 * tools/ufs-encrypt-test.sh runs this on a computer.
 */
#ifndef _HAKIOS_UFS_ENCRYPT_H_
#define _HAKIOS_UFS_ENCRYPT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.ufshc_crypto.h"

#define UFS_ENCRYPT_BLOCK       4096u           /* a block, and a data unit: its number is the block's in its partition */
#define UFS_ENCRYPT_PARTS       4

/* the partition's end, counted from its last block */
#define UFS_ENCRYPT_TAIL        4
#define UFS_ENCRYPT_WITNESS(n)  ((n) - 4)
#define UFS_ENCRYPT_RECORD(n)   ((n) - 2)       /* two blocks: the record, twice */

enum ufs_encrypt_state {
	UFS_ENCRYPT_LOOKING,                    /* what is there is looked at: read in the clear, not written */
	UFS_ENCRYPT_CLOSED,
	UFS_ENCRYPT_PROVING,                    /* the key is in the slot: the witness alone goes through it */
	UFS_ENCRYPT_OPEN,
};

struct ufs_encrypt {
	enum ufs_encrypt_state state;           /* of all the partitions; only one is ever open */
	bool making;                            /* the record, or the witness, is being written for the first time */
	uint8_t lun, slot;
	uint32_t parts;                         /* 0: nothing is encrypted, and no command may ask for it */
	struct {
		uint64_t first, blocks;
	} part[UFS_ENCRYPT_PARTS];
};

/* a READ or WRITE of 10 or 16 bytes: its blocks; false: another command (which carries nothing of a partition's) */
static inline bool
ufs_encrypt_blocks(const uint8_t *upiu, uint64_t *lba, uint64_t *blocks, bool *write)
{
	const uint8_t *cdb = upiu + 16;
	bool sixteen = cdb[0] == 0x88 || cdb[0] == 0x8a;

	if ((upiu[0] & 0x3f) != 0x01 || (cdb[0] != 0x28 && cdb[0] != 0x2a && !sixteen)) {
		return false;
	}
	*write = (cdb[0] & 0x02) != 0;
	*lba = 0;
	*blocks = 0;
	for (int i = 2; i < (sixteen ? 10 : 6); i++) {
		*lba = *lba << 8 | cdb[i];
	}
	for (int i = sixteen ? 10 : 7; i < (sixteen ? 14 : 9); i++) {
		*blocks = *blocks << 8 | cdb[i];
	}
	return true;
}

/* the partition blocks [lba, lba + blocks) meet, or -1 */
static inline int
ufs_encrypt_meets(const struct ufs_encrypt *k, uint8_t lun, uint64_t lba, uint64_t blocks)
{
	for (uint32_t i = 0; i < k->parts && i < UFS_ENCRYPT_PARTS && lun == k->lun; i++) {
		uint64_t first = k->part[i].first;

		if (lba >= first ? lba - first < k->part[i].blocks : first - lba < blocks) {
			return (int)i;
		}
	}
	return -1;
}

/*
 * NULL when the encryption of this command (upiu; the descriptor's word 0 and its data unit number) is what it has to be,
 * else why it is not sent. k NULL: this controller encrypts nothing.
 */
static inline const char *
ufs_encrypt_refusal(const struct ufs_encrypt *k, const uint8_t *upiu, uint32_t dw0, uint64_t unit)
{
	bool asked = (dw0 & (UTRD_CE | UTRD_CCI_MASK)) != 0 || unit != 0, right, write;
	uint64_t lba, blocks, at, size;
	int part;

	if (k == NULL || !ufs_encrypt_blocks(upiu, &lba, &blocks, &write) ||
	    (part = ufs_encrypt_meets(k, upiu[2], lba, blocks)) < 0) {
		return asked ? "encryption asked for where nothing is encrypted" : NULL;
	}
	size = k->part[part].blocks;
	if (lba < k->part[part].first || blocks == 0 || blocks > size - (lba - k->part[part].first)) {
		return "across the edge of an encrypted partition";
	}
	at = lba - k->part[part].first;
	right = (dw0 & (UTRD_CE | UTRD_CCI_MASK)) == (UTRD_CE | k->slot) && unit == at;
	if (at >= UFS_ENCRYPT_RECORD(size)) {
		if (asked) {
			return "the record of the key encrypted";
		}
		return write && !(k->making && k->state == UFS_ENCRYPT_CLOSED) ? "a write over the record of the key" : NULL;
	}
	if (at >= UFS_ENCRYPT_WITNESS(size)) {
		if (at != UFS_ENCRYPT_WITNESS(size) || blocks != 1) {
			return "a block that is never used, at the end of an encrypted partition";
		}
		if (!write && !asked) {
			return NULL;            /* (how it is seen that the flash does hold it encrypted) */
		}
		if (!right || k->state < UFS_ENCRYPT_PROVING) {
			return "the witness, without the key";
		}
		return write && !(k->making && k->state == UFS_ENCRYPT_PROVING) ? "a write over the witness" : NULL;
	}
	if (blocks > UFS_ENCRYPT_WITNESS(size) - at) {
		return "across the end of an encrypted partition's data";
	}
	if (k->state == UFS_ENCRYPT_LOOKING && !write && !asked) {
		return NULL;
	}
	if (k->state != UFS_ENCRYPT_OPEN) {
		return "an encrypted partition that is closed: its key is missing, refused or not proven";
	}
	return right ? NULL : "an encrypted partition's data in the clear, or not with its key and data unit number";
}

/*
 * A command made for the clear given what it needs to pass the rule above: the slot and the data unit number of a read or
 * write that is in an open partition, or of the witness's while the key is proven. Any other is left as it is.
 */
static inline void
ufs_encrypt_apply(const struct ufs_encrypt *k, const uint8_t *upiu, uint32_t *dw0, uint64_t *unit)
{
	uint64_t lba, blocks;
	bool write;
	int part;

	if (k == NULL || !ufs_encrypt_blocks(upiu, &lba, &blocks, &write) ||
	    (part = ufs_encrypt_meets(k, upiu[2], lba, blocks)) < 0 || lba < k->part[part].first) {
		return;
	}
	lba -= k->part[part].first;
	if (lba < UFS_ENCRYPT_WITNESS(k->part[part].blocks) ? k->state == UFS_ENCRYPT_OPEN :
	    lba == UFS_ENCRYPT_WITNESS(k->part[part].blocks) && k->state >= UFS_ENCRYPT_PROVING) {
		*dw0 |= UTRD_CE | k->slot;
		*unit = lba;
	}
}

#endif /* _HAKIOS_UFS_ENCRYPT_H_ */
