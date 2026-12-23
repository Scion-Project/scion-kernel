/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's cameras need set through the CPM, and nothing else: five pads and one supply of the
 * power-management chips, and the rate of the four sensors' clocks. This file has no way to set another pad, another
 * supply, another voltage or another rate; hakios.cpm_pmic.h stays read only.
 *
 *   the pads        an output first, then its level (hakios.cpm_pmic.h's request with commands 2 and 4)
 *   the supply      LDO 22 of the second chip ("L22S_CAMIO", the sensors' interface supply): 1.85 V and no other. The
 *                   voltage is set and read back while the supply is off, and only then is it switched on
 *                   Before that the second chip's numbers are checked (hakios.cpm_pmic.h, "3 higher"): where they are not
 *                   this file's, LDO 22's number is another supply's, and nothing is written
 *   the clocks      24.576 MHz, the one rate the device tree lists for them
 *
 * Plain C; tools/lga_cpm_test.c runs it against a model of the CPM (tools/lga-cpm-test.sh).
 *
 * Sources, read for the facts, no code taken: the phone's stock device tree, Google's factory image CP3A.261005.005 (the
 * pads' numbers in the cameras' supplies and the SLG51002's node; ldo_22s, 0x1c3a90 microvolts at least and at most; the
 * clocks lsios_mclk1/2/3/6_clk of LPCM block 4, rate 0x1770000) and Google's GPL-2.0 modules named in hakios.cpm_pmic.h:
 * a chip's own pad n is pad n on the wire; LDO 22's selector counts 10 mV from 1.2 V; clk-cpm.c for the rate's operation.
 * Not yet run on a Pixel 10.
 */
#ifndef _HAKIOS_CPM_CAM_H_
#define _HAKIOS_CPM_CAM_H_

#include "hakios.cpm_ops.h"
#include "hakios.cpm_pmic.h"

#define CPM_CAM_PAD_VANA        2               /* the main camera's analogue supply */
#define CPM_CAM_PAD_VDIG        5               /* the main camera's digital supply */
#define CPM_CAM_PAD_SLG         8               /* the SLG51002 out of its reset */
#define CPM_CAM_PAD_BB          9               /* the RT6160, 3.2 V */
#define CPM_CAM_PAD_BUCK        15              /* the 1.35 V converter */
#define CPM_CAM_IO              CPM_PMIC_LDO_S(22)
#define CPM_CAM_IO_SELECTOR     65              /* (1850 mV - 1200 mV) / 10 mV */
#define CPM_CAM_MCLK_HZ         24576000u
#define CPM_CAM_MCLK_BLOCK      4

#define CPM_CAM_PAD_DIRECTION   2               /* set a pad's direction: 1 an output */
#define CPM_CAM_PAD_LEVEL       4               /* set its level */
#define CPM_CAM_RAIL_SWITCH     2               /* a supply on or off */
#define CPM_CAM_RAIL_SELECT     4               /* its voltage set, as a selector */
#define CPM_CAM_CLK_RATE        5               /* LPCM's operation: payload 1 the rate in Hz */

static inline bool
cpm_cam_pad_ok(uint16_t pad)
{
	return pad == CPM_CAM_PAD_VANA || pad == CPM_CAM_PAD_VDIG || pad == CPM_CAM_PAD_SLG || pad == CPM_CAM_PAD_BB ||
	       pad == CPM_CAM_PAD_BUCK;
}

static inline const char *
cpm_cam_set(struct cpm_client *c, uint8_t target, uint8_t cmd, uint16_t nr, uint32_t value, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { (uint32_t)target << 24 | (uint32_t)cmd << 16 | nr, value, 0 };
	uint32_t r[CPM_PAYLOAD_WORDS];
	const char *why = cpm_call(c, CPM_AP_NONE, CPM_SVC_PMIC, p, r, polls);
	return why != NULL ? why : cpm_pmic_status(r[0] >> 24);
}

/* one of the five pads an output at that level, and read back */
static inline const char *
cpm_cam_pad(struct cpm_client *c, uint16_t pad, bool high, uint32_t polls)
{
	struct cpm_pmic_pad is;
	const char *why;

	if (!cpm_cam_pad_ok(pad)) {
		return "not one of the cameras' pads: not sent";
	}
	why = cpm_cam_set(c, CPM_PMIC_PAD, CPM_CAM_PAD_DIRECTION, pad, 1, polls);
	if (why == NULL) {
		why = cpm_cam_set(c, CPM_PMIC_PAD, CPM_CAM_PAD_LEVEL, pad, high, polls);
	}
	if (why == NULL) {
		why = cpm_pmic_pad_read(c, pad, &is, polls);
	}
	if (why == NULL && (!is.output || is.high != high)) {
		why = "the PMIC's pad did not take the level";
	}
	return why;
}

/* the sensors' interface supply */
static inline const char *
cpm_cam_io(struct cpm_client *c, bool on, uint32_t polls)
{
	bool is = false;
	uint32_t selector = 0;
	const char *why = cpm_pmic_rail_step(c, CPM_PMIC_COUNT_RAIL, &selector, polls);

	if (why == NULL && selector != CPM_PMIC_LDO1S_STEP) {
		return "the second power chip's supplies are not numbered as this kernel numbers them: not touched";
	}
	if (why == NULL) {
		why = cpm_pmic_rail_is_on(c, CPM_CAM_IO, &is, polls);
	}

	if (why == NULL && on) {
		why = cpm_pmic_get(c, CPM_PMIC_RAIL, CPM_PMIC_RAIL_STEP, CPM_CAM_IO, &selector, polls);
		if (why == NULL && selector != CPM_CAM_IO_SELECTOR) {
			if (is) {
				return "the cameras' interface supply is on at another voltage: left alone";
			}
			why = cpm_cam_set(c, CPM_PMIC_RAIL, CPM_CAM_RAIL_SELECT, CPM_CAM_IO, CPM_CAM_IO_SELECTOR, polls);
			if (why == NULL) {
				why = cpm_pmic_get(c, CPM_PMIC_RAIL, CPM_PMIC_RAIL_STEP, CPM_CAM_IO, &selector, polls);
			}
			if (why == NULL && selector != CPM_CAM_IO_SELECTOR) {
				why = "the cameras' interface supply did not take 1.85 V: not switched on";
			}
		}
	}
	if (why == NULL && is != on) {
		why = cpm_cam_set(c, CPM_PMIC_RAIL, CPM_CAM_RAIL_SWITCH, CPM_CAM_IO, on, polls);
		if (why == NULL) {
			why = cpm_pmic_rail_is_on(c, CPM_CAM_IO, &is, polls);
		}
		if (why == NULL && is != on) {
			why = "the cameras' interface supply did not switch";
		}
	}
	return why;
}

/* mclk: the sensor clock's number as the pads are named, 1, 2, 3 or 6 */
static inline const char *
cpm_cam_mclk(struct cpm_client *c, unsigned mclk, bool running, uint32_t polls)
{
	uint8_t id;
	const char *why = NULL;

	switch (mclk) {
	case 1: id = 0x27; break;
	case 2: id = 0x28; break;
	case 3: id = 0x29; break;
	case 6: id = 0x2c; break;
	default: return "not one of the cameras' clocks: not sent";
	}
	if (running) {
		why = cpm_lpcm(c, CPM_LPCM_SET_CLK, CPM_CAM_MCLK_BLOCK, id, CPM_CAM_CLK_RATE, CPM_CAM_MCLK_HZ, polls);
	}
	return why != NULL ? why : cpm_clock(c, CPM_CAM_MCLK_BLOCK, id, running, polls);
}

#endif /* _HAKIOS_CPM_CAM_H_ */
