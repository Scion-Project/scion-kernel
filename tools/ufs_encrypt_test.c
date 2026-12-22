/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/ufs_encrypt_test.c: the encrypted partition (drivers/storage/ufs/crypto/hakios.ufs_encrypt.h, hakios.ufs_encrypt_open.h)
 * and the check every command passes (hc_command_refusal, hakios.ufshc_upiu.h) on a computer, under the address and
 * undefined-behaviour sanitizers (tools/ufs-encrypt-test.sh).
 *
 *   - the rule: every read and write near and in two partitions, of every length that matters, in every state, in the clear,
 *     right, with another slot, another unit number, or half asked for, against the rule written a second time here, block by
 *     block; and the same with the write guard behind it: encryption never lets a write through that the guard refuses
 *   - the record: every byte of it changed, sizes, versions, lengths
 *   - opening and making, against a model of the flash, of the engine (a cipher that depends on the key and the unit number)
 *     and of the security processor: made on zeros, opened after a restart, data there and not readable without the key;
 *     every call failed in turn; the power lost after, and in the middle of, every write; another phone's key; an engine that
 *     does not encrypt; something in the clear, a damaged record, two records. Whatever happens, the model's own watch:
 *     nothing of the data or the witness is ever written in the clear, no slot but ours is touched, nothing is written
 *     outside the partition, no key is made where there is anything, and what is not open is closed with its slot empty
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hakios.ufshc_upiu.h"

static uint32_t
crc32(uint32_t crc, const void *buf, size_t len)
{
	static uint32_t table[256];
	const uint8_t *p = buf;

	for (uint32_t n = 0; n < 256 && table[1] == 0; n++) {
		table[255 - n] = 255 - n;
		for (int i = 0; i < 8; i++) {
			table[255 - n] = table[255 - n] >> 1 ^ (table[255 - n] & 1 ? 0xedb88320u : 0);
		}
	}
	for (crc = ~crc; len > 0; len--) {
		crc = crc >> 8 ^ table[(crc ^ *p++) & 0xff];
	}
	return ~crc;
}

#include "hakios.ufs_encrypt_open.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL line %d: ", __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } if (getenv("FIRST_FAILURE")) { exit(1); } } } while (0)

#define SLOT    14
#define FIRST   4100u                   /* the partition, inside what the guard lets be written */
#define BLOCKS  80u
#define FLASH   (FIRST + BLOCKS + 20u)

/* ---- the rule ---- */

static const struct ufs_guard guard = {
	.device = NULL, .armed = true, .lun = 0, .unit_blocks = 100000, .usable_first = 6, .usable_last = 99990,
	.allowed_count = 1, .allowed = { { .first = FIRST, .blocks = BLOCKS } },
};

enum kind { K_OUTSIDE, K_DATA, K_WITNESS, K_UNUSED, K_RECORD };

static enum kind
kind_of(const struct ufs_encrypt *k, uint8_t lun, uint64_t lba, uint64_t *at)
{
	for (uint32_t i = 0; i < k->parts && lun == 0; i++) {
		if (lba >= k->part[i].first && lba < k->part[i].first + k->part[i].blocks) {
			*at = lba - k->part[i].first;
			switch (k->part[i].blocks - 1 - *at) {
			case 0: case 1: return K_RECORD;
			case 2: return K_UNUSED;
			case 3: return K_WITNESS;
			default: return K_DATA;
			}
		}
	}
	return K_OUTSIDE;
}

/* may it be sent? asked: anything of encryption is in the command; right: it is the slot and the number of the first block */
static bool
rule(const struct ufs_encrypt *k, uint8_t lun, uint64_t lba, uint32_t blocks, bool write, bool asked, bool right)
{
	uint64_t at = 0, was = 0;
	enum kind kind = kind_of(k, lun, lba, &at);

	for (uint32_t i = 1; i < blocks; i++) {
		if (kind_of(k, lun, lba + i, &was) != kind || (kind != K_OUTSIDE && was != at + i)) {
			return false;
		}
	}
	switch (kind) {
	case K_OUTSIDE:
		return !asked;
	case K_DATA:
		return (k->state == UFS_ENCRYPT_OPEN && right) || (k->state == UFS_ENCRYPT_LOOKING && !write && !asked);
	case K_WITNESS:
		if (!asked) {
			return !write;
		}
		return right && (k->state == UFS_ENCRYPT_OPEN || k->state == UFS_ENCRYPT_PROVING) &&
		       (!write || (k->making && k->state == UFS_ENCRYPT_PROVING));
	case K_RECORD:
		return !asked && (!write || (k->making && k->state == UFS_ENCRYPT_CLOSED));
	default:
		return false;
	}
}

static void
test_rule(void)
{
	static const uint32_t lengths[] = { 1, 2, 3, 4, 5, 16, 75, 76, 77, 80, 81, 200, 70000 };
	struct ufs_encrypt k = { .lun = 0, .slot = SLOT, .parts = 2,
		.part = { { FIRST, BLOCKS }, { FIRST + 200, 64 } } };
	struct hc_policy p = { .read_luns = 3, .control = true, .guard = &guard, .encrypt = &k };
	unsigned long passed = 0;

	for (int n = 0; n < 4 * 2 * 3 * 2; n++) {
		uint8_t lun = n & 1;
		bool write;

		k.state = (enum ufs_encrypt_state)(n >> 1 & 3);
		k.making = (n >> 3) % 2 != 0;
		k.parts = n >= 32 ? 0 : n >= 16 ? 1 : 2;
		for (uint64_t lba = FIRST - 90; lba < FIRST + 280; lba++) {
			uint64_t in = (lba - (FIRST - 90)) % 200;

			/* every block near an edge of either partition; of the rest, one in nine */
			if (lba % 9 != 0 && (in < 85 || in > 95) && (in < 160 || in > 175) && lba < FIRST + 255) {
				continue;
			}
			for (size_t l = 0; l < sizeof(lengths) / sizeof(lengths[0]) * 2; l++) {
				struct hc_cmd c, clear;
				uint64_t at = 0;
				uint32_t blocks = lengths[l / 2];
				enum kind kind = kind_of(&k, lun, lba, &at);

				write = l & 1;
				hc_make_rw(&clear, lun, 3, lba, blocks, write);
				for (int v = 0; v < 8; v++) {
					bool right = v == 1 && kind != K_OUTSIDE, may;

					c = clear;
					if (v != 0) {
						c.dw0 |= UTRD_CE | SLOT;
						c.unit = at;
					}
					switch (v) {
					case 2: c.dw0 ^= 1; break;                      /* slot 15 */
					case 3: c.dw0 &= ~UTRD_CCI_MASK; break;         /* slot 0 */
					case 4: c.unit++; break;
					case 5: c.dw0 &= ~UTRD_CE; break;               /* a slot, and no encryption */
					case 6: c.unit |= 1ull << 32; break;
					case 7: c.dw0 = clear.dw0; c.unit = 7; break;   /* a number alone */
					default: break;
					}
					may = rule(&k, lun, lba, blocks, write, v != 0, right);
					CHECK((ufs_encrypt_refusal(&k, c.upiu, c.dw0, c.unit) == NULL) == may,
					    "state %d making %d: %s LUN %u %llu + %u, way %d: %s", k.state, k.making, write ? "write" : "read", lun,
					    (unsigned long long)lba, blocks, v, may ? "refused" : "let through");
					/* the guard still stands behind it */
					CHECK((hc_command_refusal(&c, &p) == NULL) == (may && hc_refusal(clear.upiu, clear.dw0, &p, false) == NULL),
					    "with the guard: state %d: %s %llu + %u, way %d", k.state, write ? "write" : "read", (unsigned long long)lba, blocks, v);
					passed += may;
				}
				/* what the driver itself makes of a clear command */
				c = clear;
				ufs_encrypt_apply(&k, c.upiu, &c.dw0, &c.unit);
				CHECK(memcmp(c.upiu, clear.upiu, sizeof(c.upiu)) == 0, "the command itself changed");
				if (c.dw0 != clear.dw0 || c.unit != 0) {
					CHECK((kind == K_DATA && k.state == UFS_ENCRYPT_OPEN) || (kind == K_WITNESS && k.state >= UFS_ENCRYPT_PROVING),
					    "encrypted where nothing is");
					CHECK(c.dw0 == (clear.dw0 | 0x80000eu) && c.unit == at, "the wrong slot or number");
				} else {
					CHECK(!((kind == K_DATA && k.state == UFS_ENCRYPT_OPEN) || (kind == K_WITNESS && k.state >= UFS_ENCRYPT_PROVING)),
					    "left in the clear");
				}
			}
		}
	}
	CHECK(passed > 10000, "hardly anything passes");
	/* a controller that encrypts nothing, and commands that are no reads and writes */
	{
		struct hc_cmd c;

		p.encrypt = NULL;
		hc_make_rw(&c, 0, 3, 50, 1, false);
		CHECK(hc_command_refusal(&c, &p) == NULL, "a clear read, no encryption");
		c.unit = 1;
		CHECK(hc_command_refusal(&c, &p) != NULL, "a unit number, no encryption");
		c.unit = 0;
		c.dw0 |= UTRD_CE | SLOT;
		CHECK(hc_command_refusal(&c, &p) != NULL, "encryption asked for, and there is none");
		ufs_encrypt_apply(NULL, c.upiu, &c.dw0, &c.unit);
		k.parts = 1;
		k.state = UFS_ENCRYPT_OPEN;
		p.encrypt = &k;
		hc_make_tur(&c, 0, 3);
		CHECK(hc_command_refusal(&c, &p) == NULL, "TEST UNIT READY");
		c.dw0 |= UTRD_CE | SLOT;
		CHECK(hc_command_refusal(&c, &p) != NULL, "TEST UNIT READY, encrypted");
		/* the end of the 64-bit block space */
		hc_make_rw(&c, 0, 3, UINT64_MAX - 3, 70000, true);
		CHECK(ufs_encrypt_refusal(&k, c.upiu, c.dw0, 0) == NULL, "far outside");
		k.state = UFS_ENCRYPT_LOOKING;
		hc_make_rw(&c, 0, 3, FIRST, 0, false);
		CHECK(ufs_encrypt_refusal(&k, c.upiu, c.dw0, 0) != NULL, "no blocks at all, in it");
		hc_make_rw(&c, 0, 3, 0, 0xffffffffu, false);
		CHECK(ufs_encrypt_refusal(&k, c.upiu, c.dw0, 0) != NULL, "all of it");
	}
}

/* ---- the model ---- */

#define KEY_LENGTH      96u
#define NO_CUT          1000000

static struct {
	uint8_t flash[FLASH][UFS_ENCRYPT_BLOCK];
	struct ufs_encrypt k;
	uint32_t phone, boot, keys;             /* who wraps; how many keys were made */
	uint32_t slot_key;                      /* the key in our slot; 0: empty */
	uint32_t calls, fail_at;                /* the call that fails */
	uint32_t writes, cut_at;                /* the write the power is lost at ... */
	uint32_t torn;                          /* ... after this many bytes of it */
	uint32_t lost_at;                       /* the write that is answered as done, and was not */
	bool off, plain, stuck;                 /* no power; an engine that does not encrypt; one that gives zeros */
	bool making_clean;                      /* the flash was all zeros when a key was made */
	char order[64];                         /* what was asked, a letter each */
} m;

static void
said(char what)
{
	size_t n = strlen(m.order);

	if (n + 1 < sizeof(m.order)) {
		m.order[n] = what;
	}
}

static bool
fails(void)
{
	return m.off || ++m.calls == m.fail_at;
}

static void
cipher(uint8_t *b, uint32_t key, uint64_t unit)
{
	uint64_t x = 0x9e3779b97f4a7c15ull * (key + 1) + 0xd1342543de82ef95ull * (unit + 1);

	for (uint32_t i = 0; i < UFS_ENCRYPT_BLOCK && !m.plain; i++) {
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		b[i] ^= (uint8_t)(x >> 24);
	}
}

/* one command, as the driver sends it: judged, then done by the model of the host and the flash */
static const char *
send(uint64_t at, uint32_t blocks, uint8_t *to, const uint8_t *from, bool clear)
{
	struct hc_policy p = { .read_luns = 1, .control = true, .guard = &guard, .encrypt = &m.k };
	struct hc_cmd c;
	const char *why;

	hc_make_rw(&c, 0, 3, FIRST + at, blocks, from != NULL);
	if (from != NULL) {
		hc_make_fua(&c);
	}
	if (!clear) {
		ufs_encrypt_apply(&m.k, c.upiu, &c.dw0, &c.unit);
	}
	why = hc_command_refusal(&c, &p);
	if (why != NULL) {
		return why;
	}
	if (fails()) {
		return "the flash failed";
	}
	CHECK(at + blocks <= BLOCKS, "outside the partition");
	CHECK((c.dw0 & UTRD_CE) == 0 || ((c.dw0 & UTRD_CCI_MASK) == SLOT && m.slot_key != 0), "a slot that has no key of ours");
	if (from != NULL) {
		uint8_t b[UFS_ENCRYPT_BLOCK];
		bool cut = m.writes == m.cut_at, lost = m.writes == m.lost_at;

		m.writes++;

		CHECK(blocks == 1, "one block a write");
		CHECK((c.dw0 & UTRD_CE) != 0 || at >= BLOCKS - 2, "block %llu written in the clear", (unsigned long long)at);
		memcpy(b, from, sizeof(b));
		if (c.dw0 & UTRD_CE) {
			cipher(b, m.slot_key, c.unit);
		}
		memcpy(m.flash[FIRST + at], b, lost ? 0 : cut ? m.torn : sizeof(b));
		m.off = m.off || cut;
		return m.off ? "the power went" : NULL;
	}
	for (uint32_t i = 0; i < blocks; i++) {
		memcpy(to + i * UFS_ENCRYPT_BLOCK, m.flash[FIRST + at + i], UFS_ENCRYPT_BLOCK);
		if (c.dw0 & UTRD_CE) {
			cipher(to + i * UFS_ENCRYPT_BLOCK, m.slot_key, c.unit + i);
		}
		if (m.stuck) {
			memset(to + i * UFS_ENCRYPT_BLOCK, 0, UFS_ENCRYPT_BLOCK);
		}
	}
	return NULL;
}

static const char *
do_read(void *ctx, uint64_t at, uint32_t blocks, uint8_t *to, bool clear)
{
	CHECK(ctx == &m && !m.k.making, "a read while the partition's end may still be written");
	return send(at, blocks, to, NULL, clear);
}

static const char *
do_write(void *ctx, uint64_t at, const uint8_t *from)
{
	CHECK(ctx == &m, "the context");
	said(at == BLOCKS - 4 ? 'w' : 'r');
	return send(at, 1, NULL, from, false);
}

/* a key: who wrapped it (the phone, or its boot), which it is, and a pattern */
static void
blob(uint8_t *b, uint32_t by, uint32_t key)
{
	for (uint32_t i = 0; i < KEY_LENGTH; i++) {
		b[i] = (uint8_t)(i * 5 + key);
	}
	ufs_encrypt_put(b, by, 4);
	ufs_encrypt_put(b + 4, key, 4);
}

static uint32_t
unblob(const uint8_t *b, uint32_t length, uint32_t by)
{
	uint8_t want[KEY_LENGTH];
	uint32_t key = (uint32_t)ufs_encrypt_get(b + 4, 4);

	if (length != KEY_LENGTH) {
		return 0;
	}
	blob(want, by, key);
	return memcmp(want, b, KEY_LENGTH) == 0 ? key : 0;
}

static const char *
do_key_make(void *ctx, uint8_t *key, uint32_t size, uint32_t *length)
{
	CHECK(ctx == &m && size >= KEY_LENGTH, "room for the key");
	said('m');
	if (fails()) {
		return "no key";
	}
	m.making_clean = true;
	for (uint64_t at = 0; at < BLOCKS; at++) {
		m.making_clean = m.making_clean && ufs_encrypt_zeros(m.flash[FIRST + at], UFS_ENCRYPT_BLOCK);
	}
	m.keys++;
	blob(key, m.phone, 100 * m.phone + m.keys);
	*length = KEY_LENGTH;
	return NULL;
}

static const char *
do_key_wrap(void *ctx, const uint8_t *key, uint32_t key_length, uint8_t *wrapped, uint32_t size, uint32_t *length)
{
	uint32_t is = unblob(key, key_length, m.phone);

	CHECK(ctx == &m && size >= KEY_LENGTH, "room for the wrapped key");
	said('k');
	if (fails() || is == 0) {
		return "the key is refused";
	}
	blob(wrapped, 1000 + m.boot, is);
	*length = KEY_LENGTH;
	return NULL;
}

static const char *
do_slot_set(void *ctx, const uint8_t *wrapped, uint32_t length)
{
	uint32_t is = unblob(wrapped, length, 1000 + m.boot);

	CHECK(ctx == &m && m.k.state < UFS_ENCRYPT_PROVING && !m.k.making, "the slot changed while something may go through it");
	said('s');
	m.slot_key = 0;
	if (fails() || is == 0) {
		return "the slot takes no such key";
	}
	m.slot_key = is;
	return NULL;
}

static void
do_slot_clear(void *ctx)
{
	CHECK(ctx == &m && m.k.state < UFS_ENCRYPT_PROVING, "the slot emptied while something may go through it");
	said('c');
	m.slot_key = 0;
}

static void
do_state(void *ctx, enum ufs_encrypt_state state, bool making)
{
	CHECK(ctx == &m && (state != UFS_ENCRYPT_OPEN || (m.slot_key != 0 && !making)), "opened without a key");
	m.k.state = state;
	m.k.making = making;
}

static const struct ufs_encrypt_ops ops = {
	do_read, do_write, do_key_make, do_key_wrap, do_slot_set, do_slot_clear, do_state, &m,
};
static struct ufs_encrypt_work work;

/* the phone started again: what was in memory and in the slot is gone */
static void
restart(void)
{
	m.boot++;
	m.off = m.plain = m.stuck = false;
	m.slot_key = m.calls = m.fail_at = m.writes = 0;
	m.cut_at = m.lost_at = NO_CUT;
	m.torn = UFS_ENCRYPT_BLOCK;
	memset(m.order, 0, sizeof(m.order));
	memset(&work, 0xa5, sizeof(work));
	m.k = (struct ufs_encrypt){ .state = UFS_ENCRYPT_LOOKING, .lun = 0, .slot = SLOT, .parts = 1, .part = { { FIRST, BLOCKS } } };
}

static void
fresh(void)
{
	memset(&m, 0, sizeof(m));
	m.phone = 1;
	for (uint32_t i = 0; i < FLASH; i++) {
		memset(m.flash[i], i < FIRST || i >= FIRST + BLOCKS ? 0x5a : 0, UFS_ENCRYPT_BLOCK);
	}
	restart();
}

/* opened: NULL and open with a key in the slot; or a sentence, closed, the slot empty, and nothing of it to be read or written */
static const char *
open_it(void)
{
	uint8_t b[UFS_ENCRYPT_BLOCK] = { 1 };
	const char *why = ufs_encrypt_open(&ops, BLOCKS, &work);

	CHECK((why == NULL) == (m.k.state == UFS_ENCRYPT_OPEN) && !m.k.making, "%s, and the state is %d", why != NULL ? why : "opened", m.k.state);
	CHECK((why == NULL) == (m.slot_key != 0), "%s, and the slot is %s", why != NULL ? why : "opened", m.slot_key ? "full" : "empty");
	CHECK(m.keys == 0 || m.making_clean, "a key made over something");
	for (uint32_t i = 0; i < FLASH; i++) {
		if (i < FIRST || i >= FIRST + BLOCKS) {
			CHECK(m.flash[i][0] == 0x5a && memcmp(m.flash[i], m.flash[i] + 1, UFS_ENCRYPT_BLOCK - 1) == 0, "block %u outside changed", i);
		}
	}
	m.off = false;
	m.fail_at = 0;
	m.cut_at = m.lost_at = NO_CUT;
	if (why != NULL) {
		CHECK(send(5, 1, b, NULL, false) != NULL && send(5, 1, b, NULL, true) != NULL && send(5, 1, NULL, b, false) != NULL &&
		    send(5, 1, NULL, b, true) != NULL && send(BLOCKS - 2, 1, NULL, b, false) != NULL &&
		    send(BLOCKS - 4, 1, NULL, b, true) != NULL, "closed, and read or written all the same");
	} else {
		CHECK(send(5, 1, b, NULL, true) != NULL && send(5, 1, NULL, b, true) != NULL && send(BLOCKS - 2, 1, NULL, b, false) != NULL &&
		    send(BLOCKS - 4, 1, NULL, b, false) != NULL, "open, and something of it in the clear or its end written");
	}
	return why;
}

static void
data(uint8_t *b, uint64_t at)
{
	for (uint32_t i = 0; i < UFS_ENCRYPT_BLOCK; i++) {
		b[i] = (uint8_t)(i + at * 3 + 1);
	}
}

static void
put_data(void)
{
	uint8_t b[UFS_ENCRYPT_BLOCK];

	for (uint64_t at = 0; at < BLOCKS - UFS_ENCRYPT_TAIL; at++) {
		data(b, at);
		CHECK(send(at, 1, NULL, b, false) == NULL, "a write of block %llu", (unsigned long long)at);
		CHECK(memcmp(m.flash[FIRST + at], b, sizeof(b)) != 0, "block %llu is in the clear on the flash", (unsigned long long)at);
	}
}

static bool
data_there(void)
{
	static uint8_t all[BLOCKS][UFS_ENCRYPT_BLOCK];
	uint8_t b[UFS_ENCRYPT_BLOCK];
	bool good = send(0, BLOCKS - UFS_ENCRYPT_TAIL, all[0], NULL, false) == NULL;

	for (uint64_t at = 0; at < BLOCKS - UFS_ENCRYPT_TAIL && good; at++) {
		data(b, at);
		good = memcmp(all[at], b, sizeof(b)) == 0;
	}
	return good;
}

static void
test_open(void)
{
	static uint8_t kept[FLASH][UFS_ENCRYPT_BLOCK];
	const char *why;
	uint32_t calls, writes;

	/* made, written, and opened again after a restart; one key ever */
	fresh();
	why = open_it();
	CHECK(why == NULL, "made: %s", why);
	CHECK(strcmp(m.order, "mrrksw") == 0, "the order of the steps: %s", m.order);
	calls = m.calls;
	writes = m.writes;
	put_data();
	CHECK(data_there(), "the data, at once");
	for (int i = 0; i < 3; i++) {
		restart();
		why = open_it();
		CHECK(why == NULL && data_there(), "opened again: %s", why != NULL ? why : "other data");
		CHECK(strcmp(m.order, "ks") == 0 && m.writes == 0 && m.keys == 1, "opened again writes nothing: %s", m.order);
	}
	memcpy(kept, m.flash, sizeof(kept));

	/* every call failed in turn, on a new partition and on one with data; then everything well again */
	for (uint32_t i = 1; i <= calls + 1; i++) {
		fresh();
		m.fail_at = i;
		why = open_it();
		CHECK((why == NULL) == (i > calls), "call %u failed: %s", i, why != NULL ? why : "opened");
		restart();
		why = open_it();
		CHECK(why == NULL, "after call %u failed: %s", i, why);
	}
	for (uint32_t i = 1; i < 20; i++) {
		memcpy(m.flash, kept, sizeof(kept));
		m.keys = 1;
		restart();
		m.fail_at = i;
		why = open_it();
		CHECK(m.calls >= i || why == NULL, "nothing failed: %s", why);
		CHECK(memcmp(m.flash, kept, sizeof(kept)) == 0 && m.keys == 1, "a failure wrote something, or made a key");
		restart();
		CHECK(open_it() == NULL && data_there(), "the data after call %u failed", i);
	}
	/* the power lost at every write: the block whole, not at all, or half there. Then: opened, or closed; never a second key where a record is */
	for (uint32_t i = 0; i < writes; i++) {
		static const uint32_t torn[] = { UFS_ENCRYPT_BLOCK, 0, 100, 2048 };

		for (uint32_t t = 0; t < 4; t++) {
			fresh();
			m.cut_at = i;
			m.torn = torn[t];
			why = open_it();
			CHECK(why != NULL, "the power went, and it opened");
			restart();
			why = open_it();
			/*
			 * The first record cut within its key, or the witness cut: closed until somebody zeroes it, and no data is lost,
			 * for none was written. (The rest of a record is zeros, as the flash was: cut there it is whole.)
			 */
			CHECK((why == NULL) == (t < 2 || i == 1 || (i == 0 && t == 3)), "the power lost at write %u, %u bytes: %s", i, torn[t], why != NULL ? why : "opened");
			CHECK(m.keys == (i == 0 && t == 1 ? 2u : 1u), "write %u, %u bytes: %u keys made", i, torn[t], m.keys);
			if (why == NULL) {
				put_data();
				restart();
				CHECK(open_it() == NULL && data_there(), "the data after that");
			}
		}
	}

	/* a write answered as done that never reached the flash */
	for (uint32_t i = 0; i < writes; i++) {
		fresh();
		m.lost_at = i;
		CHECK(open_it() != NULL, "write %u was lost, and it opened", i);
	}

	/* another phone; a record of another partition's size; the engine not encrypting, or answering zeros */
	memcpy(m.flash, kept, sizeof(kept));
	m.keys = 1;
	restart();
	m.phone = 2;
	CHECK(open_it() != NULL && m.keys == 1, "another phone's key opened it");
	m.phone = 1;
	for (int i = 0; i < 2; i++) {
		fresh();
		m.plain = i == 0;
		m.stuck = i == 1;
		CHECK(open_it() != NULL, "made with an engine that does not work");
	}
	memcpy(m.flash, kept, sizeof(kept));
	restart();
	m.plain = true;
	CHECK(open_it() != NULL, "opened with an engine that does not encrypt");

	/* the witness gone, with data there; another key's witness */
	memcpy(m.flash, kept, sizeof(kept));
	restart();
	memset(m.flash[FIRST + BLOCKS - 4], 0, UFS_ENCRYPT_BLOCK);
	CHECK(open_it() != NULL && m.writes == 0, "data and no witness, opened");
	m.flash[FIRST + BLOCKS - 4][9] = 1;
	restart();
	CHECK(open_it() != NULL && m.writes == 0, "a wrong witness, opened");

	/* one record lost or damaged: the other is used; both: closed. Never a new key */
	for (int which = 0; which < 3; which++) {
		for (int how = 0; how < 3; how++) {
			memcpy(m.flash, kept, sizeof(kept));
			m.keys = 1;
			restart();
			for (int i = 0; i < 2; i++) {
				uint8_t *r = m.flash[FIRST + BLOCKS - 2 + i];

				if (which == i || which == 2) {
					how == 0 ? (void)memset(r, 0, UFS_ENCRYPT_BLOCK) : (void)(r[how == 1 ? 70 : 3] ^= 4);
				}
			}
			why = open_it();
			CHECK((why == NULL) == (which != 2) && m.writes == 0 && m.keys == 1, "record %d damaged (%d): %s", which, how, why != NULL ? why : "opened");
		}
	}
	/* two good records that are not the same */
	memcpy(m.flash, kept, sizeof(kept));
	restart();
	{
		uint8_t other[KEY_LENGTH];

		blob(other, m.phone, 777);
		ufs_record_make(m.flash[FIRST + BLOCKS - 1], BLOCKS, other, KEY_LENGTH);
		CHECK(open_it() != NULL && m.writes == 0, "two keys, and one was taken");
	}
	/* anything at all in the clear at either end: no key is made over it */
	for (uint32_t at = 0; at < BLOCKS; at++) {
		if (at < UFS_ENCRYPT_LOOK || at >= BLOCKS - UFS_ENCRYPT_LOOK) {
			for (int end = 0; end < 2 && at != BLOCKS - 3; end++) {
				fresh();
				m.flash[FIRST + at][end ? UFS_ENCRYPT_BLOCK - 1 : 0] = 1;
				CHECK(open_it() != NULL && m.keys == 0 && m.writes == 0, "a key made over block %u", at);
			}
		}
	}
	/* too small a partition */
	fresh();
	CHECK(ufs_encrypt_open(&ops, 63, &work) != NULL && m.keys == 0 && m.writes == 0, "a partition of 63 blocks");
}

/* what is found, where nothing is to be encrypted */
static void
test_look(void)
{
	uint32_t length = 0;
	const char *why;

	fresh();
	CHECK(ufs_encrypt_look(&ops, BLOCKS, &work, &length, &why) == UFS_FOUND_NOTHING && why == NULL, "zeros");
	m.flash[FIRST][0] = 1;
	CHECK(ufs_encrypt_look(&ops, BLOCKS, &work, &length, &why) == UFS_FOUND_CLEAR && why != NULL, "a file system in the clear");
	m.fail_at = m.calls + 1;
	CHECK(ufs_encrypt_look(&ops, BLOCKS, &work, &length, &why) == UFS_FOUND_DAMAGED, "a record that cannot be read is no clear partition");
	m.fail_at = 0;
	blob(work.wrapped, 1, 5);
	ufs_record_make(m.flash[FIRST + BLOCKS - 1], BLOCKS, work.wrapped, KEY_LENGTH);
	CHECK(ufs_encrypt_look(&ops, BLOCKS, &work, &length, &why) == UFS_FOUND_RECORD && why == NULL && length == KEY_LENGTH &&
	    memcmp(work.key, work.wrapped, KEY_LENGTH) == 0, "the second record alone");
	m.flash[FIRST + BLOCKS - 1][100] ^= 1;
	CHECK(ufs_encrypt_look(&ops, BLOCKS, &work, &length, &why) == UFS_FOUND_DAMAGED && why != NULL, "a damaged record");
	CHECK(m.writes == 0 && m.keys == 0, "a look wrote");
}

static void
test_record(void)
{
	static uint8_t key[UFS_RECORD_KEY_MAX + 1], b[UFS_ENCRYPT_BLOCK];
	uint32_t length;

	for (uint32_t i = 0; i < sizeof(key); i++) {
		key[i] = (uint8_t)(i * 11 + 1);
	}
	ufs_record_make(b, 0x1122334455ull, key, UFS_RECORD_KEY_MAX);
	CHECK(ufs_record_error(b, 0x1122334455ull, &length) == NULL && length == UFS_RECORD_KEY_MAX, "the longest key");
	ufs_record_make(b, 0x1122334455ull, key, 200);
	CHECK(ufs_record_error(b, 0x1122334455ull, &length) == NULL && length == 200, "a record");
	CHECK(memcmp(b, "SCIONKEY\1\0\0\0\0\x10\0\0\x55\x44\x33\x22\x11\0\0\0\xc8\0\0\0", 28) == 0 && memcmp(b + 64, key, 200) == 0 &&
	    ufs_encrypt_zeros(b + 32, 32) && ufs_encrypt_zeros(b + 264, sizeof(b) - 264), "its bytes");
	CHECK(ufs_record_error(b, 0x1122334454ull, &length) != NULL, "another size");
	for (uint32_t i = 0; i < sizeof(b); i += i < 300 ? 1 : 31) {
		b[i] ^= 0x10;
		CHECK(ufs_record_error(b, 0x1122334455ull, &length) != NULL, "byte %u changed", i);
		b[i] ^= 0x10;
	}
	for (int i = 0; i < 4; i++) {
		/* the sum right, the contents not to be used */
		static const struct { uint32_t at, value; } bad[] = { { 8, 2 }, { 12, 512 }, { 24, 0 }, { 24, UFS_RECORD_KEY_MAX + 1 } };

		ufs_record_make(b, 9, key, 200);
		ufs_encrypt_put(b + bad[i].at, bad[i].value, 4);
		ufs_encrypt_put(b + UFS_RECORD_CRC, ufs_record_crc(b), 4);
		CHECK(ufs_record_error(b, 9, &length) != NULL, "field %u is %u", bad[i].at, bad[i].value);
	}
}

/* step 3: the keys and the slot, and never the flash */
static void
test_try(void)
{
	for (uint32_t i = 0; i < 4; i++) {
		const char *why;

		fresh();
		m.fail_at = i;
		why = ufs_encrypt_try(&ops, &work);
		CHECK((why == NULL) == (i == 0) && m.slot_key == 0 && m.writes == 0, "call %u: %s", i, why != NULL ? why : "done");
		CHECK(i != 0 || strcmp(m.order, "mksc") == 0, "the order: %s", m.order);
	}
}

int
main(void)
{
	test_record();
	test_look();
	test_open();
	test_try();
	test_rule();                    /* (the long one) */
	printf("ufs_encrypt_test: %lu checks, %lu failed\n", checks, failures);
	return failures != 0;
}
