/*
 * hakios.ufs_serial.c: the serial number string of the phone's UFS part, for the key store of the iOS 27 kernel and for nothing else.
 *
 * It is the one number of a Pixel 10 this kernel knows how to read that differs from phone to phone. The key store (the fork's
 * iokit/Kernel/arm/SweetKeyStoreBoard.cpp) hashes it with a label of its own; it is never logged and is in no sysctl or
 * registry property. Read once, with two QUERY READ DESCRIPTORs (JESD220: the device descriptor's iSerialNumber, then that
 * string), in own mode (ufs_native=4). Without it the key store says that this board has no number.
 */
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_FRANKEL)
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/startup.h>
#include "hakios.ufshc.h"
#include "hakios.ufshc_internal.h"
#include "hakios.ufshc_upiu.h"
#include "../../iokit/Kernel/arm/SweetKeyStoreBoard.h"  /* the fork's key store; this file is bsd/dev/ in its tree */

#define QDESC_DEVICE            0x00
#define QDESC_STRING            0x05
#define DEVICE_SERIAL_INDEX     0x16

/* the string's bytes (UTF-16, as the device gives them), or 0: no own mode, no string, or one that is the same character throughout */
static size_t
ufs_serial_read(uint8_t *out, size_t capacity)
{
	uint8_t device[DEVICE_SERIAL_INDEX + 1], string[2 + 126];
	uint32_t len = sizeof(device), n;
	bool varies = false;

	if (!ufshc_own() || hc_query(QUERY_READ, QOP_READ_DESC, QDESC_DEVICE, 0, NULL, device, &len) != 0 ||
	    len < sizeof(device) || device[1] != QDESC_DEVICE) {
		return 0;
	}
	len = sizeof(string);
	if (hc_query(QUERY_READ, QOP_READ_DESC, QDESC_STRING, device[DEVICE_SERIAL_INDEX], NULL, string, &len) != 0 ||
	    len < 2 || string[1] != QDESC_STRING) {
		return 0;
	}
	n = (string[0] < len ? string[0] : len);
	n = n > 2 ? n - 2 : 0;
	for (uint32_t i = 2; i < n; i++) {
		varies |= string[2 + i] != string[i];
	}
	if (!varies || n > capacity) {
		n = 0;
	} else {
		memcpy(out, string + 2, n);
	}
	memset_s(string, sizeof(string), 0, sizeof(string));
	return n;
}

__startup_func
static void
ufs_serial_register(void)
{
	sweet_aks_register_hardware_number(ufs_serial_read);
}
STARTUP(TUNABLES, STARTUP_RANK_LAST, ufs_serial_register);
#endif
