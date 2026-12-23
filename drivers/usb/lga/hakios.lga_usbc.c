/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's USB-C connector: which way the plug is in, whether one is in at all, what it offers, and whether D+ and
 * D- reach the phone. The port controller is part of the MAX77779, on the SPMI bus (hakios.lga_spmi.c); what is done at a
 * look is hakios.lga_usbc_run.h, plain C with the port's rules and the chips' registers under drivers/usb/typec, run on a
 * computer with a made-up phone, cable and computer (tools/lga-usbc-test.sh). Here are the thread, the interrupt's line
 * and the way to the other drivers. docs/pixel10-usbc.md has the facts and their sources.
 *
 *   lga_usbc=0   nothing
 *   lga_usbc=1   a look: the port read and every change said
 *   lga_usbc=2   ... the USB link told when the cable goes and comes, the battery's driver what is on it. The default
 *                where this driver is built: up to here nothing is written to any chip
 *   lga_usbc=3   ... two of the repeater's supplies (LDO 19 and LDO 11 of the main power chip) turned on, if a plug is in
 *                and they are off, as they are thought to be after a start without fastboot. Also needs lga_cpm=3
 *   lga_usbc=4   ... the switch between the connector's D+/D- and the phone closed, if a plug is in and it is open
 *   lga_usbc=5   ... the CC lines set to "sink", if nothing is plugged in and the port shows none
 *   lga_usbc=6   ... the port controller's interrupt (pad 0x27) used, and the port looked at every 2 s instead of 2 to 4
 *                times a second. Also needs lga_gpio=2
 * Reading needs lga_spmi=2 and the writes of 4 to 6 lga_spmi=3: without the first nothing here runs, and one line says
 * so. The repeater and its supplies are read if lga_i2c=3 and lga_cpm=3 are there. A step is undone by a restart without
 * it; nothing written here outlasts the power being taken from the chips.
 *
 * Never: the charger's limits, a voltage asked for (USB-PD), VBUS or VCONN given, the SBU pins (the secure chip's debug
 * lines). The list of the writes there are is hakios.max77779_tcpc_gate.h's.
 *
 * Not run on a phone.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <machine/atomic.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.gic.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_i2c.h"
#include "hakios.lga_spmi.h"
#include "hakios.lga_usbc.h"
#include "hakios.lga_usbc_run.h"
#include "hakios.max77779_fg.h"

#define STEP_DEFAULT            LGA_USBC_TELL
#define START_WAIT_MS           1200            /* the buses' own starts, at the same rank as this one's and in no order with it */
#define REPEATER_BUS            10
/* the port controller's interrupt: a pad of the always-on pin controller, low while an alert stands, and the SPI the
 * controller's irq-pad-mapping gives that pad (611) */
#define IRQ_PAD                 0x27
#define IRQ_INTID               (32 + 611)

/* the link's (hakios.dwc3.c) */
void hakios_usb_gadget_vbus(bool present);
bool hakios_usb_gadget_host(void);

static LCK_GRP_DECLARE(usbc_group, "hakios.lga_usbc");
static LCK_MTX_DECLARE(usbc_lock, &usbc_group);          /* usbc, and with it the port controller */
static struct lga_usbc usbc;
static bool running;                                    /* the chip is there, and looked at */
static uint32_t arrived, no_host, want_say;             /* set from elsewhere, taken by the thread */
static bool line_on, line_held;                         /* the interrupt's line: attached; masked until the chip is served */

static const char *
tcpc_read(void *ctx __unused, uint16_t reg, uint8_t *buf, size_t n)
{
	return hakios_lga_spmi_read(LGA_SPMI_TYPEC, reg, buf, n);
}

static const char *
tcpc_write(void *ctx __unused, uint16_t reg, const uint8_t *buf, size_t n)
{
	return hakios_lga_spmi_typec_write(reg, buf, n);
}

static const char *
repeater_read(void *ctx __unused, uint8_t reg, uint8_t *v)
{
	return hakios_lga_i2c_transfer(REPEATER_BUS, TUSB2E11_ADDR, &reg, 1, v, 1);
}

static const char *
charger_sees_vbus(bool *there)
{
	uint8_t ok;
	const char *why = hakios_lga_spmi_read(LGA_SPMI_CHARGER, MAX77779_CHG_INT_OK, &ok, 1);

	if (why == NULL) {
		*there = (ok & MAX77779_CHG_CHGIN_OK) != 0;
	}
	return why;
}

static const struct lga_usbc_ops ops = {
	.tcpc = { tcpc_read, tcpc_write, NULL },
	.repeater = { repeater_read, NULL },
	.rail_on = hakios_lga_cpm_rail_is_on,
	.rail_turn_on = hakios_lga_cpm_rail_turn_on,
	.charger_sees_vbus = charger_sees_vbus,
	.host = hakios_usb_gadget_host,
	.link = hakios_usb_gadget_vbus,
	.say = say,
};

static uint64_t
now_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

static void
wake(uint32_t *flag)
{
	os_atomic_store(flag, 1, release);
	thread_wakeup((event_t)&arrived);
}

/* the line stays up until the chip's alerts are cleared, over a bus that sleeps: held back here, let go by the thread */
static void
irq_arrived(void *context __unused, uint32_t intid)
{
	gic_v3_spi_mask(intid);
	wake(&arrived);
}

static void
line_off(const char *because)
{
	if (line_on) {
		gic_v3_spi_detach(IRQ_INTID);
		(void)hakios_lga_gpio_no_irq(LGA_GPIO_CPM, IRQ_PAD);
		line_on = line_held = false;
	}
	lga_usbc_unlisten(&usbc, because);
}

/* after a turn: the line attached once the chip's masks are set, and let through again once its alerts are cleared */
static void
line_follow(void)
{
	const char *why;

	if (!usbc.listening || usbc.failures != 0) {
		return;
	}
	if (!line_on) {
		why = hakios_lga_gpio_low_irq(LGA_GPIO_CPM, IRQ_PAD);
		if (why == NULL && gic_v3_spi_attach(IRQ_INTID, false, irq_arrived, NULL) != KERN_SUCCESS) {
			(void)hakios_lga_gpio_no_irq(LGA_GPIO_CPM, IRQ_PAD);
			why = "the GIC does not give the line";
		}
		if (why != NULL) {
			line_off(why);
			return;
		}
		line_on = true;
	} else if (line_held) {
		line_held = false;
		(void)hakios_lga_gpio_irq_done(LGA_GPIO_CPM, IRQ_PAD);
		gic_v3_spi_unmask(IRQ_INTID);
	}
}

static uint32_t
turn(void)
{
	uint64_t now = now_ms();
	uint32_t wait;

	lck_mtx_lock(&usbc_lock);
	if (os_atomic_xchg(&arrived, 0, acquire) != 0) {
		line_held = true;
		if (!lga_usbc_woken(&usbc, now)) {
			line_off("more of them than a cable makes");
		}
	}
	if (os_atomic_xchg(&no_host, 0, acquire) != 0) {
		lga_usbc_no_host(&usbc);
	}
	wait = lga_usbc_turn(&usbc, now);
	line_follow();
	if (os_atomic_xchg(&want_say, 0, acquire) != 0) {
		lga_usbc_say_state(&usbc, say);
		lga_usbc_say_path(&usbc);
	}
	lck_mtx_unlock(&usbc_lock);
	return wait;
}

static bool
called(void)
{
	return os_atomic_load(&arrived, acquire) != 0 || os_atomic_load(&no_host, acquire) != 0 || os_atomic_load(&want_say, acquire) != 0;
}

static void
usbc_thread(void *arg __unused, wait_result_t w __unused)
{
	struct max77779_tcpc_id id;
	const char *why;

	IOSleep(START_WAIT_MS);
	why = max77779_tcpc_identify(&ops.tcpc, &id);
	if (why != NULL) {
		say("lga_usbc: the USB-C port is not watched: %s\n", why);
		thread_terminate(current_thread());
		return;
	}
	say("lga_usbc: the port controller: vendor %x product %x revision %x; lga_usbc=%u\n", id.vendor, id.product, id.revision,
	    usbc.step);
	os_atomic_store(&running, true, release);
	for (;;) {
		uint32_t wait = turn();

		assert_wait_timeout((event_t)&arrived, THREAD_UNINT, wait, NSEC_PER_MSEC);
		if (called()) {                         /* between the turn and the wait */
			thread_wakeup((event_t)&arrived);
		}
		thread_block(THREAD_CONTINUE_NULL);
	}
}

void
hakios_lga_usbc_console(const char *arg)
{
	if (!os_atomic_load(&running, acquire)) {
		say("lga_usbc: the port is not watched (lga_usbc=, lga_spmi=2)\n");
	} else if (*arg != 0) {
		say("lga_usbc: this driver never opens the switch: pull the cable\n");
	} else {
		wake(&want_say);
	}
}

void
hakios_lga_usbc_no_host(void)
{
	if (os_atomic_load(&running, acquire)) {
		wake(&no_host);
	}
}

/* what the battery's driver asks: false when nothing is on the port, or it is not known */
bool
hakios_typec_offer(struct typec_offer *offer)
{
	bool there;

	lck_mtx_lock(&usbc_lock);
	there = usbc.offered;
	*offer = usbc.offer;
	lck_mtx_unlock(&usbc_lock);
	return there;
}

__startup_func
static void
lga_usbc_init_driver(void)
{
	uint32_t step = STEP_DEFAULT;
	thread_t thread;

	(void)PE_parse_boot_argn("lga_usbc", &step, sizeof(step));
	if (step == LGA_USBC_OFF) {
		return;
	}
	lga_usbc_init(&usbc, &ops, step);
	if (kernel_thread_start(usbc_thread, NULL, &thread) != KERN_SUCCESS) {
		say("lga_usbc: no thread: the USB-C port is not watched\n");
		return;
	}
	thread_set_thread_name(thread, "lga-usbc");
	thread_deallocate(thread);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_usbc_init_driver);
