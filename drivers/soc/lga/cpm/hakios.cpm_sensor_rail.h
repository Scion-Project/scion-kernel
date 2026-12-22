/* SPDX-License-Identifier: MIT-0 */
/*
 * The two supplies of the Pixel 10's sensors, on the second power-management chip (the DA9189, behind the CPM): LDO7S,
 * 1.8 V, and LDO5S, 3.3 V. The sensors' chips hang on them, and so do the always-on core's wires to those chips. The boot
 * loader leaves both off. This file turns those two on and can do nothing else to a supply: it never sets a voltage, has no
 * way to name another supply and never turns one off. hakios.cpm_pmic.h stays reading only.
 *
 *   - a supply that is on is left alone
 *   - one that is off is turned on only if the chip's own setting for it already is the stock voltage: the selector is
 *     read, and 1.2 V + 10 mV for every step of it has to be 1.8 V or 3.3 V. Any other, and nothing is written
 *   - both are looked at before either is written, 1.8 V goes first, and each is read back
 *
 *   the request     payload 0: target 1 (a supply) in 31:24, the command in 23:16 (1 is it on, 2 turn it on or off, 3 its
 *                   voltage selector), the supply in 15:0; payload 1: 1 to turn it on
 *   the response    payload 0: status in 31:24, 0 good; payload 1 the value
 *
 * Plain C; tools/lga_cpm_test.c runs it against a model of the CPM (tools/lga-cpm-test.sh).
 *
 * Sources, read for the facts, no code taken: the phone's stock device tree (the aoc node's sensor_1v8-supply and
 * sensor_3v3-supply, "L7S_SENSORS" and "L5S_SENSORS") and Google's GPL-2.0 modules named in hakios.cpm_pmic.h (the
 * commands; both supplies start at 1.2 V in steps of 10 mV; the always-on core's driver turns them on in this order). That
 * both are off after the boot loader, with these selectors, and that this wakes the sensors: Anders Madsen's Pixel 10 Pro
 * port (MIT; NOTICE), a fact from its logs. Not yet run on a Pixel 10.
 */
#ifndef _HAKIOS_CPM_SENSOR_RAIL_H_
#define _HAKIOS_CPM_SENSOR_RAIL_H_

#include "hakios.cpm_pmic.h"

#define CPM_SENSOR_RAILS        2
#define CPM_PMIC_RAIL_SWITCH    2
#define CPM_PMIC_RAIL_SELECTOR  3

struct cpm_sensor_rail {
	uint16_t rail, selector;
};

/* in the order they are turned on */
static const struct cpm_sensor_rail cpm_sensor_rails[CPM_SENSOR_RAILS] = {
	{ CPM_PMIC_LDO_S(7), (1800 - 1200) / 10 }, { CPM_PMIC_LDO_S(5), (3300 - 1200) / 10 },
};

/* reading only: are they on */
static inline const char *
cpm_sensor_rails_read(struct cpm_client *c, bool on[CPM_SENSOR_RAILS], uint32_t polls)
{
	for (unsigned i = 0; i < CPM_SENSOR_RAILS; i++) {
		const char *why = cpm_pmic_rail_is_on(c, cpm_sensor_rails[i].rail, &on[i], polls);
		if (why != NULL) {
			return why;
		}
	}
	return NULL;
}

/* NULL: both are on now, whoever turned them on */
static inline const char *
cpm_sensor_rails_on(struct cpm_client *c, uint32_t polls)
{
	bool on[CPM_SENSOR_RAILS] = { false };
	const char *why = cpm_sensor_rails_read(c, on, polls);
	for (unsigned i = 0; why == NULL && i < CPM_SENSOR_RAILS; i++) {
		uint32_t selector = 0;
		if (on[i]) {
			continue;
		}
		why = cpm_pmic_get(c, CPM_PMIC_RAIL, CPM_PMIC_RAIL_SELECTOR, cpm_sensor_rails[i].rail, &selector, polls);
		if (why == NULL && selector != cpm_sensor_rails[i].selector) {
			why = "a sensor supply is off and not set to its stock voltage: neither is turned on";
		}
	}
	for (unsigned i = 0; why == NULL && i < CPM_SENSOR_RAILS; i++) {
		const uint32_t p[CPM_PAYLOAD_WORDS] = { (uint32_t)CPM_PMIC_RAIL << 24 | (uint32_t)CPM_PMIC_RAIL_SWITCH << 16 |
			cpm_sensor_rails[i].rail, 1, 0 };
		uint32_t r[CPM_PAYLOAD_WORDS];
		if (on[i]) {
			continue;
		}
		why = cpm_call(c, CPM_AP_NONE, CPM_SVC_PMIC, p, r, polls);
		if (why == NULL) {
			why = cpm_pmic_status(r[0] >> 24);
		}
		if (why == NULL) {
			why = cpm_pmic_rail_is_on(c, cpm_sensor_rails[i].rail, &on[i], polls);
		}
		if (why == NULL && !on[i]) {
			why = "a sensor supply was turned on and still reads off";
		}
	}
	return why;
}

#endif /* _HAKIOS_CPM_SENSOR_RAIL_H_ */
