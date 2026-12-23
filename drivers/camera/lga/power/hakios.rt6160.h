/* SPDX-License-Identifier: MIT-0 */
/*
 * Richtek's RT6160, the buck-boost converter in front of the Pixel 10's camera supplies: 3.2 V and no other voltage.
 * A pad switches it on (hakios.cpm_cam.h's CPM_CAM_PAD_BB); its registers are lost each time it goes off, so the
 * voltage and the mode are set after every switching on, before any supply behind it is used.
 *
 * Plain C; tools/lga_cam_test.c runs it against a model of the chip (tools/lga-cam-test.sh).
 *
 * Sources, read for the facts, no code taken: Linux's GPL-2.0 driver (drivers/regulator/rt6160-regulator.c: the registers,
 * the vendor's number, 25 mV steps from 2.025 V, which of the two voltage registers is used when the chip's VSEL input is
 * high, the 100 us before it answers); the phone's stock device tree, Google's factory image CP3A.261005.005: 3.2 V, forced PWM, 2 ms
 * to settle. Not yet run on a phone.
 */
#ifndef _HAKIOS_RT6160_H_
#define _HAKIOS_RT6160_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RT6160_ADDR             0x77
#define RT6160_CONTROL          0x01
#define RT6160_CONTROL_PWM      0x08            /* forced: never pulse-skipping */
#define RT6160_ID               0x03
#define RT6160_ID_VENDOR        0xa0            /* in 7:4; the RT6166, whose steps start elsewhere, has 0xb0 */
#define RT6160_VOLTAGE          0x05
#define RT6160_3V2              47              /* (3200 mV - 2025 mV) / 25 mV */
#define RT6160_READY_US         100

struct rt6160 {
	/* one register; NULL when done, else why not */
	const char *(*rd)(void *ctx, uint8_t reg, uint8_t *value);
	const char *(*wr)(void *ctx, uint8_t reg, uint8_t value);
	void *ctx;
};

/* NULL with the converter known and at 3.2 V; *id as read whenever it was */
static inline const char *
rt6160_set(const struct rt6160 *r, uint8_t *id)
{
	uint8_t control = 0, voltage = 0;
	const char *why = r->rd(r->ctx, RT6160_ID, id);
	if (why != NULL) {
		return why;
	}
	if ((*id & 0xf0) != RT6160_ID_VENDOR) {
		return "the chip at the cameras' converter's address is not an RT6160";
	}
	if ((why = r->wr(r->ctx, RT6160_VOLTAGE, RT6160_3V2)) != NULL || (why = r->rd(r->ctx, RT6160_VOLTAGE, &voltage)) != NULL) {
		return why;
	}
	if ((voltage & 0x7f) != RT6160_3V2) {
		return "the cameras' converter did not take 3.2 V";
	}
	if ((why = r->rd(r->ctx, RT6160_CONTROL, &control)) != NULL) {
		return why;
	}
	return r->wr(r->ctx, RT6160_CONTROL, control | RT6160_CONTROL_PWM);
}

#endif /* _HAKIOS_RT6160_H_ */
