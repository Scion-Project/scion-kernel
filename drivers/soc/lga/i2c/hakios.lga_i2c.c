/*
 * The Pixel 10's I2C buses. The Tensor G5's serial blocks come in sets ("CLI"): one pair or quad of pads that can be
 * an I2C master, a UART, an SPI master or an I3C master, chosen by three words in front of the set; the I2C master
 * is Synopsys's DesignWare block ("google,i2c"). The block itself is plain C beside this file
 * (drivers/soc/i2c/hakios.dw_i2c.h), run on a computer against a model (tools/dw-i2c-test.sh). This file is which
 * buses there are, their power, the choice of I2C, the pads, and the policy. Power, the reset, the clocks and the
 * pads are asked of hakios.lga_cpm.c and hakios.lga_gpio.c, so lga_cpm=3 and lga_gpio=2 have to be there too.
 *
 * The buses this kernel knows (the phone's stock device tree, Google's factory image CP3A.261005.005); a bus is
 * added here with the driver of a chip on it:
 *   7   0x3a301000, in LSIO_E, 400 kHz   the camera flash (LM3644, 0x63), the cameras' power chips (SLG51002 0x75,
 *       RT6160 0x77). Set CLI7's words at 0x3a300000; clock lsioe pad 0, data lsioe pad 1, both on function 1
 *   10  0x3a331000, in LSIO_E, 400 kHz   the vibration motor's driver (CS40L27, 0x43); also the USB 2 repeater (0x3e)
 *       and NFC (0x08), which nothing here talks to. Set CLI10's words at 0x3a330000; lsioe pads 16 and 17, function 1
 *   1, 3, 8, 13   the cameras' sensors and lens chips: main, telephoto (0x3bf11000 and 0x3bf31000, in LSIO_S), front and
 *       ultra-wide (0x3a311000 and 0x3a361000, in LSIO_E). Their pull-ups have power only while the cameras' interface
 *       supply is on, so they are started when the camera driver asks, after it has switched that on, and never here
 *
 *   lga_i2c=1   a look: each known bus's subsystem as the CPM gives it. Nothing switched, nothing mapped beyond that
 *   lga_i2c=2   ... each known bus powered (subsystem, the serial blocks' domain, both clocks, reset released), its
 *               set's three words said and put on I2C (0: 1, 4: 3, 8: 3, the stock tree's "cli7_i2c"), its two pads
 *               put on the set's function, both lines seen high, the block's type and FIFOs said. No message sent
 *   lga_i2c=3   ... and the kernel's other drivers may send messages (hakios.lga_i2c.h)
 * Nothing is touched without lga_i2c=. A bus that fails its start is left out and said once.
 *
 * A set left as a UART by the boot loader is taken for I2C here, as the stock kernel does when its driver starts: the
 * stock tree has the set's UART and SPI disabled on this phone, so nobody else has it. On the Pixel 10 Pro the port
 * found the flash's set as a UART (words 2, 1, 1) and the pads as plain pads; this file says what it finds.
 *
 * Not done here: interrupts (a message is polled), messages longer than the block's FIFOs, the high-speed mode, and
 * the pads' drive strength and input enable (as the boot loader left them).
 *
 * Sources: hakios.dw_i2c_regs.h says where the block's facts are from; the device tree for the addresses, the clocks
 * (LPCM block 2 in LSIO_E and 4 in LSIO_S; for each bus the block's clock at 200 MHz and the set's register
 * clock), the resets (in the same LPCM block), the set's words and the pads; the pads' function number is a fact read from Google's GPL-2.0 pin table for the SoC.
 * That the set is found as a UART: Anders Madsen's Pixel 10 Pro port (MIT; NOTICE), a fact from its log, no code.
 * Not run on a phone.
 */

#include <stdint.h>
#include <string.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.dw_i2c.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_i2c.h"

#define I2C_BLOCK_SIZE          0x100
#define CLI_WORDS               3
#define I2C_POLL_US             10
#define START_WAIT_MS           600             /* after the CPM's, the pads' and the SPI buses' own start */

static struct bus {
	unsigned nr;
	uint64_t pa, cli_pa;
	uint8_t subsystem, pd_group, pd_id;     /* CPM_SS_*, CPM_PD_* */
	uint8_t lpcm, reset, block_clock, register_clock;
	uint32_t clock_hz, hz;
	uint8_t pad_bank;                       /* enum lga_gpio_bank */
	uint8_t scl_pad, sda_pad, pad_function;
	uint32_t cli_i2c[CLI_WORDS];            /* the set's words for I2C */
	vm_offset_t va, cli_va;
	struct dw_i2c i2c;
	bool when_asked;                        /* started by hakios_lga_i2c_start() alone */
	bool up;
} buses[] = {
	{ .nr = 7, .pa = 0x3a301000ULL, .cli_pa = 0x3a300000ULL, .subsystem = CPM_SS_LSIO_E, .pd_group = CPM_PD_LSIO_E,
	  .pd_id = CPM_PD_LSIO_CLI, .lpcm = 2, .reset = 0, .block_clock = 0x11, .register_clock = 0x01,
	  .clock_hz = 200000000u, .hz = 400000u, .pad_bank = LGA_GPIO_LSIOE, .scl_pad = 0, .sda_pad = 1, .pad_function = 1,
	  .cli_i2c = { 1, 3, 3 } },
	{ .nr = 10, .pa = 0x3a331000ULL, .cli_pa = 0x3a330000ULL, .subsystem = CPM_SS_LSIO_E, .pd_group = CPM_PD_LSIO_E,
	  .pd_id = CPM_PD_LSIO_CLI, .lpcm = 2, .reset = 12, .block_clock = 0x14, .register_clock = 0x04,
	  .clock_hz = 200000000u, .hz = 400000u, .pad_bank = LGA_GPIO_LSIOE, .scl_pad = 16, .sda_pad = 17, .pad_function = 1,
	  .cli_i2c = { 1, 3, 3 } },
	{ .nr = 1, .pa = 0x3bf11000ULL, .cli_pa = 0x3bf10000ULL, .subsystem = CPM_SS_LSIO_S, .pd_group = CPM_PD_LSIO_S,
	  .pd_id = CPM_PD_LSIO_CLI, .lpcm = 4, .reset = 4, .block_clock = 0x13, .register_clock = 0x05,
	  .clock_hz = 200000000u, .hz = 400000u, .pad_bank = LGA_GPIO_LSIOS, .scl_pad = 11, .sda_pad = 12, .pad_function = 1,
	  .cli_i2c = { 1, 0, 0 }, .when_asked = true },
	{ .nr = 3, .pa = 0x3bf31000ULL, .cli_pa = 0x3bf30000ULL, .subsystem = CPM_SS_LSIO_S, .pd_group = CPM_PD_LSIO_S,
	  .pd_id = CPM_PD_LSIO_CLI, .lpcm = 4, .reset = 12, .block_clock = 0x15, .register_clock = 0x07,
	  .clock_hz = 200000000u, .hz = 400000u, .pad_bank = LGA_GPIO_LSIOS, .scl_pad = 19, .sda_pad = 20, .pad_function = 1,
	  .cli_i2c = { 1, 0, 0 }, .when_asked = true },
	{ .nr = 8, .pa = 0x3a311000ULL, .cli_pa = 0x3a310000ULL, .subsystem = CPM_SS_LSIO_E, .pd_group = CPM_PD_LSIO_E,
	  .pd_id = CPM_PD_LSIO_CLI, .lpcm = 2, .reset = 4, .block_clock = 0x12, .register_clock = 0x02,
	  .clock_hz = 200000000u, .hz = 400000u, .pad_bank = LGA_GPIO_LSIOE, .scl_pad = 4, .sda_pad = 5, .pad_function = 1,
	  .cli_i2c = { 1, 0, 0 }, .when_asked = true },
	{ .nr = 13, .pa = 0x3a361000ULL, .cli_pa = 0x3a360000ULL, .subsystem = CPM_SS_LSIO_E, .pd_group = CPM_PD_LSIO_E,
	  .pd_id = CPM_PD_LSIO_CLI, .lpcm = 2, .reset = 24, .block_clock = 0x17, .register_clock = 0x07,
	  .clock_hz = 200000000u, .hz = 400000u, .pad_bank = LGA_GPIO_LSIOE, .scl_pad = 8, .sda_pad = 9, .pad_function = 1,
	  .cli_i2c = { 1, 0, 0 }, .when_asked = true },
};
#define NBUSES (sizeof(buses) / sizeof(buses[0]))

static LCK_GRP_DECLARE(i2c_group, "hakios.lga_i2c");
static LCK_MTX_DECLARE(i2c_lock, &i2c_group);            /* one message at a time, and the buses' state */
static thread_call_t start_call;
static uint32_t mode;

static uint32_t
bus_rd(void *ctx, uint32_t off)
{
	return *(volatile uint32_t *)(((struct bus *)ctx)->va + off);
}

static void
bus_wr(void *ctx, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(((struct bus *)ctx)->va + off) = v;
}

static void
bus_wait(void *ctx __unused, uint32_t us)
{
	delay((int)us);
}

const char *
hakios_lga_i2c_ready(unsigned bus)
{
	const char *why = "no such I2C bus";
	if (mode < 3) {
		return "lga_i2c=3 is not on the command line";
	}
	lck_mtx_lock(&i2c_lock);
	for (unsigned i = 0; i < NBUSES; i++) {
		if (buses[i].nr == bus) {
			why = buses[i].up ? NULL : "the I2C bus did not start";
		}
	}
	lck_mtx_unlock(&i2c_lock);
	return why;
}

const char *
hakios_lga_i2c_transfer(unsigned bus, uint32_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	const char *why = "no such I2C bus";
	if (mode < 3) {
		return "lga_i2c=3 is not on the command line";
	}
	lck_mtx_lock(&i2c_lock);
	for (unsigned i = 0; i < NBUSES; i++) {
		if (buses[i].nr == bus) {
			why = buses[i].up ? dw_i2c_transfer(&buses[i].i2c, buses[i].hz, addr, tx, ntx, rx, nrx) :
			    "the I2C bus did not start";
		}
	}
	lck_mtx_unlock(&i2c_lock);
	return why;
}

/* one of the bus's two pads on the set's function, letting its level in as stock has it, and high (the bus's pull-up has power) */
static const char *
line(struct bus *b, uint32_t pad)
{
	struct lga_pad_state s;
	const char *why = hakios_lga_gpio_function((enum lga_gpio_bank)b->pad_bank, pad, b->pad_function);
	if (why == NULL) {
		why = hakios_lga_gpio_input((enum lga_gpio_bank)b->pad_bank, pad);
	}
	if (why == NULL) {
		why = hakios_lga_gpio_read((enum lga_gpio_bank)b->pad_bank, pad, &s);
	}
	if (why == NULL && !s.level) {
		why = "a line of the bus is low: no pull-up, or a device holds it";
	}
	return why;
}

/* lga_i2c=2: NULL with the bus powered, on I2C, its lines high and the block found */
static const char *
bring_up(struct bus *b)
{
	volatile uint32_t *cli = (volatile uint32_t *)b->cli_va;
	const char *why = hakios_lga_cpm_power_set(b->subsystem, true);
	if (why == NULL) {
		why = hakios_lga_cpm_domain(b->pd_group, b->pd_id, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_clock(b->lpcm, b->register_clock, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_clock(b->lpcm, b->block_clock, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_reset(b->lpcm, b->reset, true);
	}
	if (why != NULL) {
		return why;
	}
	say("lga_i2c: bus %u: its set's words were %x, %x, %x\n", b->nr, cli[0], cli[1], cli[2]);
	for (unsigned i = 0; i < CLI_WORDS; i++) {      /* in the stock tree's order: the choice of block first */
		cli[i] = b->cli_i2c[i];
	}
	if (cli[0] != b->cli_i2c[0] || cli[1] != b->cli_i2c[1] || cli[2] != b->cli_i2c[2]) {
		return "the set's words did not take I2C";
	}
	why = line(b, b->scl_pad);
	if (why == NULL) {
		why = line(b, b->sda_pad);
	}
	if (why != NULL) {
		return why;
	}
	b->i2c = (struct dw_i2c){ bus_rd, bus_wr, bus_wait, b, b->clock_hz, 0, 0, I2C_POLL_US };
	why = dw_i2c_probe(&b->i2c);
	if (why == NULL && !dw_i2c_off(&b->i2c)) {
		why = "the I2C block did not switch off";
	}
	if (why == NULL) {
		say("lga_i2c: bus %u: the block is there, FIFOs of %u out and %u in, %u Hz\n", b->nr, b->i2c.tx_fifo,
		    b->i2c.rx_fifo, b->hz);
	}
	return why;
}

const char *
hakios_lga_i2c_start(unsigned bus)
{
	const char *why = "no such I2C bus that is started when asked";
	if (mode < 3) {
		return "lga_i2c=3 is not on the command line";
	}
	lck_mtx_lock(&i2c_lock);
	for (unsigned i = 0; i < NBUSES; i++) {
		if (buses[i].nr == bus && buses[i].when_asked) {
			why = bring_up(&buses[i]);
			buses[i].up = why == NULL;
		}
	}
	lck_mtx_unlock(&i2c_lock);
	return why;
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	lck_mtx_lock(&i2c_lock);
	for (unsigned i = 0; i < NBUSES; i++) {
		struct bus *b = &buses[i];
		uint32_t state = 0;
		if (b->when_asked) {
			continue;
		}
		const char *why = hakios_lga_cpm_power_get(b->subsystem, &state);
		if (why != NULL) {
			say("lga_i2c: bus %u: the CPM: %s: nothing switched\n", b->nr, why);
			continue;
		}
		say("lga_i2c: bus %u at %llx: subsystem %u is in state %u\n", b->nr, (unsigned long long)b->pa, b->subsystem, state);
		if (mode < 2) {
			continue;
		}
		why = bring_up(b);
		if (why != NULL) {
			say("lga_i2c: bus %u: %s: the bus is left out\n", b->nr, why);
			continue;
		}
		b->up = true;
	}
	lck_mtx_unlock(&i2c_lock);
}

__startup_func
static void
lga_i2c_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_i2c", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	for (unsigned i = 0; i < NBUSES; i++) {
		buses[i].va = ml_io_map((vm_offset_t)buses[i].pa, I2C_BLOCK_SIZE);
		buses[i].cli_va = ml_io_map((vm_offset_t)buses[i].cli_pa, CLI_WORDS * sizeof(uint32_t));
		if (buses[i].va == 0 || buses[i].cli_va == 0 || start_call == NULL) {
			say("lga_i2c: no mapping of bus %u, or no call to start from: nothing started\n", buses[i].nr);
			mode = 0;
			return;
		}
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_i2c_init);
