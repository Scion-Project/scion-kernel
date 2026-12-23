/* SPDX-License-Identifier: MIT-0 */
/*
 * What iOS's bluetoothd is told by hakios.bt_host.h in place of a Broadcom controller that is not Apple's: three lists, each
 * a fact about bluetoothd's side with where it is from. Plain C with no kernel headers, checked by tools/bt_host_test.c.
 *
 *   bt_host_repair()  a command the controller did not know (status 01), and the whole reply bluetoothd gets instead. A
 *                     reply is made up only where it is true of the controller, or where it says nothing about it.
 *   bt_host_guard()   a command that never reaches the controller, because it would undo what the kernel set up (the patch,
 *                     the rate, the address) or put it to sleep with nobody to wake it.
 *   bt_host_known     what the kernel read from the controller before bluetoothd came, given from there: the same value, and
 *                     the controller is left free to take either family of LE scan commands (hakios.bt_scan_cmd.h).
 *
 * Sources. The Galaxy S9's trace of iOS 27 (docs/ios27/BLUETOOTH.md) for the entries of hakios.bt_vsc.h's table, which is
 * used here as it is. The replies' shapes marked [H] are facts found by others in bluetoothd and its logs and written down in
 * ios-hyper's bt_hci.h, which credits hakios-mt6768 and frxncyyy/ios-denniz (all three APSL 2.0; see NOTICE): only the facts
 * are used, no code. None of the [H] entries has been seen on one of our phones.
 */
#ifndef _HAKIOS_BT_HOST_RULES_H_
#define _HAKIOS_BT_HOST_RULES_H_

#include "hakios.bt_vsc.h"

#define BT_HCI_RESET               0x0C03
#define BT_HCI_LE_EVENT_MASK       0x2001
#define BT_HCI_READ_COMMANDS       0x1002
#define BT_HCI_READ_ERR_REPORT     0x0C5A
#define BT_HCI_WRITE_ERR_REPORT    0x0C5B
#define BT_HCI_ADV_SET_ADDR        0x2035
#define BT_HCI_ADV_SET_PARAMS      0x2036
#define BT_HCI_ADV_SET_REMOVE      0x203C
#define BT_HCI_ADV_SETS_CLEAR      0x203D
#define BT_VSC_WRITE_ADDR          0xFC01
#define BT_VSC_WRITE_BAUD          0xFC18
#define BT_VSC_SLEEP_MODE          0xFC27
#define BT_VSC_APPLE_FAMILY        0xFCE2  /* Apple's family of commands with a sub-command */

#define BT_ST_OK                   0x00
#define BT_ST_UNKNOWN_COMMAND      0x01
#define BT_ST_DISALLOWED           0x0C
#define BT_ST_UNKNOWN_ADV_SET      0x42

/* The first parameter where it is a sub-command (never of another command: it could be a byte of an address), or -1 */
static inline int
bt_host_sub(uint16_t op, const uint8_t *p, uint8_t n)
{
	bool has = op == BT_VSC_APPLE_FAMILY || op == 0xFDFD || op == 0xFCE9 || op == 0xFD23 || op == 0xFFF2;

	return has && n >= 1 ? p[0] : -1;
}

/*
 * The return parameters after a status of 00 for a command the controller refused as unknown, into ret (cap bytes); -1: it
 * stays refused. `what` is for the console.
 */
static inline int
bt_host_repair(uint16_t op, const uint8_t *p, uint8_t n, uint8_t err_report, uint8_t *ret, size_t cap, const char **what)
{
	for (size_t r = 0; r < sizeof(bt_vsc_table) / sizeof(bt_vsc_table[0]); r++) {
		const struct bt_vsc_rule *e = &bt_vsc_table[r];

		if (e->opcode != op || e->to != 0 || (e->p0 != BT_VSC_ANY && (n < 1 || p[0] != (uint8_t)e->p0)) ||
		    (e->p1 != BT_VSC_ANY && (n < 2 || p[1] != (uint8_t)e->p1)) || (size_t)e->ret_len + e->zeros > cap) {
			continue;
		}
		memcpy(ret, e->ret, e->ret_len);
		memset(ret + e->ret_len, 0, e->zeros);
		*what = e->what;
		return e->ret_len + e->zeros;
	}
	/*
	 * Read and Write Default Erroneous Data Reporting: bluetoothd's initialisation ends with them and fails without them
	 * [H]. Bluetooth Core 5.3 took them out. They only choose whether a damaged voice packet is handed up marked or left
	 * out, so a controller without them loses nothing; read gives back what was written, 0 at first.
	 */
	if (op == BT_HCI_READ_ERR_REPORT && cap >= 1) {
		ret[0] = err_report;
		*what = "Default Erroneous Data Reporting read: as last written";
		return 1;
	}
	if (op == BT_HCI_WRITE_ERR_REPORT) {
		*what = "Default Erroneous Data Reporting written: kept here, no more is done with it";
		return 0;
	}
	/*
	 * Apple's 0xFCE2 sub 0x0D, profiling statistics: bluetoothd reads four 16-bit numbers and aborts on fewer [H]. A
	 * controller that counts nothing has counted nothing. The other sub-commands set things up, and stay refused.
	 */
	if (op == BT_VSC_APPLE_FAMILY && n >= 1 && p[0] == 0x0D && cap >= 8) {
		memset(ret, 0, 8);
		*what = "Apple's profiling statistics: all zero";
		return 8;
	}
	return -1;
}

/* What bt_host_guard() has to know: how the kernel left the controller */
struct bt_host_setup {
	uint32_t baud;
	uint8_t addr[6];                /* the controller's address, in HCI's order */
};

/*
 * A command kept from the controller: the status bluetoothd gets, or -1 (it goes out). Apple's own controllers are patched and
 * set up by BlueTool with some of these; ours by the kernel, before.
 */
static inline int
bt_host_guard(const struct bt_host_setup *k, uint16_t op, const uint8_t *p, uint8_t n, const char **what)
{
	switch (op) {
	case BT_VSC_WRITE_ADDR:
		*what = "the controller keeps the phone's own address";
		return n == 6 && memcmp(p, k->addr, 6) == 0 ? BT_ST_OK : BT_ST_DISALLOWED;
	case BT_VSC_WRITE_BAUD: {
		/* two bytes for an encoded rate, unused, then the rate (Linux's hci_bcm.c, for the layout) */
		uint32_t baud = n == 6 ? p[2] | (uint32_t)p[3] << 8 | (uint32_t)p[4] << 16 | (uint32_t)p[5] << 24 : 0;

		*what = "the rate stays as the kernel set it";
		return baud != 0 && baud == k->baud ? BT_ST_OK : BT_ST_DISALLOWED;
	}
	case 0xFC45:                    /* the UART's clock */
		*what = "the UART's clock stays as the kernel set it";
		return BT_ST_DISALLOWED;
	case 0xFC2E:                    /* Download Minidriver, Write RAM, Launch RAM: how a patch is sent */
	case 0xFC4C:
	case 0xFC4E:
		*what = "the controller has its patch";
		return BT_ST_DISALLOWED;
	case BT_VSC_SLEEP_MODE:         /* mode 0 is no sleep */
		*what = "no sleep mode: nothing drives the controller's wake line";
		return n >= 1 && p[0] == 0 ? -1 : BT_ST_DISALLOWED;
	default:
		return -1;
	}
}

/*
 * Reads without parameters whose value does not change, and which belong to the legacy (0x2007) or the extended group. Sent by
 * bluetoothd's start they would tie the controller to one family of scan commands before it is known which one is needed;
 * bluetoothd sends one of each: 0x204A, and 0x2007, whose refusal makes it restart [H].
 */
static const uint16_t bt_host_known_ops[] = {
	0x2007,                         /* LE Read Advertising Physical Channel Tx Power */
	0x203A,                         /* LE Read Maximum Advertising Data Length */
	0x203B,                         /* LE Read Number of Supported Advertising Sets */
	0x204A,                         /* LE Read Periodic Advertiser List Size */
};
#define BT_HOST_KNOWN      (sizeof(bt_host_known_ops) / sizeof(bt_host_known_ops[0]))
#define BT_HOST_KNOWN_MAX  2            /* the longest of their values */

#endif /* _HAKIOS_BT_HOST_RULES_H_ */
