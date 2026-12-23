/* SPDX-License-Identifier: MIT-0 */
/*
 * Supplies of the Pixel 10's power-management chips (behind the CPM) turned on for a driver whose chip is without them. Each
 * user has a short list here, and nothing outside the lists can be named. Nothing here sets a voltage or turns a supply off.
 *
 *   - a supply that is on is left alone, whatever it stands at
 *   - one that is off is turned on only if it already stands at the voltage the stock driver of that chip asks for: its
 *     setting is read, a number of steps from the supply's lowest voltage. Any other, and none of the list is turned on
 *   - the whole list is looked at before any of it is written; then in the list's order, each read back
 *
 *   turning on      payload 0: target 1 (a supply) in 31:24, command 2 (on or off) in 23:16, the supply in 15:0; payload 1: 1
 *   the response    payload 0: status in 31:24, 0 good
 *
 * Plain C; tools/lga_cpm_test.c runs it against a model of the CPM (tools/lga-cpm-test.sh).
 *
 * Sources, read for the facts, no code taken: Google's GPL-2.0 modules named in hakios.cpm_pmic.h (the commands; where each
 * supply starts and its steps; the always-on core's driver turns the sensors' on in this order) and google-eusb2-repeater.c
 * (3.3 V and 1.2 V for the USB repeater); the phone's stock device tree (which supply is whose). That the sensors' two are off
 * after the boot loader, with these settings, and that this wakes the sensors: Anders Madsen's Pixel 10 Pro port (MIT;
 * NOTICE), a fact from its logs. Not yet run on a Pixel 10.
 */
#ifndef _HAKIOS_CPM_RAIL_ON_H_
#define _HAKIOS_CPM_RAIL_ON_H_

#include "hakios.cpm_pmic.h"

#define CPM_PMIC_RAIL_SWITCH    2
#define CPM_RAILS_A_USER        2

struct cpm_rail {
	uint16_t rail;
	uint16_t step;                          /* the stock voltage */
};

/* the USB repeater's, on the first chip: its 3.3 V, then the 1.2 V its reset line is held up with */
static const struct cpm_rail cpm_usb_rails[CPM_RAILS_A_USER] = {
	{ CPM_PMIC_LDO_M(19), (3300 - 1200) / 10 }, { CPM_PMIC_LDO_M(11), (1200 - 400) / 5 },
};

/* the sensors', on the second chip: the chips hang on them, and so do the always-on core's wires to those chips */
static const struct cpm_rail cpm_sensor_rails[CPM_RAILS_A_USER] = {
	{ CPM_PMIC_LDO_S(7), (1800 - 1200) / 10 }, { CPM_PMIC_LDO_S(5), (3300 - 1200) / 10 },
};

/* reading only: are they on */
static inline const char *
cpm_rails_read(struct cpm_client *c, const struct cpm_rail list[CPM_RAILS_A_USER], bool on[CPM_RAILS_A_USER], uint32_t polls)
{
	const char *why = NULL;

	for (unsigned i = 0; why == NULL && i < CPM_RAILS_A_USER; i++) {
		why = cpm_pmic_rail_is_on(c, list[i].rail, &on[i], polls);
	}
	return why;
}

static inline const char *
cpm_rail_switch_on(struct cpm_client *c, uint16_t rail, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { (uint32_t)CPM_PMIC_RAIL << 24 | (uint32_t)CPM_PMIC_RAIL_SWITCH << 16 | rail, 1, 0 };
	uint32_t r[CPM_PAYLOAD_WORDS];
	bool on = false;
	const char *why = cpm_call(c, CPM_AP_NONE, CPM_SVC_PMIC, p, r, polls);

	if (why == NULL) {
		why = cpm_pmic_status(r[0] >> 24);
	}
	if (why == NULL) {
		why = cpm_pmic_rail_is_on(c, rail, &on, polls);
	}
	return why != NULL || on ? why : "a supply was turned on and still reads off";
}

/* NULL: all of the list are on now, whoever turned them on */
static inline const char *
cpm_rails_on(struct cpm_client *c, const struct cpm_rail list[CPM_RAILS_A_USER], uint32_t polls)
{
	bool on[CPM_RAILS_A_USER] = { false };
	const char *why = cpm_rails_read(c, list, on, polls);

	for (unsigned i = 0; why == NULL && i < CPM_RAILS_A_USER; i++) {
		uint32_t step = 0;

		if (on[i]) {
			continue;
		}
		why = cpm_pmic_rail_step(c, list[i].rail, &step, polls);
		if (why == NULL && step != list[i].step) {
			why = "a supply is off and does not stand at its stock voltage: none is turned on";
		}
	}
	for (unsigned i = 0; why == NULL && i < CPM_RAILS_A_USER; i++) {
		why = on[i] ? NULL : cpm_rail_switch_on(c, list[i].rail, polls);
	}
	return why;
}

#endif /* _HAKIOS_CPM_RAIL_ON_H_ */
