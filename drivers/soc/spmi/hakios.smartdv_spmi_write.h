/* SPDX-License-Identifier: MIT-0 */
/*
 * Bytes written to a device's registers over SmartDV's SPMI master: the one command hakios.smartdv_spmi.h leaves out,
 * apart from it so that a driver which only reads cannot send it by mistake. On the Pixel 10 hakios.lga_spmi.c alone
 * includes this, for the USB-C port controller and behind that chip's list of allowed writes. Plain C:
 * tools/smartdv-spmi-test.sh.
 *
 * Sources: that a write's bytes go into the same registers a read's come out of, before the command, and the command's
 * number, are facts read from Google's GPL-2.0 kernel module for the block; none of its code is here.
 */
#ifndef _HAKIOS_SMARTDV_SPMI_WRITE_H_
#define _HAKIOS_SMARTDV_SPMI_WRITE_H_

#include "hakios.smartdv_spmi.h"

#define SDV_SPMI_OP_EXT_WRITE   2u              /* an 8-bit address, 1 to 16 bytes */

/* NULL when the device took n bytes from addr on, else why not */
static inline const char *
smartdv_spmi_write(const struct smartdv_spmi *s, uint8_t device, uint8_t addr, const uint8_t *bytes, size_t n)
{
	if (device > 15) {
		return "no such SPMI device";
	}
	if (n == 0 || n > SDV_SPMI_MAX_BYTES || addr + n - 1 > 0xffu) {
		return "not a write one SPMI command holds";
	}
	if (s->poll_us == 0) {
		return "the SPMI bus has no poll interval";
	}
	for (size_t i = 0; i < SDV_SPMI_REQ_DATA_WORDS; i++) {
		uint32_t word = 0;
		for (size_t j = 0; j < 4 && 4 * i + j < n; j++) {
			word |= (uint32_t)bytes[4 * i + j] << (8 * j);
		}
		s->wr32(s->ctx, SDV_SPMI_REQ_DATA0 + 4 * (uint32_t)i, word);
	}
	return smartdv_spmi_run(s, SDV_SPMI_OP_EXT_WRITE, device, addr, n);
}

#endif /* _HAKIOS_SMARTDV_SPMI_WRITE_H_ */
