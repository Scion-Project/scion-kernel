/* SPDX-License-Identifier: MIT-0 */
/*
 * The Tensor G5's half of the USB device link (hakios.usb_glue.h), for the Pixel 10: this file reaches the port's
 * registers and asks the CPM (hakios.lga_cpm.c: clocks, resets, power domains); the order is hakios.lga_usb_seq.h, the
 * numbers hakios.lga_usb_port.h, both run on a computer by tools/lga-usb-test.sh. The controller and the link on it are
 * hakios.dwc3.c, shared with the Galaxy S9: the kernel's log and a line console on /dev/ttyACM0, high speed.
 *
 *   lga_usb=0    nothing
 *   lga_usb=1    a look: the state of the port's subsystem as the CPM gives it. Nothing switched, no register read
 *   lga_usb=2    ... the port and its USB 2.0 PHY on, in device mode
 *   lga_usb=3    ... the controller set up as a device, its pull-up off
 *   lga_usb=4    ... the pull-up on: a computer sees the phone
 *   lga_usb=5    ... the log sent, the console answered. The default where this driver is built
 * usb_gadget_fs=, usb_gadget_crlf= and the link's other settings are hakios.dwc3.c's. Without lga_cpm=3 the CPM is not
 * asked anything, so the port stays off, with a line that says so: its registers cannot be read before its clocks run
 * (the bus faults), and this kernel does not guess.
 *
 * A device and only a device: the controller's direction is always "device" and no host or OTG register is written. The
 * PHY tells the controller that VBUS is there, which switches no power. Nothing here writes the charger, the gauge, the
 * USB-C port controller or a supply.
 *
 * What is between the PHY and the computer (the repeater and its supplies, the switch on D+ and D-, the cable) is the
 * USB-C driver's, hakios.lga_usbc.c: it tells the link when the cable goes and comes, and says what of the way is open.
 * Without it (lga_usbc=0, or no lga_spmi=2) the cable coming out is not seen: the link rests until the host is back.
 *
 * Memory: the controller works in 1 MiB of the boot loader's own reservation (hakios.lga_usb_port.h says why), and only
 * if this kernel does not count that memory as its own. The SMMU in front of it is read and said, never written.
 *
 * Sources: the headers'. Written, compiled and tested on a computer; not run on a phone.
 */
#include <stdint.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/startup.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.kern.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_usb_seq.h"
#include "hakios.lga_usbc.h"
#include "hakios.usb_glue.h"

#define START_WAIT_MS           1000            /* after the CPM's own start, and the other blocks' */
#define STEPS                   5

static vm_offset_t cfg_va, dp_va;
static bool powered;                            /* lga_usb_power_on() got through: the registers can be reached */

static volatile uint32_t *
reg(enum lga_usb_space space, uint32_t off)
{
	return (volatile uint32_t *)((space == LGA_USB_DP ? dp_va : cfg_va) + off);
}

static uint32_t
port_rd(void *ctx __unused, enum lga_usb_space space, uint32_t off)
{
	return *reg(space, off);
}

static void
port_wr(void *ctx __unused, enum lga_usb_space space, uint32_t off, uint32_t v)
{
	*reg(space, off) = v;
}

static const char *
port_power(void *ctx __unused, uint8_t subsystem)
{
	return hakios_lga_cpm_power_set(subsystem, true);
}

static const char *
port_domain(void *ctx __unused, uint8_t group, uint8_t id)
{
	return hakios_lga_cpm_domain(group, id, true);
}

static const char *
port_clock(void *ctx __unused, uint8_t lpcm, uint8_t id, bool running)
{
	return hakios_lga_cpm_clock(lpcm, id, running);
}

static const char *
port_reset(void *ctx __unused, uint8_t lpcm, uint8_t id, bool released)
{
	return hakios_lga_cpm_reset(lpcm, id, released);
}

static const struct lga_usb_hw hw = {
	.rd32 = port_rd,
	.wr32 = port_wr,
	.power = port_power,
	.domain = port_domain,
	.clock = port_clock,
	.reset = port_reset,
};

/* step 1. The DWC3's registers are never readable yet: only the CPM knows whether they have a clock, and it is not asked
 * that much */
static bool
lga_look(usb_glue_say_t say_as, uint32_t flags __unused)
{
	uint32_t state = 0;
	const char *why = hakios_lga_cpm_power_get(lga_usb_port.subsystem, &state);

	if (why != NULL) {
		say_as("lga_usb: the CPM: %s\n", why);
	} else {
		say_as("lga_usb: subsystem %u is in state %u\n", lga_usb_port.subsystem, state);
	}
	return false;
}

/* what stands between the controller and its memory; false when it would refuse every access */
static bool
smmu_look(usb_glue_say_t say_as)
{
	static const char *const does[] = {
		[LGA_USB_SMMU_BYPASS] = "lets everything through",
		[LGA_USB_SMMU_REFUSES] = "is off and refuses everything",
		[LGA_USB_SMMU_TRANSLATES] = "translates (whether for the controller too is not known)",
		[LGA_USB_SMMU_CHANGING] = "is being switched",
	};
	vm_offset_t va = ml_io_map((vm_offset_t)LGA_USB_SMMU_PA, LGA_USB_SMMU_SIZE);
	uint32_t cr0, ack, gbpa;
	enum lga_usb_smmu now;

	if (va == 0) {
		return true;
	}
	cr0 = *(volatile uint32_t *)(va + LGA_USB_SMMU_CR0);
	ack = *(volatile uint32_t *)(va + LGA_USB_SMMU_CR0ACK);
	gbpa = *(volatile uint32_t *)(va + LGA_USB_SMMU_GBPA);
	now = lga_usb_smmu_does(cr0, ack, gbpa);
	say_as("lga_usb: the SMMU in front of it %s (CR0 %x, ACK %x, GBPA %x)\n", does[now], cr0, ack, gbpa);
	return now != LGA_USB_SMMU_REFUSES;
}

static int
lga_power_on(usb_glue_say_t say_as, uint32_t flags __unused)
{
	const char *why;

	if (cfg_va == 0) {
		cfg_va = ml_io_map((vm_offset_t)LGA_USB_CFG_PA, LGA_USB_CFG_SIZE);
	}
	if (dp_va == 0) {
		dp_va = ml_io_map((vm_offset_t)LGA_USB_DP_PA, LGA_USB_DP_SIZE);
	}
	if (cfg_va == 0 || dp_va == 0) {
		return ENOMEM;
	}
	why = lga_usb_power_on(&hw, &lga_usb_port);
	if (why != NULL) {
		say_as("lga_usb: the port stays off: %s\n", why);
		return ENXIO;
	}
	powered = true;
	return smmu_look(say_as) ? 0 : EACCES;
}

static int
lga_phy_on(usb_glue_say_t say_as, uint32_t flags __unused)
{
	const char *why;

	if (!powered) {
		return ENXIO;
	}
	why = lga_usb_phy_on(&hw, &lga_usb_port);
	if (why != NULL) {
		say_as("lga_usb: the PHY: %s\n", why);
		return EIO;
	}
	return 0;
}

static void
lga_phy_state(char *out, unsigned size)
{
	struct lga_usb_state s;

	if (!powered) {
		(void)snprintf(out, size, "the port is off");
		return;
	}
	s = lga_usb_state(&hw);
	(void)snprintf(out, size, "PHY %s, VBUS said %s, PLL x%u%s", s.enabled ? "on" : "off", s.vbus ? "there" : "gone", s.fb_div,
	    s.usb2_only ? ", USB 2.0 only" : "");
}

/* one register: on the way back to the loader the CPM is not asked anything */
static void
lga_phy_off(void)
{
	if (powered) {
		lga_usb_phy_stop(&hw);
	}
}

static const struct hakios_usb_glue lga_glue = {
	.name = "lga",
	.dwc3_pa = LGA_USB_DWC3_PA,
	.dwc3_size = LGA_USB_DWC3_SIZE,
	.start_ms = START_WAIT_MS,
	.tune = &lga_dwc3_tune,
	.dma_pa = LGA_USB_DMA_PA,
	.dma_size = LGA_USB_DMA_SIZE,
	.look = lga_look,
	.power_on = lga_power_on,
	.phy_on = lga_phy_on,
	.phy_state = lga_phy_state,
	.phy_off = lga_phy_off,
	.cable_console = hakios_lga_usbc_console,
	.cable_close = hakios_lga_usbc_no_host,
};

/* the controller's window is not memory this kernel gives to anyone */
static bool
window_free(void)
{
	if (!lga_usb_window_ok(LGA_USB_DMA_PA, LGA_USB_DMA_SIZE, PAGE_SIZE)) {
		return false;
	}
	for (uint64_t off = 0; off < LGA_USB_DMA_SIZE; off += PAGE_SIZE) {
		if (pmap_valid_address(LGA_USB_DMA_PA + off)) {
			return false;
		}
	}
	return true;
}

__startup_func
static void
lga_usb_init(void)
{
	uint32_t steps = STEPS;

	(void)PE_parse_boot_argn("lga_usb", &steps, sizeof(steps));
	if (steps == 0) {
		return;
	}
	if (!window_free()) {
		say("lga_usb: %llx is this kernel's own memory here: nothing started\n", LGA_USB_DMA_PA);
		return;
	}
	hakios_usb_gadget_start(&lga_glue, steps, 0);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_usb_init);
