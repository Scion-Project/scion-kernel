/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's Bluetooth has two lines on the main power-management chip (the DA9188, behind the CPM): BT_REG_ON, its power
 * switch, and the one that lets its low-energy half run. This file sets those two and has no way to set anything else: every
 * other pad, every supply and every voltage stays read only (hakios.cpm_pmic.h). They are "virtual" pads of the chip: always
 * outputs, one bit each, no function or direction to choose.
 *
 *   the request     payload 0: target 3 (a pad) in 31:24, command 4 (its level) in 23:16, the pad in 15:0; payload 1: 0 or 1
 *   the response    payload 0: status in 31:24, 0 good
 *
 * Plain C; tools/lga_cpm_test.c runs it against a model of the CPM (tools/lga-cpm-test.sh).
 *
 * Sources, read for the facts, no code taken: the phone's device tree (the bluetooth node's lines, virtual pads 19 and 20 of
 * that chip) and Google's GPL-2.0 modules named in hakios.cpm_pmic.h (virtual pad n is pad 19 + n on the wire). That the two
 * switch the chip on: Anders Madsen's Pixel 10 Pro port (MIT; NOTICE), a fact from its notes. Not yet run on a Pixel 10.
 */
#ifndef _HAKIOS_CPM_BT_PAD_H_
#define _HAKIOS_CPM_BT_PAD_H_

#include "hakios.cpm_pmic.h"

#define CPM_BT_PAD_POWER        38              /* BT_REG_ON */
#define CPM_BT_PAD_LE           39              /* the low-energy half's */
#define CPM_PMIC_PAD_SET_VALUE  4

static inline const char *
cpm_bt_pad_set(struct cpm_client *c, uint16_t pad, bool high, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { (uint32_t)CPM_PMIC_PAD << 24 | (uint32_t)CPM_PMIC_PAD_SET_VALUE << 16 | pad, high, 0 };
	uint32_t r[CPM_PAYLOAD_WORDS];
	const char *why;

	if (pad != CPM_BT_PAD_POWER && pad != CPM_BT_PAD_LE) {
		return "not one of Bluetooth's two lines: not sent";
	}
	why = cpm_call(c, CPM_AP_NONE, CPM_SVC_PMIC, p, r, polls);
	return why != NULL ? why : cpm_pmic_status(r[0] >> 24);
}

#endif /* _HAKIOS_CPM_BT_PAD_H_ */
