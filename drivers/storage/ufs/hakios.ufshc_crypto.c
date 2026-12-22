/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufshc_crypto.c: the host's inline encryption, looked at, kept and said in the log: what CAP, CCAP and the
 * capability registers say. No key slot is read or written here (hakios.ufshc_encrypt.c has the one this kernel uses).
 */
#include "hakios.ufshc_internal.h"

static struct ufshc_crypto_caps hc_caps;
static bool hc_caps_good;

/* what the host said at the look; NULL: it has none, or said nothing to be believed */
const struct ufshc_crypto_caps *
hc_crypto_caps(void)
{
	return hc_caps_good ? &hc_caps : NULL;
}

void
hc_crypto_look(uint32_t cap)
{
	struct ufshc_crypto_caps *c = &hc_caps;
	const char *no;

	hc_caps_good = false;
	if ((cap & UFSHC_CAP_CRYPTO) == 0) {
		hc_say("ufs: own: inline encryption: the host has none (CAP bit 28)\n");
		return;
	}
	no = ufshc_crypto_ccap(c, hc_read(UFSHC_CCAP));
	hc_say("ufs: own: inline encryption: %u capabilities, %u slots at %#x%s%s\n", c->count, c->slots, c->slots_at,
	    no != NULL ? ": not believed: " : "", no != NULL ? no : "");
	if (no != NULL) {
		return;
	}
	for (uint32_t i = 0; i < c->count; i++) {
		ufshc_crypto_cap(c, i, hc_read(UFSHC_CRYPTOCAP(i)));
		hc_say("ufs: own: inline encryption: capability %u: %s, %u-bit key, data units %02x (bit n: 512 << n bytes)\n", i,
		    ufshc_crypto_algorithm(c->cap[i].algorithm), ufshc_crypto_key_bits(c->cap[i].key), c->cap[i].units);
	}
	hc_caps_good = true;
	hc_say("ufs: own: inline encryption: AES-256-XTS on 4096-byte units: %s\n", ufshc_crypto_find(c, BLOCK) >= 0 ? "yes" : "no");
}
