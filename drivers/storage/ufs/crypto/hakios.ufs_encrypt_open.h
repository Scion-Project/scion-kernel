/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufs_encrypt_open.h: an encrypted partition opened, or made the first time, in plain C: the record that keeps its
 * wrapped key, and the steps from there to a key that is proven. The includer gives the reads, the writes, the keys and
 * the slot as functions (hakios.ufshc_encrypt.c); tools/ufs_encrypt_test.c gives a model of the flash and of the engine,
 * and stops it after every write. The includer has crc32(seed, buf, len) too, the IEEE CRC-32 libkern has.
 *
 *   the record    "SCIONKEY", the version 1, the data unit's size, the partition's blocks, the key's length, a CRC-32 of
 *                 the block (that field 0), the wrapped key from byte 64; twice, in the partition's last two blocks, in
 *                 the clear: the key in it is wrapped by the security processor, and is no use without it
 *   opened        the key wrapped for this boot, put into the slot, and the witness read through it: its text must come
 *                 out. Then the witness read in the clear: its text must NOT, or the engine is not encrypting
 *   made          only where there is no record AND the partition's first and last 64 KB are zeros: never over anything.
 *                 The key made, the record written twice and read back, the key into the slot, the witness written
 *
 * Whatever goes wrong: the slot emptied, the partition closed, and why, as a sentence. Nothing here ever makes a new key
 * where there is a record: that would lose the old data for good.
 */
#ifndef _HAKIOS_UFS_ENCRYPT_OPEN_H_
#define _HAKIOS_UFS_ENCRYPT_OPEN_H_

#include <string.h>
#include "hakios.ufs_encrypt.h"

#define UFS_RECORD_VERSION      1u
#define UFS_RECORD_CRC          28
#define UFS_RECORD_KEY          64
#define UFS_RECORD_KEY_MAX      (UFS_ENCRYPT_BLOCK - UFS_RECORD_KEY)
#define UFS_ENCRYPT_LOOK        16u             /* blocks at each end that have to be zeros before a key is made */

struct ufs_encrypt_ops {
	/* blocks of the partition; clear: as the flash holds them, whatever the state */
	const char *(*read)(void *ctx, uint64_t at, uint32_t blocks, uint8_t *to, bool clear);
	const char *(*write)(void *ctx, uint64_t at, const uint8_t *from);      /* one block; on the medium when it returns */
	const char *(*key_make)(void *ctx, uint8_t *key, uint32_t size, uint32_t *length);
	const char *(*key_wrap)(void *ctx, const uint8_t *key, uint32_t key_length, uint8_t *wrapped, uint32_t size, uint32_t *length);
	/* everything else stopped meanwhile; refused: the slot is empty when it returns */
	const char *(*slot_set)(void *ctx, const uint8_t *wrapped, uint32_t length);
	void (*slot_clear)(void *ctx);
	void (*state)(void *ctx, enum ufs_encrypt_state state, bool making);
	void *ctx;
};

/* what the steps work in: too large for a stack; the includer wipes it afterwards */
struct ufs_encrypt_work {
	uint8_t record[2][UFS_ENCRYPT_BLOCK], witness[UFS_ENCRYPT_BLOCK], back[UFS_ENCRYPT_BLOCK];
	uint8_t key[UFS_RECORD_KEY_MAX], wrapped[UFS_ENCRYPT_BLOCK];
	uint8_t look[UFS_ENCRYPT_LOOK * UFS_ENCRYPT_BLOCK];
};

enum ufs_encrypt_found {
	UFS_FOUND_NOTHING,                      /* no record, and zeros at both ends */
	UFS_FOUND_CLEAR,                        /* no record, and something else there */
	UFS_FOUND_RECORD,
	UFS_FOUND_DAMAGED,                      /* a record that cannot be used */
};

static inline void
ufs_encrypt_put(uint8_t *to, uint64_t v, int bytes)
{
	for (int i = 0; i < bytes; i++) {
		to[i] = (uint8_t)(v >> (8 * i));
	}
}

static inline uint64_t
ufs_encrypt_get(const uint8_t *from, int bytes)
{
	uint64_t v = 0;

	for (int i = bytes; i-- > 0;) {
		v = v << 8 | from[i];
	}
	return v;
}

static inline bool
ufs_encrypt_zeros(const uint8_t *b, size_t bytes)
{
	uint8_t any = 0;

	for (size_t i = 0; i < bytes; i++) {
		any |= b[i];
	}
	return any == 0;
}

static inline uint32_t
ufs_record_crc(const uint8_t *b)
{
	static const uint8_t none[4] = { 0 };
	uint32_t crc = crc32(0, b, UFS_RECORD_CRC);

	crc = crc32(crc, none, sizeof(none));
	return crc32(crc, b + UFS_RECORD_CRC + 4, UFS_ENCRYPT_BLOCK - UFS_RECORD_CRC - 4);
}

static inline void
ufs_record_make(uint8_t *b, uint64_t blocks, const uint8_t *key, uint32_t length)
{
	memset(b, 0, UFS_ENCRYPT_BLOCK);
	memcpy(b, "SCIONKEY", 8);
	ufs_encrypt_put(b + 8, UFS_RECORD_VERSION, 4);
	ufs_encrypt_put(b + 12, UFS_ENCRYPT_BLOCK, 4);
	ufs_encrypt_put(b + 16, blocks, 8);
	ufs_encrypt_put(b + 24, length, 4);
	memcpy(b + UFS_RECORD_KEY, key, length);
	ufs_encrypt_put(b + UFS_RECORD_CRC, ufs_record_crc(b), 4);
}

/* NULL when the record can be used for a partition of this many blocks; the key's length */
static inline const char *
ufs_record_error(const uint8_t *b, uint64_t blocks, uint32_t *length)
{
	*length = (uint32_t)ufs_encrypt_get(b + 24, 4);
	if (memcmp(b, "SCIONKEY", 8) != 0) {
		return "no record of a key";
	}
	if ((uint32_t)ufs_encrypt_get(b + UFS_RECORD_CRC, 4) != ufs_record_crc(b)) {
		return "the record of the key is damaged";
	}
	if (ufs_encrypt_get(b + 8, 4) != UFS_RECORD_VERSION || ufs_encrypt_get(b + 12, 4) != UFS_ENCRYPT_BLOCK) {
		return "a record of a key this kernel does not know";
	}
	if (ufs_encrypt_get(b + 16, 8) != blocks) {
		return "the record is of a partition of another size";
	}
	return *length == 0 || *length > UFS_RECORD_KEY_MAX ? "a record with no key, or one that does not fit" : NULL;
}

static inline void
ufs_witness_make(uint8_t *b)
{
	static const char text[64] = "SCION WITNESS: read this through the key, never without it";

	memset(b, 0, UFS_ENCRYPT_BLOCK);
	memcpy(b, text, sizeof(text));
	for (uint32_t i = 64; i < UFS_ENCRYPT_BLOCK; i++) {
		b[i] = (uint8_t)(i * 7 + 3);
	}
}

/* what is in the partition; nothing written. The key and its length, with UFS_FOUND_RECORD; else why not */
static inline enum ufs_encrypt_found
ufs_encrypt_look(const struct ufs_encrypt_ops *o, uint64_t blocks, struct ufs_encrypt_work *w, uint32_t *length, const char **why)
{
	const char *bad[2];
	uint32_t n[2] = { 0 };
	int use;

	*why = NULL;
	if (blocks < 4 * UFS_ENCRYPT_LOOK) {
		*why = "too small a partition";
		return UFS_FOUND_CLEAR;
	}
	*why = o->read(o->ctx, UFS_ENCRYPT_RECORD(blocks), 2, w->record[0], true);
	if (*why != NULL) {
		return UFS_FOUND_DAMAGED;       /* (not known to be without one) */
	}
	bad[0] = ufs_record_error(w->record[0], blocks, &n[0]);
	bad[1] = ufs_record_error(w->record[1], blocks, &n[1]);
	if (bad[0] == NULL && bad[1] == NULL && memcmp(w->record[0], w->record[1], UFS_ENCRYPT_BLOCK) != 0) {
		*why = "two records, of two keys";
		return UFS_FOUND_DAMAGED;
	}
	if (bad[0] == NULL || bad[1] == NULL) {
		use = bad[0] == NULL ? 0 : 1;
		*length = n[use];
		memcpy(w->key, w->record[use] + UFS_RECORD_KEY, n[use]);
		return UFS_FOUND_RECORD;
	}
	for (int i = 0; i < 2; i++) {
		if (memcmp(w->record[i], "SCIONKEY", 8) == 0) {
			*why = bad[i];
			return UFS_FOUND_DAMAGED;
		}
	}
	*why = o->read(o->ctx, 0, UFS_ENCRYPT_LOOK, w->look, true);
	if (*why == NULL && ufs_encrypt_zeros(w->look, sizeof(w->look))) {
		*why = o->read(o->ctx, blocks - UFS_ENCRYPT_LOOK, UFS_ENCRYPT_LOOK - UFS_ENCRYPT_TAIL, w->look, true);
		if (*why == NULL && ufs_encrypt_zeros(w->look, sizeof(w->look))) {
			*why = o->read(o->ctx, UFS_ENCRYPT_WITNESS(blocks), 1, w->back, true);
			if (*why == NULL && ufs_encrypt_zeros(w->back, sizeof(w->back)) &&
			    ufs_encrypt_zeros(w->record[0], sizeof(w->record))) {
				return UFS_FOUND_NOTHING;
			}
		}
	}
	*why = *why != NULL ? *why : "there is something in the clear in it, and no key";
	return UFS_FOUND_CLEAR;
}

/* a key made, and its record written twice and read back; nothing of the partition's data */
static inline const char *
ufs_encrypt_make(const struct ufs_encrypt_ops *o, uint64_t blocks, struct ufs_encrypt_work *w, uint32_t *length)
{
	const char *why = o->key_make(o->ctx, w->key, sizeof(w->key), length);

	if (why != NULL) {
		return why;
	}
	ufs_record_make(w->record[0], blocks, w->key, *length);
	o->state(o->ctx, UFS_ENCRYPT_CLOSED, true);
	for (int i = 0; i < 2 && why == NULL; i++) {
		why = o->write(o->ctx, UFS_ENCRYPT_RECORD(blocks) + (uint64_t)i, w->record[0]);
	}
	o->state(o->ctx, UFS_ENCRYPT_CLOSED, false);
	for (int i = 0; i < 2 && why == NULL; i++) {
		why = o->read(o->ctx, UFS_ENCRYPT_RECORD(blocks) + (uint64_t)i, 1, w->back, true);
		if (why == NULL && memcmp(w->back, w->record[0], UFS_ENCRYPT_BLOCK) != 0) {
			why = "the record of the key did not come back as it was written";
		}
	}
	return why;
}

/* the key is in the slot: is it the right one, and does the engine encrypt? first: the witness is not written yet */
static inline const char *
ufs_encrypt_prove(const struct ufs_encrypt_ops *o, uint64_t blocks, struct ufs_encrypt_work *w, bool first)
{
	uint64_t at = UFS_ENCRYPT_WITNESS(blocks);
	const char *why = NULL;

	ufs_witness_make(w->witness);
	if (first) {
		o->state(o->ctx, UFS_ENCRYPT_PROVING, true);
		why = o->write(o->ctx, at, w->witness);
	}
	o->state(o->ctx, UFS_ENCRYPT_PROVING, false);
	if (why == NULL) {
		why = o->read(o->ctx, at, 1, w->back, true);
	}
	if (why == NULL && (memcmp(w->back, w->witness, UFS_ENCRYPT_BLOCK) == 0 || ufs_encrypt_zeros(w->back, sizeof(w->back)))) {
		return "the flash holds the witness in the clear, or not at all: the engine does not encrypt";
	}
	if (why == NULL) {
		why = o->read(o->ctx, at, 1, w->back, false);
	}
	if (why == NULL && memcmp(w->back, w->witness, UFS_ENCRYPT_BLOCK) != 0) {
		return "the key does not open the witness: it is not this partition's key";
	}
	return why;
}

/* a partition whose record was found, or one of zeros, opened. NULL: open; else closed, and why */
static inline const char *
ufs_encrypt_open(const struct ufs_encrypt_ops *o, uint64_t blocks, struct ufs_encrypt_work *w)
{
	uint32_t length = 0, wrapped = 0;
	const char *why;
	enum ufs_encrypt_found found = ufs_encrypt_look(o, blocks, w, &length, &why);
	bool first = found == UFS_FOUND_NOTHING;

	if (found == UFS_FOUND_RECORD) {
		/* power lost between the record and the witness: no data has been written yet, and the witness still can be */
		why = o->read(o->ctx, UFS_ENCRYPT_WITNESS(blocks), 1, w->back, true);
		if (why == NULL && ufs_encrypt_zeros(w->back, sizeof(w->back))) {
			why = o->read(o->ctx, 0, UFS_ENCRYPT_LOOK, w->look, true);
			first = why == NULL && ufs_encrypt_zeros(w->look, sizeof(w->look));
			why = why == NULL && !first ? "there is data, and no witness" : why;
		}
	}
	o->state(o->ctx, UFS_ENCRYPT_CLOSED, false);
	if (found == UFS_FOUND_NOTHING) {
		why = ufs_encrypt_make(o, blocks, w, &length);
	}
	if (why == NULL) {
		why = o->key_wrap(o->ctx, w->key, length, w->wrapped, sizeof(w->wrapped), &wrapped);
	}
	if (why == NULL) {
		why = o->slot_set(o->ctx, w->wrapped, wrapped);
	}
	if (why != NULL) {
		return why;
	}
	why = ufs_encrypt_prove(o, blocks, w, first);
	o->state(o->ctx, why == NULL ? UFS_ENCRYPT_OPEN : UFS_ENCRYPT_CLOSED, false);
	if (why != NULL) {
		o->slot_clear(o->ctx);
	}
	return why;
}

/* the keys alone tried: one made, wrapped, put into the slot, the slot emptied. Nothing read, written or kept */
static inline const char *
ufs_encrypt_try(const struct ufs_encrypt_ops *o, struct ufs_encrypt_work *w)
{
	uint32_t length = 0, wrapped = 0;
	const char *why = o->key_make(o->ctx, w->key, sizeof(w->key), &length);

	if (why == NULL) {
		why = o->key_wrap(o->ctx, w->key, length, w->wrapped, sizeof(w->wrapped), &wrapped);
	}
	if (why == NULL) {
		why = o->slot_set(o->ctx, w->wrapped, wrapped);
	}
	if (why == NULL) {
		o->slot_clear(o->ctx);
	}
	return why;
}

#endif /* _HAKIOS_UFS_ENCRYPT_OPEN_H_ */
