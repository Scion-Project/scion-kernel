/* SPDX-License-Identifier: MIT-0 */
/*
 * Is this kernel on a Pixel 10, or on something that only runs its kernel (QEMU: socs/lga/shim/qemu-test.sh,
 * qemu/frankel-ios27-gate.sh)? A driver that starts without being asked has to know before it touches a register:
 * QEMU's `virt` has nothing where the Tensor G5's blocks are, and a read there ends the kernel. The loader says which
 * machine it started on: the device tree's /arm-io has its platform's name as "device_type" (xnuloader/loader.c;
 * "frankel" from xnuloader/platforms/frankel.c, "qemu-lga" in QEMU).
 */
#ifndef HAKIOS_LGA_BOARD_H
#define HAKIOS_LGA_BOARD_H

#include <stdbool.h>
#include <string.h>
#include <pexpert/device_tree.h>

static inline bool
lga_board_is_phone(void)
{
	static const char phone[] = "frankel";
	DTEntry node;
	void const *prop;
	unsigned int size;

	return SecureDTLookupEntry(NULL, "/arm-io", &node) == kSuccess &&
	       SecureDTGetProperty(node, "device_type", &prop, &size) == kSuccess &&
	       size >= sizeof(phone) && memcmp(prop, phone, sizeof(phone)) == 0;
}

#endif /* HAKIOS_LGA_BOARD_H */
