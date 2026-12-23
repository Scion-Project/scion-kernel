/* SPDX-License-Identifier: MIT-0 */
/*
 * A supply of the Pixel 10's power-management chips turned on for a driver whose chip is without it: only one of the few in
 * the list below, only if it is off, and only if it already stands at the voltage the stock driver of that chip asks for.
 * Nothing here sets a voltage or turns a supply off, and a supply that is on is left as it is, whatever it stands at.
 *
 *   turning on      payload 0: target 1 (a supply) in 31:24, command 2 (on or off) in 23:16, the supply in 15:0; payload 1: 1
 *   the response    payload 0: status in 31:24, 0 good
 *
 * Plain C; tools/lga_cpm_test.c runs it against a model of the CPM (tools/lga-cpm-test.sh).
 *
 * Sources, read for the facts, no code taken: Google's GPL-2.0 modules named in hakios.cpm_pmic.h (LDO 19 starts at 1.2 V
 * in steps of 10 mV, LDO 11 at 0.4 V in steps of 5 mV) and google-eusb2-repeater.c (3.3 V and 1.2 V for the USB repeater);
 * the phone's device tree (which supply is whose). Not yet run on a Pixel 10.
 */
#ifndef _HAKIOS_CPM_RAIL_ON_H_
#define _HAKIOS_CPM_RAIL_ON_H_

#include "hakios.cpm_pmic.h"

#define CPM_PMIC_RAIL_SWITCH    2

struct cpm_rail_stock {
	uint16_t rail;
	uint16_t step;                          /* the stock voltage */
};

static const struct cpm_rail_stock cpm_rails_stock[] = {
	{ CPM_PMIC_LDO_M(19), (3300 - 1200) / 10 },     /* the USB repeater's 3.3 V ... */
	{ CPM_PMIC_LDO_M(11), (1200 - 400) / 5 },       /* ... and the 1.2 V its reset line is held up with */
};

static inline const char *
cpm_rail_turn_on(struct cpm_client *c, uint16_t rail, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { (uint32_t)CPM_PMIC_RAIL << 24 | (uint32_t)CPM_PMIC_RAIL_SWITCH << 16 | rail, 1, 0 };
	const struct cpm_rail_stock *stock = NULL;
	uint32_t r[CPM_PAYLOAD_WORDS], step = 0;
	bool on = false;
	const char *why;

	for (size_t i = 0; i < sizeof(cpm_rails_stock) / sizeof(cpm_rails_stock[0]); i++) {
		if (cpm_rails_stock[i].rail == rail) {
			stock = &cpm_rails_stock[i];
		}
	}
	if (stock == NULL) {
		return "not one of the supplies this kernel may turn on: not sent";
	}
	why = cpm_pmic_rail_is_on(c, rail, &on, polls);
	if (why != NULL || on) {
		return why;
	}
	why = cpm_pmic_rail_step(c, rail, &step, polls);
	if (why == NULL && step != stock->step) {
		why = "the supply does not stand at its stock voltage: left off";
	}
	if (why == NULL) {
		why = cpm_call(c, CPM_AP_NONE, CPM_SVC_PMIC, p, r, polls);
	}
	if (why == NULL) {
		why = cpm_pmic_status(r[0] >> 24);
	}
	if (why == NULL) {
		why = cpm_pmic_rail_is_on(c, rail, &on, polls);
	}
	return why != NULL || on ? why : "the supply was turned on and still reads off";
}

#endif /* _HAKIOS_CPM_RAIL_ON_H_ */
