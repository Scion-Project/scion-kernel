/*
 * The Pixel 10's SPI buses: the Tensor G5 has twenty-two of one block, Synopsys's DesignWare SPI master with one
 * native chip select, the devices' selects on pads ("google,spi"). The block itself is plain C beside this file
 * (drivers/soc/spi/hakios.dw_ssi.h), run on a computer against a model (tools/dw-ssi-test.sh). This file is which
 * buses there are, their power, and the policy. Power, the reset, the clocks and the select's pad are asked of
 * hakios.lga_cpm.c and hakios.lga_gpio.c, so lga_cpm=3 and lga_gpio=2 have to be there too.
 *
 * The buses this kernel knows (the phone's stock device tree, Google's factory image CP3A.261005.005); a bus is
 * added here with the driver of the chip on it:
 *   15   0x0db53000, in LSIO_N   the modem's boot loader takes its image over it; select: lsion pad 3, low
 *   18   0x0db13000, in LSIO_N   the two speaker amplifiers (CS35L43); selects: aoc pads 42 (left) and 41 (right), low.
 *        Its pads belong to the always-on core's pin controller (43 clock, 44 out, 45 in, function 5) and its set CLI18
 *        (0x0db10000) can be another block, so both are switched to it; the AoC's subsystem has to have power for its
 *        pads, not its processor running. Not started with the others: hakios_lga_spi_open() starts it
 *   20   0x0db33000, in LSIO_N   the touch chip; select: aoc pad 74, low, one of the pads the AoC does not share, so it
 *        is a plain pad on function 0. Its other pads (71 clock, 72 out, 73 in, function 5) and its set CLI20 (0x0db30000)
 *        are switched as bus 18's are, and it is started the same way
 *   6    0x3bf63000, in LSIO_S   the GNSS chip; select: lsios pad 53, low, a plain pad on function 0. Its other pads (50
 *        clock, 51 out, 52 in, function 1) are the same controller's, its set is CLI6 (0x3bf60000), and it is started the
 *        same way as 18 and 20
 *
 *   lga_spi=1   a look: the state of each known bus's subsystem as the CPM gives it. Nothing switched
 *   lga_spi=2   ... each known bus powered (subsystem, the serial blocks' domain, reset released, both clocks), its
 *               version and FIFO depth said, and 64 bytes sent through the block's own loopback with no device
 *               selected: they have to come back as they went
 *   lga_spi=3   ... and the kernel's other drivers may send messages (hakios.lga_spi.h)
 * Nothing is touched without lga_spi=. A bus that fails its start is left out and said once.
 *
 * Not done here: interrupts and DMA (a message is polled, a byte at a time through the FIFO), bus 15's pads' functions
 * (clock and data are as the boot loader left them; a bus whose pads are not on their SPI function passes the loopback
 * and still reaches no device), and the pads' drive strength.
 *
 * Sources: hakios.dw_ssi_regs.h says where the block's facts are from; the device tree for the address, the clocks
 * (LPCM block 3: 0x1e, bus 18 0x09 and bus 20 0x13 the serial clock at 200 MHz, 0x1a, 0x0a and 0x14 the register clock;
 * bus 6 is block 4's: 0x11 and 0x0a), the resets (block 3, numbers 3, 0x0f and 0x17; block 4, number 0x1b), the set's
 * words ("cli_int1_spi", "cli_int3_spi", "cli6_spi": 4, 0, 0 for each), the input enable on
 * the pad the data comes in on, and the pads; the pads' function numbers are facts
 * read from Google's GPL-2.0 pin table for the SoC. Not run on a phone.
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
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_spi.h"

#define SPI_BLOCK_SIZE          0x100
#define SPI_POLL_US             10
#define SPI_SELF_TEST_BYTES     64
#define SPI_SELF_TEST_HZ        1000000u
#define START_WAIT_MS           500             /* after the CPM's and the pads' own start */
#define CLI_WORDS               3
#define SELECTS                 2
#define DATA_PADS               3               /* clock, out, in */
#define DATA_IN                 2

static struct bus {
	unsigned nr;
	uint64_t pa;
	uint8_t subsystem, pd_group, pd_id;     /* CPM_SS_*, CPM_PD_* */
	uint8_t lpcm, reset, serial_clock, register_clock;
	uint32_t clock_hz;
	uint8_t cs_bank;                        /* enum lga_gpio_bank */
	uint8_t selects, cs_pad[SELECTS];       /* low selects */
	bool switched;                          /* the set and the pads are put on SPI here, with what follows */
	uint64_t cli_pa;
	uint32_t cli_spi[CLI_WORDS];            /* the set's words for SPI */
	uint8_t pads_subsystem, cs_function, data_function, data_pad[DATA_PADS];
	bool asked_for;                         /* started by hakios_lga_spi_open() alone */
	vm_offset_t va, cli_va;
	struct dw_ssi ssi;
	unsigned select;                        /* the one the message under way goes to */
	bool up, tried;
} buses[] = {
	{ .nr = 15, .pa = 0x0db53000ULL, .subsystem = CPM_SS_LSIO_N, .pd_group = CPM_PD_LSIO_N, .pd_id = CPM_PD_LSIO_CLI,
	  .lpcm = 3, .reset = 3, .serial_clock = 0x1e, .register_clock = 0x1a, .clock_hz = 200000000u,
	  .cs_bank = LGA_GPIO_LSION, .selects = 1, .cs_pad = { 3 } },
	{ .nr = 18, .pa = 0x0db13000ULL, .subsystem = CPM_SS_LSIO_N, .pd_group = CPM_PD_LSIO_N, .pd_id = CPM_PD_LSIO_CLI,
	  .lpcm = 3, .reset = 0x0f, .serial_clock = 0x09, .register_clock = 0x0a, .clock_hz = 200000000u,
	  .cs_bank = LGA_GPIO_AOC, .selects = 2, .cs_pad = { 42, 41 }, .switched = true, .cli_pa = 0x0db10000ULL,
	  .cli_spi = { 4, 0, 0 }, .pads_subsystem = CPM_SS_AOC, .cs_function = LGA_PAD_SHARED_PLAIN, .data_function = 5,
	  .data_pad = { 43, 44, 45 }, .asked_for = true },
	{ .nr = 20, .pa = 0x0db33000ULL, .subsystem = CPM_SS_LSIO_N, .pd_group = CPM_PD_LSIO_N, .pd_id = CPM_PD_LSIO_CLI,
	  .lpcm = 3, .reset = 0x17, .serial_clock = 0x13, .register_clock = 0x14, .clock_hz = 200000000u,
	  .cs_bank = LGA_GPIO_AOC, .selects = 1, .cs_pad = { 74 }, .switched = true, .cli_pa = 0x0db30000ULL,
	  .cli_spi = { 4, 0, 0 }, .pads_subsystem = CPM_SS_AOC, .cs_function = LGA_PAD_PLAIN, .data_function = 5,
	  .data_pad = { 71, 72, 73 }, .asked_for = true },
	{ .nr = 6, .pa = 0x3bf63000ULL, .subsystem = CPM_SS_LSIO_S, .pd_group = CPM_PD_LSIO_S, .pd_id = CPM_PD_LSIO_CLI,
	  .lpcm = 4, .reset = 0x1b, .serial_clock = 0x11, .register_clock = 0x0a, .clock_hz = 200000000u,
	  .cs_bank = LGA_GPIO_LSIOS, .selects = 1, .cs_pad = { 53 }, .switched = true, .cli_pa = 0x3bf60000ULL,
	  .cli_spi = { 4, 0, 0 }, .pads_subsystem = CPM_SS_LSIO_S, .cs_function = LGA_PAD_PLAIN, .data_function = 1,
	  .data_pad = { 50, 51, 52 }, .asked_for = true },
};
#define NBUSES (sizeof(buses) / sizeof(buses[0]))

static LCK_GRP_DECLARE(spi_group, "hakios.lga_spi");
static LCK_MTX_DECLARE(spi_lock, &spi_group);            /* one message at a time, and the buses' state */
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

static void
bus_cs(void *ctx, bool selected)
{
	struct bus *b = ctx;
	const char *why = hakios_lga_gpio_drive((enum lga_gpio_bank)b->cs_bank, b->cs_pad[b->select], !selected);
	if (why != NULL) {
		say("lga_spi: bus %u: its chip select: %s\n", b->nr, why);
	}
}

static void
no_cs(void *ctx __unused, bool selected __unused)
{
}

static struct bus *
bus_of(unsigned nr)
{
	for (unsigned i = 0; i < NBUSES; i++) {
		if (buses[i].nr == nr) {
			return &buses[i];
		}
	}
	return NULL;
}

const char *
hakios_lga_spi_transfer_to(unsigned bus, unsigned select, const struct dw_ssi_mode *m, const uint8_t *tx, uint8_t *rx, size_t n)
{
	struct bus *b = bus_of(bus);
	const char *why = "the SPI bus did not start";
	if (mode < 3) {
		return "lga_spi=3 is not on the command line";
	}
	if (b == NULL || select >= b->selects) {
		return "no such SPI bus, or no such select on it";
	}
	lck_mtx_lock(&spi_lock);
	if (b->up) {
		b->select = select;
		why = dw_ssi_transfer(&b->ssi, m, tx, rx, n);
	}
	lck_mtx_unlock(&spi_lock);
	return why;
}

const char *
hakios_lga_spi_transfer(unsigned bus, const struct dw_ssi_mode *m, const uint8_t *tx, uint8_t *rx, size_t n)
{
	return hakios_lga_spi_transfer_to(bus, 0, m, tx, rx, n);
}

/* the subsystem, the serial blocks' domain, both clocks, and the block out of its reset */
static const char *
power(struct bus *b)
{
	const char *why = hakios_lga_cpm_power_set(b->subsystem, true);
	if (why == NULL) {
		why = hakios_lga_cpm_domain(b->pd_group, b->pd_id, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_clock(b->lpcm, b->register_clock, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_clock(b->lpcm, b->serial_clock, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_reset(b->lpcm, b->reset, true);
	}
	return why;
}

/* a bus whose set and pads are not SPI's from the start: the devices unselected first, then the set, then its pads */
static const char *
switch_pads(struct bus *b)
{
	volatile uint32_t *cli = (volatile uint32_t *)b->cli_va;
	enum lga_gpio_bank bank = (enum lga_gpio_bank)b->cs_bank;
	const char *why = hakios_lga_cpm_power_set(b->pads_subsystem, true);
	for (unsigned i = 0; why == NULL && i < b->selects; i++) {
		why = hakios_lga_gpio_function(bank, b->cs_pad[i], b->cs_function);
		if (why == NULL) {
			why = hakios_lga_gpio_drive(bank, b->cs_pad[i], true);
		}
	}
	if (why != NULL) {
		return why;
	}
	say("lga_spi: bus %u: its set's words were %x, %x, %x\n", b->nr, cli[0], cli[1], cli[2]);
	for (unsigned i = 0; i < CLI_WORDS; i++) {
		cli[i] = b->cli_spi[i];
	}
	if (cli[0] != b->cli_spi[0] || cli[1] != b->cli_spi[1] || cli[2] != b->cli_spi[2]) {
		return "the set's words did not take SPI";
	}
	for (unsigned i = 0; why == NULL && i < DATA_PADS; i++) {
		why = hakios_lga_gpio_release(bank, b->data_pad[i]);    /* the block's to drive, not ours */
		if (why == NULL) {
			why = hakios_lga_gpio_function(bank, b->data_pad[i], b->data_function);
		}
	}
	if (why == NULL) {
		why = hakios_lga_gpio_input(bank, b->data_pad[DATA_IN]);
	}
	return why;
}

/* lga_spi=2: NULL with the bus powered and its loopback passed */
static const char *
bring_up(struct bus *b)
{
	static const struct dw_ssi_mode loop = { SPI_SELF_TEST_HZ, false, false, true };
	uint8_t out[SPI_SELF_TEST_BYTES], in[SPI_SELF_TEST_BYTES];
	const char *why = power(b);
	if (why == NULL && b->switched) {
		why = switch_pads(b);
	}
	if (why != NULL) {
		return why;
	}
	/* the device unselected before anything is shifted */
	b->select = 0;
	bus_cs(b, false);
	b->ssi = (struct dw_ssi){ bus_rd, bus_wr, no_cs, bus_wait, b, b->clock_hz, 0, SPI_POLL_US };
	b->ssi.fifo = dw_ssi_fifo(&b->ssi);
	say("lga_spi: bus %u: version %x, a FIFO of %u\n", b->nr, bus_rd(b, DW_SSI_VERSION), b->ssi.fifo);
	for (unsigned i = 0; i < sizeof(out); i++) {
		out[i] = (uint8_t)(0xa5 ^ (i * 29));
		in[i] = 0;
	}
	why = dw_ssi_transfer(&b->ssi, &loop, out, in, sizeof(out));
	if (why == NULL && memcmp(out, in, sizeof(out)) != 0) {
		why = "the block's loopback gave other bytes back";
	}
	b->ssi.cs = bus_cs;
	return why;
}

/* with the lock held, once for a bus: the look, and with lga_spi=2 the bus up or left out */
static void
start_bus(struct bus *b)
{
	uint32_t state = 0;
	const char *why = hakios_lga_cpm_power_get(b->subsystem, &state);
	if (why != NULL) {
		say("lga_spi: bus %u: the CPM: %s: nothing switched\n", b->nr, why);
		return;
	}
	say("lga_spi: bus %u at %llx: subsystem %u is in state %u\n", b->nr, (unsigned long long)b->pa, b->subsystem, state);
	if (mode < 2) {
		return;
	}
	why = bring_up(b);
	if (why != NULL) {
		say("lga_spi: bus %u: %s: the bus is left out\n", b->nr, why);
		return;
	}
	say("lga_spi: bus %u: %u bytes through its loopback came back as they went\n", b->nr, SPI_SELF_TEST_BYTES);
	b->up = true;
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	lck_mtx_lock(&spi_lock);
	for (unsigned i = 0; i < NBUSES; i++) {
		if (!buses[i].asked_for) {
			start_bus(&buses[i]);
		}
	}
	lck_mtx_unlock(&spi_lock);
}

const char *
hakios_lga_spi_open(unsigned bus)
{
	struct bus *b = bus_of(bus);
	if (mode < 3) {
		return "lga_spi=3 is not on the command line";
	}
	if (b == NULL) {
		return "no such SPI bus";
	}
	lck_mtx_lock(&spi_lock);
	if (b->asked_for && !b->tried) {
		b->tried = true;
		start_bus(b);
	}
	const char *why = b->up ? NULL : "the SPI bus did not start";
	lck_mtx_unlock(&spi_lock);
	return why;
}

const char *
hakios_lga_spi_pads_back(unsigned bus)
{
	struct bus *b = bus_of(bus);
	if (b == NULL || !b->switched) {
		return "no such SPI bus, or its pads are nobody else's";
	}
	lck_mtx_lock(&spi_lock);
	const char *why = b->up ? NULL : "the SPI bus did not start";
	/* a pad driven from here is not handed to another function, and the other side may have moved the selects too */
	for (unsigned i = 0; why == NULL && i < b->selects; i++) {
		why = hakios_lga_gpio_release((enum lga_gpio_bank)b->cs_bank, b->cs_pad[i]);
	}
	if (why == NULL) {
		why = switch_pads(b);
	}
	lck_mtx_unlock(&spi_lock);
	return why;
}

__startup_func
static void
lga_spi_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_spi", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	for (unsigned i = 0; i < NBUSES; i++) {
		buses[i].va = ml_io_map((vm_offset_t)buses[i].pa, SPI_BLOCK_SIZE);
		if (buses[i].cli_pa != 0) {
			buses[i].cli_va = ml_io_map((vm_offset_t)buses[i].cli_pa, CLI_WORDS * sizeof(uint32_t));
		}
		if (buses[i].va == 0 || (buses[i].cli_pa != 0 && buses[i].cli_va == 0) || start_call == NULL) {
			say("lga_spi: no mapping of bus %u, or no call to start from: nothing started\n", buses[i].nr);
			mode = 0;
			return;
		}
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_spi_init);
