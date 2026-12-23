/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's Bluetooth (frankel: the other half of Wi-Fi's chip, Broadcom's BCM4383 revision a3, on a serial port of the
 * Tensor G5): this phone's half. What every phone with such a chip shares is drivers/bluetooth/bcm (hakios.bcm_bt.h): the
 * conversation, the patch sent, the rate, and what the USB console and iOS open. This file gives it a powered chip, takes it
 * as far as asked, and switches the chip off.
 *
 *   lga_bt=1   a look: the serial port's subsystem and the chip's two power lines, read. Nothing switched
 *   lga_bt=2   the port powered, its set of pads made a serial port, the block found. Nothing at the pads
 *   lga_bt=3   ... bytes through its own loop, inside the block
 *   lga_bt=4   the pads the port's and the chip switched on; whether it says it is ready to hear
 *   lga_bt=5   ... HCI_Reset, its version and its name: the chip's ROM
 *   lga_bt=6   ... the phone's own patch sent, and the version again
 *   lga_bt=7   ... 4 Mbaud with flow control, the phone's own address, and the chip kept for the USB console's "bt" and for
 *              iOS (bt_baud=, bt_scan=, bt_tty=: hakios.bcm_bt.c)
 *   lga_bt_power=1    without it steps 4 to 7 do nothing: they set two pads of the main power chip (hakios.cpm_bt_pad.h)
 *   lga_bt_alone=1    steps 4 to 7 without waiting for Wi-Fi
 * Off by default. Every failure, and the end of steps 2 to 6, leaves the chip without power, its pads as they were found and
 * the port's clocks stopped.
 *
 * It needs lga_cpm=3 and lga_gpio=2, and from step 6 on the phone's storage. Steps 4 and up wait until Wi-Fi's station is
 * there (lga_wifi=5): on a Pixel 10 Pro, Anders Madsen's port (MIT; NOTICE) always brought Bluetooth up on a chip whose Wi-Fi
 * half already ran, and nobody has seen it work the other way. Wi-Fi's own power switch is not touched.
 *
 * The address: read only, never said, never made up. Step 7 does not switch the chip on without it, and does not hand over a
 * chip that does not say it has it. No address of anybody else's and no name is in the log either (say_no_address).
 *
 * Compiled; run on a computer with a simulated port and chip (tools/lga-bt-test.sh, tools/bcm-link-test.sh,
 * tools/dw-uart-test.sh). Not run on a phone: docs/pixel10-bluetooth.md has the first runs, step by step.
 */
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.sta.h>
#include <sys/hakios.xnu.h>
#include "hakios.bcm_bt.h"
#include "hakios.lga_board.h"
#include "hakios.lga_bt_internal.h"
#include "hakios.lga_bt_plan.h"

#define START_WAIT_MS           2500            /* after the CPM's, the pads' and Wi-Fi's own start */
#define WIFI_WAIT_S             420             /* its firmware is read from the phone's storage first */
#define WIFI_STEP               5               /* lga_wifi='s step that keeps the chip up */

static uint32_t step;                           /* lga_bt= */
static struct lga_bt_plan plan;

static struct hakios_bcm_bt_port port = {
	.whole_layer = true,
	.link = { .ops = &lga_bt_link_ops, .chip = "BCM4383", .say_no_address = true, .address_required = true,
		  .baud = LGA_BT_FIRST_BAUD },
	.power_on = lga_bt_chip_on, .power_off = lga_bt_chip_off, .clear_to_send = lga_bt_clear_to_send,
	.patch = lga_bt_patch, .address = lga_bt_address,
};

/* true: the chip's other half runs, or is not to be waited for */
static bool
wifi_is_up(void)
{
	uint32_t alone = 0, wifi = 0;

	PE_parse_boot_argn("lga_bt_alone", &alone, sizeof(alone));
	if (alone == 1) {
		say("lga_bt: lga_bt_alone=1: Wi-Fi is not waited for\n");
		return true;
	}
	PE_parse_boot_argn("lga_wifi", &wifi, sizeof(wifi));
	if (wifi != WIFI_STEP) {
		say("lga_bt: Wi-Fi is not brought up in this run (lga_wifi=%u): the chip is left alone (lga_bt_alone=1 goes on)\n", WIFI_STEP);
		return false;
	}
	for (unsigned waited = 0; !hakios_sta_present(); waited++) {
		if (waited == WIFI_WAIT_S) {
			say("lga_bt: no Wi-Fi after %u s: the chip is left alone\n", WIFI_WAIT_S);
			return false;
		}
		delay_for_interval(1, NSEC_PER_SEC);
	}
	return true;
}

/* everything the chip will need, before it or its port has power */
static bool
prepared(void)
{
	uint32_t allowed = 0;
	uint64_t size;
	char name[64];

	if (!plan.power) {
		return true;
	}
	if (!PE_parse_boot_argn("lga_bt_power", &allowed, sizeof(allowed)) || allowed != 1) {
		say("lga_bt: step %u switches the chip on: not without lga_bt_power=1\n", step);
		return false;
	}
	return (!plan.address || lga_bt_read_address()) && (!plan.patch || lga_bt_patch(name, sizeof(name), &size) != NULL) &&
	       wifi_is_up();
}

static void
run(void)
{
	bool kept = false;

	say("lga_bt: lga_bt=%u: the Pixel 10's BCM4383, its Bluetooth half (docs/pixel10-bluetooth.md)\n", step);
	if (!lga_board_is_phone()) {
		say("lga_bt: this is not the phone: nothing is done\n");
		return;
	}
	lga_bt_look();
	if (!plan.port || !prepared()) {
		return;
	}
	if (lga_bt_port_on() && (!plan.loop || lga_bt_port_loop()) && plan.power && lga_bt_chip_on()) {
		kept = plan.talk && hakios_bcm_bt_run(&port, step);
		if (!kept) {
			lga_bt_chip_off("the steps are over");
		}
	}
	if (!kept) {
		lga_bt_port_off();
	}
	say("lga_bt: lga_bt=%u is over: %s\n", step, kept ? "THE CHIP IS UP, and iOS may have it" : "nothing of it has power");
}

static void
runs(__unused void *parameter, __unused wait_result_t result)
{
	run();
	thread_terminate(current_thread());
}

/* a thread of its own: the waits are long */
static void
start(__unused thread_call_param_t a, __unused thread_call_param_t b)
{
	thread_t thread;

	if (kernel_thread_start(runs, NULL, &thread) != KERN_SUCCESS) {
		say("lga_bt: no thread: nothing started\n");
		return;
	}
	thread_set_thread_name(thread, "lga-bt");
	thread_deallocate(thread);
}

__startup_func
static void
lga_bt_init(void)
{
	static thread_call_t start_call;
	uint64_t deadline;

	if (!PE_parse_boot_argn("lga_bt", &step, sizeof(step)) || step == 0) {
		return;
	}
	if (!lga_bt_plan(step, &plan)) {
		say("lga_bt: no step %u: nothing started\n", step);
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_bt: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_bt_init);
