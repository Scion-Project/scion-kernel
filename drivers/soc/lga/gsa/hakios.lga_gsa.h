/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's security processor (the GSA), as the flash's encryption asks it (hakios.lga_gsa.c): a key made, a key
 * wrapped for this boot, a key put into this kernel's one slot or taken out. Every key is wrapped; none is ever clear
 * here. Each returns NULL when it is done, else why not, as a sentence for the log; without lga_gsa=3 on the command
 * line nothing is asked. They sleep: not for interrupt context.
 */
#ifndef _HAKIOS_LGA_GSA_H_
#define _HAKIOS_LGA_GSA_H_

#include <stdint.h>

#define HAKIOS_LGA_GSA_SLOT     14              /* the one key slot (hakios.gsa_msg.h says why this one) */

/* a new long-term key: what is stored, and is good on this phone alone */
const char *hakios_lga_gsa_key_make(uint8_t *key, uint32_t size, uint32_t *length);
/* the same key wrapped for this boot, for hakios_lga_gsa_slot_set() */
const char *hakios_lga_gsa_key_wrap(const uint8_t *key, uint32_t key_length, uint8_t *wrapped, uint32_t size, uint32_t *length);
/* the slot is empty after a failure. No encrypted request may be running during either. */
const char *hakios_lga_gsa_slot_set(const uint8_t *wrapped, uint32_t length);
const char *hakios_lga_gsa_slot_clear(void);

#endif /* _HAKIOS_LGA_GSA_H_ */
