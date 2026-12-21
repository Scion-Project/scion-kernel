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
 *
 *   lga_spi=1   a look: the state of each known bus's subsystem as the CPM gives it. Nothing switched
 *   lga_spi=2   ... each known bus powered (subsystem, the serial blocks' domain, reset released, both clocks), its
 *               version and FIFO depth said, and 64 bytes sent through the block's own loopback with no device
 *               selected: they have to come back as they went
 *   lga_spi=3   ... and the kernel's other drivers may send messages (hakios.lga_spi.h)
 * Nothing is touched without lga_spi=. A bus that fails its start is left out and said once.
 *
 * Not done here: interrupts and DMA (a message is polled, a byte at a time through the FIFO), more than one device
 * on a bus, and the pads' functions (clock and data are as the boot loader left them; a bus whose pads are not on
 * their SPI function passes the loopback and still reaches no device).
 *
 * Sources: hakios.dw_ssi_regs.h says where the block's facts are from; the device tree for the address, the clocks
 * (LPCM block 3: 0x1e the serial clock at 200 MHz, 0x1a the register clock), the reset (block 3, number 3) and the
 * pad. Not run on a phone.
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

static struct bus {
	unsigned nr;
	uint64_t pa;
	uint8_t subsystem, pd_group, pd_id;     /* CPM_SS_*, CPM_PD_* */
	uint8_t lpcm, reset, serial_clock, register_clock;
	uint32_t clock_hz;
	uint8_t cs_bank;                        /* enum lga_gpio_bank */
	uint32_t cs_pad;                        /* low selects */
	vm_offset_t va;
	struct dw_ssi ssi;
	bool up;
} buses[] = {
	{ .nr = 15, .pa = 0x0db53000ULL, .subsystem = CPM_SS_LSIO_N, .pd_group = CPM_PD_LSIO_N, .pd_id = CPM_PD_LSIO_CLI,
	  .lpcm = 3, .reset = 3, .serial_clock = 0x1e, .register_clock = 0x1a, .clock_hz = 200000000u,
	  .cs_bank = LGA_GPIO_LSION, .cs_pad = 3 },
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
	const char *why = hakios_lga_gpio_drive((enum lga_gpio_bank)b->cs_bank, b->cs_pad, !selected);
	if (why != NULL) {
		say("lga_spi: bus %u: its chip select: %s\n", b->nr, why);
	}
}

static void
no_cs(void *ctx __unused, bool selected __unused)
{
}

const char *
hakios_lga_spi_transfer(unsigned bus, const struct dw_ssi_mode *m, const uint8_t *tx, uint8_t *rx, size_t n)
{
	const char *why = "no such SPI bus";
	if (mode < 3) {
		return "lga_spi=3 is not on the command line";
	}
	lck_mtx_lock(&spi_lock);
	for (unsigned i = 0; i < NBUSES; i++) {
		if (buses[i].nr == bus) {
			why = buses[i].up ? dw_ssi_transfer(&buses[i].ssi, m, tx, rx, n) : "the SPI bus did not start";
		}
	}
	lck_mtx_unlock(&spi_lock);
	return why;
}

/* lga_spi=2: NULL with the bus powered and its loopback passed */
static const char *
bring_up(struct bus *b)
{
	static const struct dw_ssi_mode loop = { SPI_SELF_TEST_HZ, false, false, true };
	uint8_t out[SPI_SELF_TEST_BYTES], in[SPI_SELF_TEST_BYTES];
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
	if (why != NULL) {
		return why;
	}
	/* the device unselected before anything is shifted */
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

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	lck_mtx_lock(&spi_lock);
	for (unsigned i = 0; i < NBUSES; i++) {
		struct bus *b = &buses[i];
		uint32_t state = 0;
		const char *why = hakios_lga_cpm_power_get(b->subsystem, &state);
		if (why != NULL) {
			say("lga_spi: bus %u: the CPM: %s: nothing switched\n", b->nr, why);
			continue;
		}
		say("lga_spi: bus %u at %llx: subsystem %u is in state %u\n", b->nr, (unsigned long long)b->pa, b->subsystem, state);
		if (mode < 2) {
			continue;
		}
		why = bring_up(b);
		if (why != NULL) {
			say("lga_spi: bus %u: %s: the bus is left out\n", b->nr, why);
			continue;
		}
		say("lga_spi: bus %u: %u bytes through its loopback came back as they went\n", b->nr, SPI_SELF_TEST_BYTES);
		b->up = true;
	}
	lck_mtx_unlock(&spi_lock);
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
		if (buses[i].va == 0 || start_call == NULL) {
			say("lga_spi: no mapping of bus %u, or no call to start from: nothing started\n", buses[i].nr);
			mode = 0;
			return;
		}
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_spi_init);
