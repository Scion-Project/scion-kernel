/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's power-management chips (DA9188 and DA9189, behind the CPM) say about one supply and one of their
 * pads. Reading only: the service can also set voltages, switch supplies and drive pads, and none of those commands is
 * here, so nothing that includes this file can send one (hakios.cpm_bt_pad.h sets Bluetooth's two lines, hakios.cpm_rail_on.h turns on
 * the USB repeater's two supplies and the sensors' two, and those alone). A driver asks before it talks to a chip, because a chip
 * without its supplies must not have its pads driven, and one held in reset does not answer.
 *
 * Plain C with no kernel headers; tools/lga_cpm_test.c runs it against a model of the CPM (tools/lga-cpm-test.sh).
 *
 *   the request     payload 0: target 31:24 (1 a supply, 3 a pad), command 23:16, number 15:0; the other two words 0
 *   the response    payload 0: status in 31:24, 0 good; payload 1 the value
 *
 * Sources, read for the facts, no code taken (GPL-2.0, Google's kernel modules for the Pixel 10, soc/rdo):
 * include/mailbox/protocols/mba/cpm/common/pmic/pmic_service.h, ap-pmic/da9188-core.c, regulator/da9188-regulator.c (the
 * order of the supplies: 13 bucks and 28 LDOs of the main chip, then 13 bucks, one buck-boost and 28 LDOs of the
 * second one, from 0) and gpio/da9188-gpio.c (direction 1 is an output). Not yet run against a CPM.
 */
#ifndef _HAKIOS_CPM_PMIC_H_
#define _HAKIOS_CPM_PMIC_H_

#include "hakios.cpm_call.h"

#define CPM_SVC_PMIC            0xa
#define CPM_PMIC_RAIL           1
#define CPM_PMIC_PAD            3
#define CPM_PMIC_RAIL_IS_ON     1
#define CPM_PMIC_RAIL_STEP      3               /* its voltage, in steps from the supply's lowest */
#define CPM_PMIC_PAD_DIRECTION  1
#define CPM_PMIC_PAD_VALUE      3
#define CPM_PMIC_RAILS          83
#define CPM_PMIC_LDO_M(n)       (12 + (n))      /* the main chip's LDOs, 1 to 28: the device tree's "ldo_<n>m" */
#define CPM_PMIC_BUCK_S(n)      (40 + (n))      /* the second chip's bucks, 1 to 13: "buck_<n>s" */
#define CPM_PMIC_LDO_S(n)       (54 + (n))      /* the second chip's LDOs, 1 to 28: the device tree's "ldo_<n>s" */

struct cpm_pmic_pad {
	bool output, high;
};

static inline const char *
cpm_pmic_status(uint32_t status)
{
	switch (status) {
	case 0:  return NULL;
	case 5:  return "the CPM does not allow this kernel that of the PMIC";
	case 6:  return "the PMIC did not answer the CPM";
	default: return "the CPM did not take the question about the PMIC";
	}
}

static inline const char *
cpm_pmic_get(struct cpm_client *c, uint8_t target, uint8_t cmd, uint16_t nr, uint32_t *value, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { (uint32_t)target << 24 | (uint32_t)cmd << 16 | nr, 0, 0 };
	uint32_t r[CPM_PAYLOAD_WORDS];
	const char *why = cpm_call(c, CPM_AP_NONE, CPM_SVC_PMIC, p, r, polls);
	if (why == NULL) {
		why = cpm_pmic_status(r[0] >> 24);
	}
	if (why == NULL) {
		*value = r[1];
	}
	return why;
}

static inline const char *
cpm_pmic_rail_is_on(struct cpm_client *c, uint16_t rail, bool *on, uint32_t polls)
{
	uint32_t v = 0;
	const char *why = rail < CPM_PMIC_RAILS ? cpm_pmic_get(c, CPM_PMIC_RAIL, CPM_PMIC_RAIL_IS_ON, rail, &v, polls) :
	    "no such supply";
	if (why == NULL) {
		*on = v != 0;
	}
	return why;
}

static inline const char *
cpm_pmic_rail_step(struct cpm_client *c, uint16_t rail, uint32_t *step, uint32_t polls)
{
	return rail < CPM_PMIC_RAILS ? cpm_pmic_get(c, CPM_PMIC_RAIL, CPM_PMIC_RAIL_STEP, rail, step, polls) : "no such supply";
}

/*
 * The boot loader counts the second chip's supplies 3 higher than Android's kernel, whose count this file has, and both ask
 * the same service. Which one the CPM means shows in the voltage of the supply that is number 55 in one and in the other:
 * the second chip's LDO 1 (0.75 V: from 0.4 V in steps of 5 mV) or its buck 12 (1.85 V: from 0.8 V in steps of 10 mV).
 */
#define CPM_PMIC_COUNT_RAIL     55
#define CPM_PMIC_LDO1S_STEP     ((750 - 400) / 5)
#define CPM_PMIC_BUCK12S_STEP   ((1850 - 800) / 10)

static inline const char *
cpm_pmic_count_text(uint32_t step)
{
	return step == CPM_PMIC_LDO1S_STEP ? "counted as in Android's kernel, and here" :
	    step == CPM_PMIC_BUCK12S_STEP ? "counted 3 higher, as in the boot loader: this kernel's numbers for that chip are wrong" :
	    "neither count fits: no number for that chip is to be trusted";
}

static inline const char *
cpm_pmic_pad_read(struct cpm_client *c, uint16_t pad, struct cpm_pmic_pad *state, uint32_t polls)
{
	uint32_t direction = 0, value = 0;
	const char *why = cpm_pmic_get(c, CPM_PMIC_PAD, CPM_PMIC_PAD_DIRECTION, pad, &direction, polls);
	if (why == NULL) {
		why = cpm_pmic_get(c, CPM_PMIC_PAD, CPM_PMIC_PAD_VALUE, pad, &value, polls);
	}
	if (why == NULL) {
		*state = (struct cpm_pmic_pad){ direction == 1, value != 0 };
	}
	return why;
}

#endif /* _HAKIOS_CPM_PMIC_H_ */
