/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufshc_crypto.h: a UFS host's inline encryption (UFSHCI, JESD223) in plain C: what the host says it can do, the
 * word that turns a key slot's configuration on, and the fields that send one request through a slot. No register is
 * touched here; tools/ufs-crypto-test.sh runs it on a computer. hakios.ufshc_crypto.c says the capabilities in the log.
 *
 * NOTHING IN THE KERNEL ENCRYPTS YET: ufshc_crypto_slot_word and ufshc_crypto_request have no caller, and hc_refusal
 * (hakios.ufshc_upiu.h) refuses every descriptor that asks for encryption. On the Pixel 10 a key reaches a slot only
 * through Google's security processor (docs/pixel10-bringup.md, "Inline encryption").
 */
#ifndef _HAKIOS_UFSHC_CRYPTO_H_
#define _HAKIOS_UFSHC_CRYPTO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UFSHC_CAP_CRYPTO        (1u << 28)      /* CAP: the registers below exist */
#define UFSHC_CCAP              0x100           /* 7:0 capabilities, 15:8 slots less one, 31:24 the slots' offset / 0x100 */
#define UFSHC_CRYPTOCAP(n)      (0x104 + 4 * (n))
#define UFSHC_CRYPTOCAP_MAX     16              /* capabilities kept; a host that says more is not believed */

/* the request descriptor's first word: encrypt, and the slot */
#define UTRD_CE                 (1u << 23)
#define UTRD_CCI_MASK           0xffu

#define UFSHC_CRYPTO_AES_XTS    0
#define UFSHC_CRYPTO_KEY_256    3
#define UFSHC_CRYPTO_UNIT       512             /* data unit sizes are counted in these, one bit each */
#define UFSHC_CRYPTO_CFG_ON     (1u << 31)

struct ufshc_crypto_caps {
	uint32_t count, slots;
	uint32_t slots_at;                      /* the slots' registers: known, never read here (they can be another system's) */
	struct {
		uint8_t algorithm, units, key;  /* units: bit n is 512 << n bytes */
	} cap[UFSHC_CRYPTOCAP_MAX];
};

/* CCAP: NULL when it can be believed, else why not */
static inline const char *
ufshc_crypto_ccap(struct ufshc_crypto_caps *c, uint32_t ccap)
{
	c->count = ccap & 0xff;
	c->slots = ((ccap >> 8) & 0xff) + 1;
	c->slots_at = (ccap >> 24) * 0x100;
	if (c->count == 0) {
		return "no capability listed";
	}
	if (c->count > UFSHC_CRYPTOCAP_MAX) {
		return "more capabilities than this driver keeps";
	}
	if (c->slots_at < (uint32_t)UFSHC_CRYPTOCAP(c->count)) {
		return "the slots' registers are over the capabilities";
	}
	return NULL;
}

static inline void
ufshc_crypto_cap(struct ufshc_crypto_caps *c, uint32_t n, uint32_t reg)
{
	c->cap[n].algorithm = (uint8_t)reg;
	c->cap[n].units = (uint8_t)(reg >> 8);
	c->cap[n].key = (uint8_t)(reg >> 16);
}

static inline const char *
ufshc_crypto_algorithm(uint8_t algorithm)
{
	static const char *const name[] = { "AES-XTS", "BitLocker AES-CBC", "AES-ECB", "ESSIV AES-CBC" };

	return algorithm < sizeof(name) / sizeof(name[0]) ? name[algorithm] : "an unknown algorithm";
}

/* 0: not one of the standard's */
static inline uint32_t
ufshc_crypto_key_bits(uint8_t key)
{
	static const uint16_t bits[] = { 0, 128, 192, 256, 512 };

	return key < sizeof(bits) / sizeof(bits[0]) ? bits[key] : 0;
}

/* a data unit's size as the registers give it: one bit; 0: not a size there is */
static inline uint8_t
ufshc_crypto_unit_bit(uint32_t bytes)
{
	uint32_t n = bytes / UFSHC_CRYPTO_UNIT;

	return bytes % UFSHC_CRYPTO_UNIT == 0 && n < 0x100 && (n & (n - 1)) == 0 ? (uint8_t)n : 0;
}

/* the capability that does AES-256-XTS on data units of this many bytes; -1: none */
static inline int
ufshc_crypto_find(const struct ufshc_crypto_caps *c, uint32_t bytes)
{
	uint8_t unit = ufshc_crypto_unit_bit(bytes);

	for (uint32_t i = 0; i < c->count && i < UFSHC_CRYPTOCAP_MAX; i++) {
		if (c->cap[i].algorithm == UFSHC_CRYPTO_AES_XTS && c->cap[i].key == UFSHC_CRYPTO_KEY_256 &&
		    (c->cap[i].units & unit) != 0) {
			return (int)i;
		}
	}
	return -1;
}

/* the word that turns a slot's configuration on, for the capability ufshc_crypto_find gave; 0 (off): refused */
static inline uint32_t
ufshc_crypto_slot_word(const struct ufshc_crypto_caps *c, int cap, uint32_t bytes)
{
	uint8_t unit = ufshc_crypto_unit_bit(bytes);

	if (cap < 0 || (uint32_t)cap >= c->count || cap >= UFSHC_CRYPTOCAP_MAX || (c->cap[cap].units & unit) == 0) {
		return 0;
	}
	return UFSHC_CRYPTO_CFG_ON | (uint32_t)cap << 8 | unit;
}

/*
 * One request through a slot: the data unit number of its first byte into the descriptor's words 1 and 3, encryption and
 * the slot into word 0. false, and nothing changed: no such slot, or the words are in use already.
 */
static inline bool
ufshc_crypto_request(uint32_t utrd[4], const struct ufshc_crypto_caps *c, uint32_t slot, uint64_t unit)
{
	if (slot >= c->slots || (utrd[0] & (UTRD_CE | UTRD_CCI_MASK)) != 0 || utrd[1] != 0 || utrd[3] != 0) {
		return false;
	}
	utrd[0] |= UTRD_CE | slot;
	utrd[1] = (uint32_t)unit;
	utrd[3] = (uint32_t)(unit >> 32);
	return true;
}

#endif /* _HAKIOS_UFSHC_CRYPTO_H_ */
