/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's Bluetooth, what is decided before anything is touched (hakios.lga_bt.c does it): how far each lga_bt=N goes,
 * the order and the waits of its power, and the phone's address in the order a controller takes it. Plain C, no kernel
 * headers: tools/lga-bt-test.sh.
 */
#ifndef _HAKIOS_LGA_BT_PLAN_H_
#define _HAKIOS_LGA_BT_PLAN_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LGA_BT_STEPS            7

struct lga_bt_plan {
	bool port;                              /* the serial port powered and found */
	bool loop;                              /* ... and heard by itself, nothing at its pads */
	bool power;                             /* the chip switched on */
	bool patch;                             /* its patch is needed: read before anything of the chip's has power */
	bool address;                           /* ... and so is the phone's own address: without it, it is not switched on */
	bool talk;                              /* hakios_bcm_bt_run() is called with this step */
};

/* lga_bt=N; false: no such step, and nothing is done */
static inline bool
lga_bt_plan(uint32_t step, struct lga_bt_plan *plan)
{
	if (step < 1 || step > LGA_BT_STEPS) {
		return false;
	}
	*plan = (struct lga_bt_plan){ .port = step >= 2, .loop = step >= 3, .power = step >= 4, .talk = step >= 5,
		.patch = step >= 6, .address = step >= 7 };
	return true;
}

/*
 * On: the low-energy half let run, the switch off for long enough to be a reset, then on, and the time the chip takes until
 * it hears its serial port. Off: the switch alone; the other line goes back to what it was found as (hakios.lga_bt_hw.c).
 */
enum lga_bt_line { LGA_BT_LINE_POWER, LGA_BT_LINE_LE };

struct lga_bt_power_step {
	uint8_t line;                           /* enum lga_bt_line */
	bool high;
	uint16_t then_ms;
};

static const struct lga_bt_power_step lga_bt_power_on[] = {
	{ LGA_BT_LINE_LE, true, 0 },
	{ LGA_BT_LINE_POWER, false, 30 },
	{ LGA_BT_LINE_POWER, true, 100 },
};
#define LGA_BT_POWER_ON_STEPS   (sizeof(lga_bt_power_on) / sizeof(lga_bt_power_on[0]))
#define LGA_BT_OFF_MS           30

/* an address as written (first byte first) into HCI's order (last byte first) */
static inline void
lga_bt_hci_order(const uint8_t written[6], uint8_t hci[6])
{
	for (size_t i = 0; i < 6; i++) {
		hci[i] = written[5 - i];
	}
}

#endif /* _HAKIOS_LGA_BT_PLAN_H_ */
