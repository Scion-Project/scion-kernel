/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's Bluetooth: its serial port and the lines that switch it on. The port itself is plain C
 * (drivers/soc/uart/hakios.dw_uart.h), run on a computer against a model (tools/dw-uart-test.sh); this file is where it is,
 * its power, its pads and the chip's. Power, clocks, the reset and the chip's two lines are asked of hakios.lga_cpm.c, the
 * pads of hakios.lga_gpio.c: this file writes to no other block than the port and the three words in front of it.
 *
 * What is where (the phone's stock device tree, Google's factory image CP3A.261005.005):
 *   the port        0x3a352000, a DesignWare serial port, in the serial set CLI12 of LSIO_E; the set's words at 0x3a350000,
 *                   for a serial port 2, 0, 0
 *   its clocks      LPCM block 2: 0x1e the port's, 200 MHz; 0x06 the set's registers'. Its reset: block 2, 0x16
 *   its pads        lsioe 24 to 27: data in, data out, RTS, CTS; function 1 is the set's. No resistor and no strength is set
 *   the chip        BT_REG_ON and the low-energy half's line: two pads of the main power chip (hakios.cpm_bt_pad.h), set only
 *                   with lga_bt_power=1. Wi-Fi's own switch is another pad and never touched here
 *   not used        the lines the chip and the phone wake one another with (the always-on core's pads 13 and 22): the chip
 *                   only sleeps when it is told that it may, and nothing here tells it. They are left as they are found
 */
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <machine/machine_routines.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.cpm_bt_pad.h"
#include "hakios.cpm_msg.h"
#include "hakios.dw_uart.h"
#include "hakios.lga_bt_internal.h"
#include "hakios.lga_bt_plan.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"

#define PORT_PA                 0x3a352000ULL
#define PORT_SIZE               0x100
#define PORT_CLOCK_HZ           200000000u
#define SET_PA                  0x3a350000ULL
#define SET_WORDS               3
#define LPCM                    2
#define CLOCK_PORT              0x1e
#define CLOCK_SET               0x06
#define RESET_PORT              0x16
#define PAD_FIRST               24
#define PADS                    4
#define PAD_FUNCTION            1

static const uint8_t set_uart[SET_WORDS] = { 2, 0, 0 };
static const uint16_t wire_pad[] = { [LGA_BT_LINE_POWER] = CPM_BT_PAD_POWER, [LGA_BT_LINE_LE] = CPM_BT_PAD_LE };

static vm_offset_t port_va, set_va;
static uint32_t pad_was[PADS];                  /* the function each pad was found on */
static bool pads_taken, powered;
static bool le_was;                             /* the low-energy half's line, as found */

/* ---- the port, for hakios.dw_uart.h ---- */
static uint32_t
port_rd(__unused void *ctx, uint32_t off)
{
	return ml_io_read32(port_va + off);
}

static void
port_wr(__unused void *ctx, uint32_t off, uint32_t v)
{
	ml_io_write32(port_va + off, v);
}

static void
port_wait(__unused void *ctx, uint32_t us)
{
	delay((int)us);
}

static struct dw_uart port = { .rd32 = port_rd, .wr32 = port_wr, .wait_us = port_wait, .clock_hz = PORT_CLOCK_HZ };

static bool
port_baud(uint32_t baud)
{
	/* the controller answers at its first rate before it has seen a flow control line move: only above it are they used */
	const char *why = dw_uart_sent(&port, 50000) ? dw_uart_setup(&port, baud, baud > LGA_BT_FIRST_BAUD) :
	    "what was sent does not go: the chip holds CTS";

	if (why != NULL) {
		say("lga_bt: %u baud: %s\n", baud, why);
	}
	return why == NULL;
}

/* ---- steps 1 to 3 ---- */
void
lga_bt_look(void)
{
	static const struct { uint16_t pad; const char *name; } lines[] = {
		{ CPM_BT_PAD_POWER, "BT_REG_ON" }, { CPM_BT_PAD_LE, "the low-energy half's line" },
	};
	uint32_t state = 0;
	const char *why = hakios_lga_cpm_power_get(CPM_SS_LSIO_E, &state);

	if (why != NULL) {
		say("lga_bt: the port's subsystem: %s\n", why);
	} else {
		say("lga_bt: the port's subsystem is in state %u\n", state);
	}
	for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
		struct cpm_pmic_pad pad;

		why = hakios_lga_cpm_pmic_pad(lines[i].pad, &pad);
		if (why != NULL) {
			say("lga_bt: %s: %s\n", lines[i].name, why);
		} else {
			say("lga_bt: %s: %s, %s\n", lines[i].name, pad.high ? "high" : "low", pad.output ? "an output" : "NOT AN OUTPUT");
		}
	}
}

bool
lga_bt_port_on(void)
{
	uint32_t was[SET_WORDS];
	const char *why = hakios_lga_cpm_power_set(CPM_SS_LSIO_E, true);

	if (why == NULL) {
		why = hakios_lga_cpm_domain(CPM_PD_LSIO_E, CPM_PD_LSIO_CLI, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_clock(LPCM, CLOCK_SET, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_clock(LPCM, CLOCK_PORT, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_reset(LPCM, RESET_PORT, true);
	}
	if (why == NULL && ((port_va = ml_io_map(PORT_PA, PORT_SIZE)) == 0 ||
	    (set_va = ml_io_map(SET_PA, SET_WORDS * sizeof(uint32_t))) == 0)) {
		why = "it cannot be mapped";
	}
	if (why != NULL) {
		say("lga_bt: the port: %s\n", why);
		return false;
	}
	for (unsigned i = 0; i < SET_WORDS; i++) {
		was[i] = ml_io_read32(set_va + 4 * i);
	}
	for (unsigned i = 0; i < SET_WORDS; i++) {      /* in the stock tree's order: the choice of block first */
		ml_io_write32(set_va + 4 * i, set_uart[i]);
	}
	for (unsigned i = 0; i < SET_WORDS; i++) {
		if (ml_io_read32(set_va + 4 * i) != set_uart[i]) {
			why = "the set's words do not take a serial port";
		}
	}
	say("lga_bt: its set's words were %x, %x, %x\n", was[0], was[1], was[2]);
	if (why == NULL) {
		why = dw_uart_probe(&port);
	}
	if (why != NULL) {
		say("lga_bt: the port: %s\n", why);
		return false;
	}
	say("lga_bt: THE SERIAL PORT IS THERE: FIFOs of %u, a divisor with %u bits of fraction\n", port.fifo, port.fraction_bits);
	return true;
}

bool
lga_bt_port_loop(void)
{
	const char *why = dw_uart_setup(&port, LGA_BT_FIRST_BAUD, false);

	if (why == NULL) {
		why = dw_uart_loopback(&port);
	}
	if (why != NULL) {
		say("lga_bt: the port: %s\n", why);
		return false;
	}
	say("lga_bt: the port hears what it sends itself at %u baud\n", LGA_BT_FIRST_BAUD);
	return true;
}

/* (the subsystem and its domain stay: other serial blocks of the phone are in them) */
void
lga_bt_port_off(void)
{
	(void)hakios_lga_cpm_clock(LPCM, CLOCK_PORT, false);
	(void)hakios_lga_cpm_clock(LPCM, CLOCK_SET, false);
}

/* ---- the chip ---- */
static bool
line(enum lga_bt_line which, bool high)
{
	const char *why = hakios_lga_cpm_bt_pad(wire_pad[which], high);

	if (why != NULL) {
		say("lga_bt: %s: %s\n", which == LGA_BT_LINE_POWER ? "BT_REG_ON" : "the low-energy half's line", why);
	}
	return why == NULL;
}

/* the four pads as they were found; those before `end` alone */
static void
pads_back(uint32_t end)
{
	for (uint32_t i = 0; i < end; i++) {
		if (pad_was[i] < LGA_PAD_FUNCTIONS) {
			(void)hakios_lga_gpio_function(LGA_GPIO_LSIOE, PAD_FIRST + i, pad_was[i]);
		}
	}
	pads_taken = false;
}

static bool
pads_take(void)
{
	for (uint32_t i = 0; i < PADS && !pads_taken; i++) {
		struct lga_pad_state s;
		const char *why = hakios_lga_gpio_read(LGA_GPIO_LSIOE, PAD_FIRST + i, &s);

		pad_was[i] = why == NULL ? lga_pad_function_of(s.function) : LGA_PAD_FUNCTIONS;
		if (why == NULL) {
			why = hakios_lga_gpio_function(LGA_GPIO_LSIOE, PAD_FIRST + i, PAD_FUNCTION);
		}
		if (why != NULL) {
			say("lga_bt: the port's pad %u: %s\n", PAD_FIRST + i, why);
			pads_back(i);
			return false;
		}
	}
	pads_taken = true;
	return true;
}

bool
lga_bt_chip_on(void)
{
	struct cpm_pmic_pad le;
	const char *why = hakios_lga_cpm_pmic_pad(CPM_BT_PAD_LE, &le);

	if (why != NULL) {
		say("lga_bt: the low-energy half's line: %s: the chip is not switched on\n", why);
		return false;
	}
	le_was = powered ? le_was : le.high;
	if (!pads_take()) {
		return false;
	}
	powered = true;                         /* from here on there is something to undo */
	for (unsigned i = 0; i < LGA_BT_POWER_ON_STEPS; i++) {
		if (!line(lga_bt_power_on[i].line, lga_bt_power_on[i].high)) {
			lga_bt_chip_off("its lines cannot be set");
			return false;
		}
		delay_for_interval(lga_bt_power_on[i].then_ms, NSEC_PER_MSEC);
	}
	dw_uart_fifo_reset(&port);
	say("lga_bt: THE CHIP HAS POWER; CTS is %s\n", dw_uart_clear_to_send(&port) ? "low: it is ready to hear" :
	    "HIGH: IT DOES NOT SAY IT IS READY");
	return true;
}

void
lga_bt_chip_off(const char *why)
{
	if (!powered) {
		return;
	}
	powered = false;
	(void)line(LGA_BT_LINE_POWER, false);
	(void)line(LGA_BT_LINE_LE, le_was);
	pads_back(PADS);
	delay_for_interval(LGA_BT_OFF_MS, NSEC_PER_MSEC);
	say("lga_bt: the chip is switched off: %s\n", why);
}

/* ---- what the shared half asks (hakios.bcm_link.h) ---- */
bool
lga_bt_clear_to_send(void)
{
	return dw_uart_clear_to_send(&port);
}

static int
link_getc(void)
{
	return dw_uart_getc(&port);
}

static bool
link_write(const uint8_t *b, size_t n, uint32_t timeout_ms)
{
	if (dw_uart_write(&port, b, n, timeout_ms * 1000)) {
		return true;
	}
	say("lga_bt: %u ms and the chip does not let the port send (CTS)\n", timeout_ms);
	return false;
}

static void
link_fifo_reset(void)
{
	dw_uart_fifo_reset(&port);
}

static void
link_state(char *out, size_t cap)
{
	snprintf(out, cap, "CTS %s", dw_uart_clear_to_send(&port) ? "low, ready" : "HIGH, not ready");
}

static uint32_t
link_errors(void)
{
	return port.errors;
}

static void
link_sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static uint64_t
link_deadline_ms(uint32_t ms)
{
	uint64_t deadline;

	clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
	return deadline;
}

static bool
link_passed(uint64_t deadline)
{
	return mach_absolute_time() >= deadline;
}

const struct bcm_link_ops lga_bt_link_ops = {
	.log = say, .getc = link_getc, .write = link_write, .fifo_reset = link_fifo_reset, .set_baud = port_baud, .state = link_state,
	.errors = link_errors, .sleep_ms = link_sleep_ms, .deadline_ms = link_deadline_ms, .passed = link_passed,
};
