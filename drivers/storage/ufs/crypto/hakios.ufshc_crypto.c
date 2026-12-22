/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufshc_crypto.c: the host's inline encryption, looked at and said in the log: what CAP, CCAP and the capability
 * registers say. No key slot is read or written, and nothing is encrypted (hakios.ufshc_crypto.h).
 */
#include "hakios.ufshc_internal.h"

void
hc_crypto_look(uint32_t cap)
{
	struct ufshc_crypto_caps c;
	const char *no;

	if ((cap & UFSHC_CAP_CRYPTO) == 0) {
		hc_say("ufs: own: inline encryption: the host has none (CAP bit 28)\n");
		return;
	}
	no = ufshc_crypto_ccap(&c, hc_read(UFSHC_CCAP));
	hc_say("ufs: own: inline encryption: %u capabilities, %u slots at %#x%s%s; no slot read or written, nothing encrypted\n",
	    c.count, c.slots, c.slots_at, no != NULL ? ": not believed: " : "", no != NULL ? no : "");
	if (no != NULL) {
		return;
	}
	for (uint32_t i = 0; i < c.count; i++) {
		ufshc_crypto_cap(&c, i, hc_read(UFSHC_CRYPTOCAP(i)));
		hc_say("ufs: own: inline encryption: capability %u: %s, %u-bit key, data units %02x (bit n: 512 << n bytes)\n", i,
		    ufshc_crypto_algorithm(c.cap[i].algorithm), ufshc_crypto_key_bits(c.cap[i].key), c.cap[i].units);
	}
	hc_say("ufs: own: inline encryption: AES-256-XTS on 4096-byte units: %s\n", ufshc_crypto_find(&c, BLOCK) >= 0 ? "yes" : "no");
}
