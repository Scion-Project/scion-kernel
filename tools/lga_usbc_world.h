/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's USB-C driver stands on in tools/lga_usbc_test.c: the kernel's thread, clock, locks and log, and the
 * phone's other drivers as it calls them, all in front of the made-up phone (tools/lga_usbc_phone.h). The driver's thread
 * runs beside the test and gets time when the test lets some pass: run().
 */
#ifndef LGA_USBC_WORLD_H
#define LGA_USBC_WORLD_H

#ifdef __APPLE__
#define _XOPEN_SOURCE   600             /* macOS has the switch between the two sides only for who asks for it */
#define _DARWIN_C_SOURCE
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>
#ifdef __APPLE__
#pragma clang diagnostic ignored "-Wdeprecated-declarations"   /* it calls that switch old */
#endif
#include "lga_usbc_kernel.h"
#include "hakios.gic.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_i2c.h"
#include "hakios.lga_spmi.h"
#include "hakios.lga_usbc.h"
#include "hakios.typec_offer.h"
#include "lga_usbc_phone.h"

void test_starts(void);
void hakios_usb_gadget_vbus(bool present);
bool hakios_usb_gadget_host(void);

static unsigned checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* ---- the command line and the log ---- */

static struct { int usbc, spmi, gpio; } args;          /* usbc -1: not given */
static char log_text[200000];
static size_t log_len;

int
say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(log_text + log_len, sizeof(log_text) - log_len, fmt, ap);
	va_end(ap);
	log_len += (size_t)n;
	CHECK(log_len < sizeof(log_text) - 1000, "a log that does not run away");
	return n;
}

static unsigned
said(const char *what)
{
	unsigned n = 0;
	for (const char *at = log_text; (at = strstr(at, what)) != NULL; at++) {
		n++;
	}
	return n;
}

bool
PE_parse_boot_argn(const char *name, void *value, int size)
{
	CHECK(strcmp(name, "lga_usbc") == 0 && size == 4, "the driver's own argument");
	if (args.usbc < 0) {
		return false;
	}
	memcpy(value, &args.usbc, 4);
	return true;
}

/* ---- the thread, and time ---- */

static ucontext_t test_side, driver_side;
static char stack[256 * 1024];
static void (*thread_body)(void *, wait_result_t);
static bool thread_there, thread_ended, woken;
static uint32_t run_until, wait_until;
static int locks;

static void
body(void)
{
	thread_body(NULL, 0);
	thread_ended = true;
	for (;;) {
		swapcontext(&driver_side, &test_side);
	}
}

kern_return_t
kernel_thread_start(void (*f)(void *, wait_result_t), void *arg, thread_t *thread)
{
	(void)arg;
	thread_body = f;
	getcontext(&driver_side);
	driver_side.uc_stack.ss_sp = stack;
	driver_side.uc_stack.ss_size = sizeof(stack);
	makecontext(&driver_side, body, 0);
	thread_there = true;
	*thread = (thread_t)&thread_there;
	return KERN_SUCCESS;
}

/* a millisecond passes; the test's side goes on when its time is over */
static void
one_ms(void)
{
	while (ph.ms >= run_until) {
		swapcontext(&driver_side, &test_side);
	}
	phone_ms();
}

static void
run(uint32_t ms)
{
	run_until = ph.ms + ms;
	if (thread_there && !thread_ended) {
		swapcontext(&test_side, &driver_side);
	}
	while (ph.ms < run_until) {
		phone_ms();
	}
}

void thread_set_thread_name(thread_t t, const char *name) { (void)t; (void)name; }
void thread_deallocate(thread_t t) { (void)t; }
thread_t current_thread(void) { return NULL; }
void
thread_terminate(thread_t t)
{
	(void)t;
	thread_ended = true;
	for (;;) {
		swapcontext(&driver_side, &test_side);
	}
}

void
assert_wait_timeout(event_t e, int how, uint32_t n, uint64_t unit)
{
	(void)e; (void)how;
	CHECK(unit == NSEC_PER_MSEC && n > 0 && n <= 2000, "a wait that ends");
	wait_until = ph.ms + n;
	woken = false;
}

void thread_wakeup(event_t e) { (void)e; woken = true; }

void
thread_block(void *continuation)
{
	(void)continuation;
	CHECK(locks == 0, "no lock kept over the wait");
	while (!woken && ph.ms < wait_until) {
		one_ms();
	}
}

void
IOSleep(unsigned ms)
{
	CHECK(locks == 0, "no lock kept over a sleep");
	for (uint32_t end = ph.ms + ms; ph.ms < end;) {
		one_ms();
	}
}

void delay(int us) { (void)us; }
uint64_t mach_absolute_time(void) { return (uint64_t)ph.ms * NSEC_PER_MSEC; }
void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
void lck_mtx_lock(lck_mtx_t *m) { CHECK(!m->held, "a lock taken once"); m->held = 1; locks++; }
void lck_mtx_unlock(lck_mtx_t *m) { CHECK(m->held, "a lock given back"); m->held = 0; locks--; }

/* ---- the phone's other drivers ---- */

const char *
hakios_lga_spmi_read(uint8_t device, uint16_t addr, uint8_t *buf, size_t n)
{
	if (args.spmi < 2) {
		return "lga_spmi=2 is not on the command line";
	}
	CHECK(addr + n <= 256 && n >= 1 && n <= 16, "a read one command holds");
	CHECK(addr > 0x86 || addr + n <= 0x86, "0x86 is not read: what reading it does is not known");
	if (ph.dead) {
		return "no device answered at that address";
	}
	ph.reads++;
	if (device == LGA_SPMI_CHARGER) {
		CHECK(addr == 0xb6 && n == 1, "of the charger, whether it sees its input");
		buf[0] = ph.vbus ? 0x40 : 0;
		return NULL;
	}
	CHECK(device == 4, "the port controller");
	memcpy(buf, ph.reg + addr, n);
	if (ph.ones) {
		memset(buf, 0xff, n);
	}
	return NULL;
}

const char *
hakios_lga_spmi_typec_write(uint16_t reg, const uint8_t *bytes, size_t n)
{
	if (args.spmi < 3) {
		return "lga_spmi=3 is not on the command line";
	}
	if (ph.dead) {
		return "no device answered at that address";
	}
	phone_write((uint8_t)reg, bytes, n);
	return NULL;
}

const char *
hakios_lga_i2c_transfer(unsigned bus, uint32_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	CHECK(bus == 10 && addr == 0x3e && ntx == 1 && nrx == 1, "the repeater: one register read, none written");
	ph.i2c_asked++;
	if (!ph.i2c_ready) {
		return "lga_i2c=3 is not on the command line";
	}
	CHECK(phone_repeater() || !ph.rail_known, "a repeater known to be without power, or just given it, is not asked");
	if (!phone_repeater()) {
		return "nobody answered";
	}
	rx[0] = tx[0] == 0xb2 ? (ph.repeater_off ? 0x40 : 0) : tx[0] == 0xb0 ? 0x11 : 0;
	return NULL;
}

const char *
hakios_lga_cpm_rail_is_on(uint16_t rail, bool *on)
{
	CHECK(rail == 31 || rail == 23, "one of the repeater's two supplies on the main chip");
	*on = rail == 31 ? ph.rail33 : ph.rail12;
	return ph.rail_known ? NULL : "lga_cpm=3 is not on the command line";
}

const char *
hakios_lga_cpm_usb_rails_on(void)
{
	CHECK(!ph.rail33 || !ph.rail12, "only when one is off");
	CHECK(args.usbc >= 3 && ph.rail_known && ph.vbus, "from step 3 on, known to be off, with a cable in");
	ph.rail_asks++;
	if (ph.rail_refused) {
		return "a supply is off and does not stand at its stock voltage: none is turned on";
	}
	ph.rail33 = ph.rail12 = true;
	ph.powered_at = ph.ms;
	return NULL;
}

const char *
hakios_lga_gpio_low_irq(enum lga_gpio_bank bank, uint32_t pad)
{
	CHECK(bank == LGA_GPIO_CPM && pad == 0x27, "the port controller's pad");
	if (args.gpio < 2) {
		return "lga_gpio=2 is not on the command line";
	}
	ph.pad_on = true;
	return NULL;
}

const char *
hakios_lga_gpio_irq_done(enum lga_gpio_bank bank, uint32_t pad)
{
	CHECK(bank == LGA_GPIO_CPM && pad == 0x27, "the port controller's pad");
	CHECK(ph.masked, "the pad cleared before the line is let through");
	ph.pad_dones++;
	return NULL;
}

const char *
hakios_lga_gpio_no_irq(enum lga_gpio_bank bank, uint32_t pad)
{
	CHECK(bank == LGA_GPIO_CPM && pad == 0x27, "the port controller's pad");
	ph.pad_on = false;
	return NULL;
}

static bool gic_refuses;

kern_return_t
gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *, uint32_t), void *context)
{
	CHECK(intid == 643 && !edge && !ph.attached, "SPI 611, a level");
	if (gic_refuses) {
		return KERN_FAILURE;
	}
	ph.handler = handler;
	ph.ctx = context;
	ph.attached = true;
	ph.masked = false;
	return KERN_SUCCESS;
}

void gic_v3_spi_detach(uint32_t intid) { CHECK(intid == 643 && ph.attached, "detached once"); ph.attached = false; }
void gic_v3_spi_mask(uint32_t intid) { CHECK(intid == 643, "its line"); ph.masked = true; }
void gic_v3_spi_unmask(uint32_t intid) { CHECK(intid == 643 && ph.attached, "its line"); ph.masked = false; }

void
hakios_usb_gadget_vbus(bool present)
{
	ph.link_told = present ? 1 : 0;
	ph.told_at = ph.ms;
}

bool hakios_usb_gadget_host(void) { return ph.configured; }

#endif /* LGA_USBC_WORLD_H */
