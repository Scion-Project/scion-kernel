/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufs_encrypt_gsa.c: the Pixel 10's security processor as the holder of the flash's keys: its mailbox client
 * (drivers/soc/lga/gsa/hakios.lga_gsa.h) given to the UFS host's encryption (hakios.ufshc_encrypt.c). Nothing is asked of
 * it from here; it answers nothing without lga_gsa=3.
 */
#include <stddef.h>
#include <stdint.h>
#include <kern/startup.h>
#include "hakios.lga_gsa.h"
#include "hakios.ufshc.h"

static const struct ufs_encrypt_keys gsa_keys = {
	.slot = HAKIOS_LGA_GSA_SLOT,
	.key_make = hakios_lga_gsa_key_make,
	.key_wrap = hakios_lga_gsa_key_wrap,
	.slot_set = hakios_lga_gsa_slot_set,
	.slot_clear = hakios_lga_gsa_slot_clear,
};

__startup_func
static void
ufs_encrypt_gsa_init(void)
{
	ufshc_encrypt_keys(&gsa_keys);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, ufs_encrypt_gsa_init);
