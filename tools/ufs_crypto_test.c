/* SPDX-License-Identifier: MIT-0 */
/*
 * A UFS host's inline encryption on this machine (drivers/storage/ufs/crypto/hakios.ufshc_crypto.h): the capability registers
 * read back field by field, the word of a slot and the fields of a request against the standard's layout, and what is
 * refused. Built and run by tools/ufs-crypto-test.sh, which also shows that broken copies of the header fail.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.ufshc_crypto.h"

static unsigned long checks, failed;

static void
check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		failed++;
		printf("FAIL: %s\n", what);
	}
}

/* the Tensor G5's registers at their reset values, as Google's register list gives them */
#define G5_CCAP         0x05003f02u
#define G5_CRYPTOCAP    0x00037f00u

static struct ufshc_crypto_caps
g5(void)
{
	struct ufshc_crypto_caps c;

	memset(&c, 0xa5, sizeof(c));
	check(ufshc_crypto_ccap(&c, G5_CCAP) == NULL, "the G5's CCAP is believed");
	ufshc_crypto_cap(&c, 0, G5_CRYPTOCAP);
	ufshc_crypto_cap(&c, 1, G5_CRYPTOCAP);
	return c;
}

static void
capability_tests(void)
{
	struct ufshc_crypto_caps c = g5();

	check(c.count == 2 && c.slots == 64 && c.slots_at == 0x500, "the G5's CCAP: 2 capabilities, 64 slots at 0x500");
	check(c.cap[0].algorithm == 0 && c.cap[0].units == 0x7f && c.cap[0].key == 3, "the G5's CRYPTOCAP");
	check(UFSHC_CRYPTOCAP(0) == 0x104 && UFSHC_CRYPTOCAP(1) == 0x108, "where the capabilities are");
	for (uint32_t n = 0; n < 256; n++) {
		for (uint32_t at = 0; at < 256; at++) {
			struct ufshc_crypto_caps d;
			int good = n >= 1 && n <= 16 && at * 0x100 >= 0x104 + 4 * n;

			check((ufshc_crypto_ccap(&d, at << 24 | 0x00ff0000 | 7 << 8 | n) == NULL) == good, "every count and offset");
			check(d.slots == 8 && d.slots_at == at * 0x100, "the slots, whatever is reserved");
		}
	}
	for (uint32_t bit = 0; bit < 24; bit++) {
		ufshc_crypto_cap(&c, 0, 1u << bit | 0xff000000u);
		check((c.cap[0].algorithm | (uint32_t)c.cap[0].units << 8 | (uint32_t)c.cap[0].key << 16) == 1u << bit, "each bit of a capability in its field");
	}
	check(strcmp(ufshc_crypto_algorithm(0), "AES-XTS") == 0 && strcmp(ufshc_crypto_algorithm(3), "ESSIV AES-CBC") == 0, "names");
	check(ufshc_crypto_key_bits(1) == 128 && ufshc_crypto_key_bits(2) == 192 && ufshc_crypto_key_bits(3) == 256 && ufshc_crypto_key_bits(4) == 512, "key sizes");
	for (int i = 0; i < 256; i++) {
		check(ufshc_crypto_algorithm((uint8_t)i) != NULL, "every algorithm has a name");
		check((ufshc_crypto_key_bits((uint8_t)i) != 0) == (i >= 1 && i <= 4), "only four key sizes");
	}
}

static void
unit_tests(void)
{
	int sizes = 0;

	for (uint32_t bytes = 0; bytes <= 200000; bytes++) {
		uint8_t bit = ufshc_crypto_unit_bit(bytes);

		check(bit == 0 || ((bit & (bit - 1)) == 0 && bit * 512u == bytes), "a data unit's size");
		sizes += bit != 0;
	}
	check(sizes == 8, "eight data unit sizes");
}

static void
find_tests(void)
{
	struct ufshc_crypto_caps c = g5();

	check(ufshc_crypto_find(&c, 4096) == 0, "the G5 does AES-256-XTS on 4096 bytes");
	check(ufshc_crypto_find(&c, 65536) == -1, "not on 64 KB");
	check(ufshc_crypto_find(&c, 4097) == -1 && ufshc_crypto_find(&c, 0) == -1, "a size there is not");
	ufshc_crypto_cap(&c, 0, 0x00037f02);
	check(ufshc_crypto_find(&c, 4096) == 1, "AES-ECB is passed over");
	ufshc_crypto_cap(&c, 1, 0x00017f00);
	check(ufshc_crypto_find(&c, 4096) == -1, "a 128-bit key is passed over");
	c = g5();
	c.count = 1;
	ufshc_crypto_cap(&c, 0, 0x00037700);
	check(ufshc_crypto_find(&c, 4096) == -1, "nothing beyond the count");
	memset(&c, 0, sizeof(c));
	c.count = 255;
	check(ufshc_crypto_find(&c, 4096) == -1, "a count beyond what is kept");
}

static void
slot_tests(void)
{
	struct ufshc_crypto_caps c = g5();

	check(ufshc_crypto_slot_word(&c, 0, 4096) == 0x80000008, "the word Google's driver writes");
	check(ufshc_crypto_slot_word(&c, 1, 512) == 0x80000101, "capability 1, 512 bytes");
	check(ufshc_crypto_slot_word(&c, -1, 4096) == 0 && ufshc_crypto_slot_word(&c, 2, 512) == 0, "no such capability");
	check(ufshc_crypto_slot_word(&c, 0, 65536) == 0 && ufshc_crypto_slot_word(&c, 0, 1000) == 0, "a unit it does not do");
	c.count = 255;
	check(ufshc_crypto_slot_word(&c, 16, 4096) == 0, "beyond what is kept");
}

static void
request_tests(void)
{
	struct ufshc_crypto_caps c = g5();

	for (uint32_t slot = 0; slot < 300; slot++) {
		uint32_t d[4] = { 0x12000000, 0, 0xf, 0 }, was[4];

		memcpy(was, d, sizeof(d));
		if (slot < 64) {
			check(ufshc_crypto_request(d, &c, slot, 0x0123456789abcdefull), "a slot there is");
			check(d[0] == (0x12800000 | slot) && d[1] == 0x89abcdef && d[2] == 0xf && d[3] == 0x01234567, "the request's fields");
			memcpy(was, d, sizeof(d));
			check(!ufshc_crypto_request(d, &c, 1, 0), "not twice");
		} else {
			check(!ufshc_crypto_request(d, &c, slot, 1), "a slot there is not");
		}
		check(memcmp(was, d, sizeof(d)) == 0, "a refusal changes nothing");
	}
	for (int w = 0; w < 3; w++) {
		static const uint32_t used[3][4] = { { 0x12000001, 0, 0xf, 0 }, { 0x12000000, 1, 0xf, 0 }, { 0x12000000, 0, 0xf, 1 } };
		uint32_t d[4];

		memcpy(d, used[w], sizeof(d));
		check(!ufshc_crypto_request(d, &c, 2, 9) && memcmp(d, used[w], sizeof(d)) == 0, "words in use");
	}
}

int
main(void)
{
	capability_tests();
	unit_tests();
	find_tests();
	slot_tests();
	request_tests();
	printf("ufs_crypto_test: %lu checks, %lu failed\n", checks, failed);
	return failed ? 1 : 0;
}
