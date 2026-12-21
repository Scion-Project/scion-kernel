/*
 * The Pixel 10's SPMI bus: the two wires its power chips hang on (the MAX77779's charger, fuel gauge and the rest,
 * and the USB port's controller). The master is a block of SmartDV's in the part of the Tensor G5 that is always
 * powered, beside the CPM, so there is no power, clock or reset to ask for. The block itself is plain C beside this
 * file (drivers/soc/spmi/hakios.smartdv_spmi.h), run on a computer against a model (tools/smartdv-spmi-test.sh), and
 * it can only read. This file is where the bus is, its settings, and the policy.
 *
 *   lga_spmi=1   a look: the block's CONTROL word as the boot loader left it, said. Nothing written, nothing on
 *                the wires
 *   lga_spmi=2   ... the block given the stock device tree's settings, its interrupts masked, and the kernel's
 *                other drivers may read chips' registers (hakios.lga_spmi.h)
 * Nothing is touched without lga_spmi=.
 *
 * Not known: whether the CPM's own firmware talks on this bus while the kernel runs (the stock tree calls the bus
 * "spmi_cpm"). The stock settings turn bus arbitration on, which is what lets two masters share the wires, and
 * they are used as they are; Android's driver takes no lock beyond that on this phone. The pads' function is left
 * as the boot loader set it: on another function every read ends with "no device answered".
 *
 * Sources: hakios.smartdv_spmi_regs.h says where the block's facts are from; the address and the settings are the
 * phone's stock device tree and its overlay (Google's factory image CP3A.261005.005): arbitration on, master 0,
 * version 1, 6 retries, prescaler 1, no read latency. Not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_spmi.h"
#include "hakios.smartdv_spmi.h"

#define SPMI_PA                 0x053f1000ULL
#define SPMI_SIZE               0x300
#define SPMI_POLL_US            10

static const struct smartdv_spmi_cfg settings = {
	.arbitration = true, .master_id = 0, .version = 1, .arb_retries = 6, .prescaler = 1, .read_latency = 0, .ssc_delay = 0,
};

static LCK_GRP_DECLARE(spmi_group, "hakios.lga_spmi");
static LCK_MTX_DECLARE(spmi_lock, &spmi_group);          /* one command at a time */
static vm_offset_t spmi_va;
static struct smartdv_spmi spmi;
static uint32_t mode;

static uint32_t
spmi_rd(void *ctx __unused, uint32_t off)
{
	return *(volatile uint32_t *)(spmi_va + off);
}

static void
spmi_wr(void *ctx __unused, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(spmi_va + off) = v;
}

static void
spmi_wait(void *ctx __unused, uint32_t us)
{
	delay((int)us);
}

const char *
hakios_lga_spmi_read(uint8_t device, uint16_t addr, uint8_t *buf, size_t n)
{
	const char *why;
	if (mode < 2) {
		return "lga_spmi=2 is not on the command line";
	}
	lck_mtx_lock(&spmi_lock);
	why = smartdv_spmi_read(&spmi, device, addr, buf, n);
	lck_mtx_unlock(&spmi_lock);
	return why;
}

__startup_func
static void
lga_spmi_init(void)
{
	uint32_t want = 0;
	if (!PE_parse_boot_argn("lga_spmi", &want, sizeof(want)) || want == 0) {
		return;
	}
	spmi = (struct smartdv_spmi){ spmi_rd, spmi_wr, spmi_wait, NULL, 0, SPMI_POLL_US };
	spmi_va = ml_io_map((vm_offset_t)SPMI_PA, SPMI_SIZE);
	if (spmi_va == 0 || !smartdv_spmi_control(&settings, &spmi.control)) {
		say("lga_spmi: no mapping of the block, or settings its word does not hold: nothing started\n");
		return;
	}
	say("lga_spmi: the block at %llx: CONTROL was %x, the stock settings are %x\n", (unsigned long long)SPMI_PA,
	    spmi_rd(NULL, SDV_SPMI_CONTROL), spmi.control);
	if (want < 2) {
		return;
	}
	smartdv_spmi_start(&spmi);
	mode = want;
	say("lga_spmi: chips' registers may be read\n");
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_spmi_init);
