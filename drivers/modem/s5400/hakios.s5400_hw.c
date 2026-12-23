// SPDX-License-Identifier: MIT-0
/*
 * hakios.s5400_hw.c: the Pixel 10's modem as hardware: its lines, the memory kept for it and its PCIe link. The order things are
 * done in is hakios.s5400_plan.h's and hakios.s5400_start.c's; this is where they are. Pads are asked of hakios.lga_gpio.c,
 * power of hakios.lga_cpm.c, the port of hakios.lga_pcie.c. Only the endpoint's own configuration space and the first word of
 * its first BAR are written from here.
 *
 * What is where: the phone's stock device tree (its overlay for board 7/3; Google's factory image CP3A.261005.005).
 *   not here: CP_PS_HOLD (a pad of the debug processor's, which this kernel does not reach; the stock driver only looks at it),
 *   the modem's own power chip and clock buffer (an SPMI bus on two pads; a Pixel 10a's modem started without anybody talking
 *   to them: docs/pixel10-modem.md)
 */
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include <mach/vm_param.h>
#include <sys/hakios.log.h>
#include <sys/hakios.physmap.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_pcie.h"
#include "hakios.lga_pcie_smmu.h"
#include "hakios.s5400_internal.h"

#define PORT                    0u              /* of the two PCIe ports */
#define CAP_MSI                 0x05u
#define MSI_ENABLE              (1u << 16)
#define MSI_64                  (1u << 23)
#define MSI_VECTORS             2u              /* as a power of two: four, which is what the stock driver asks for */
#define MSI_WAIT_MS             200             /* the ROM's capability comes late */
#define BELL_TRIES              100

static const struct {
	enum lga_gpio_bank bank;
	uint8_t pad;
	const char *name;
} lines[S5400_LINES] = {
	[S5400_CP_PWR_ON] = { LGA_GPIO_HSIOS, 6, "CP_PWR_ON" }, [S5400_NRESET] = { LGA_GPIO_HSIOS, 2, "NRESET" },
	[S5400_CP_WRST_N] = { LGA_GPIO_HSIOS, 7, "CP_WRST_N" }, [S5400_PM_WRST_N] = { LGA_GPIO_HSIOS, 5, "PM_WRST_N" },
	[S5400_PARTIAL_RST_N] = { LGA_GPIO_LSIOE, 14, "PARTIAL_RST_N" }, [S5400_AP_WAKES_CP] = { LGA_GPIO_LSIOS, 38, "AP2CP_WAKEUP" },
	[S5400_AP_ACTIVE] = { LGA_GPIO_HSIOS, 4, "AP_ACTIVE" }, [S5400_DUMP] = { LGA_GPIO_HSIOS, 3, "DUMP_NOTI" },
	[S5400_CP_WAKES_AP] = { LGA_GPIO_CPM, 25, "CP2AP_WAKEUP" }, [S5400_CP_ACTIVE] = { LGA_GPIO_CPM, 11, "PHONE_ACTIVE" },
	[S5400_CP_WRST_SEEN] = { LGA_GPIO_CPM, 26, "CP2AP_CP_WRST_N" },
};

static vm_offset_t bell_va;
static uint64_t bell_pa;

uint64_t
s5400_ms(void)
{
	clock_sec_t s;
	clock_nsec_t ns;

	clock_get_system_nanotime(&s, &ns);
	return (uint64_t)s * 1000 + ns / NSEC_PER_MSEC;
}

void
s5400_wait(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

void
s5400_sync(void)
{
	__builtin_arm_dsb(0xf);
}

/* ---- the memory ---- */

extern boolean_t pmap_valid_page(ppnum_t pn);

/* true: no page of it is XNU's, and this kernel does not lie in it (the loader has to keep both out) */
static bool
is_free(uint64_t at, uint64_t size, const char *what)
{
	uint64_t here[2] = { kvtophys((vm_offset_t)&s5400), kvtophys((vm_offset_t)&s5400_memory) };

	for (uint32_t i = 0; i < 2; i++) {
		if (here[i] >= at && here[i] < at + size) {
			say("s5400: this kernel lies in %s at %#llx\n", what, at);
			return false;
		}
	}
	for (uint64_t pa = at & ~(uint64_t)PAGE_MASK; pa < at + size; pa += PAGE_SIZE) {
		if (pmap_valid_page((ppnum_t)(pa >> PAGE_SHIFT))) {
			say("s5400: %#llx of %s is one of XNU's pages\n", pa, what);
			return false;
		}
	}
	return true;
}

const char *
s5400_memory(void)
{
	if (!is_free(S5400_SHARED, S5400_SHARED_SIZE, "the shared memory") || !is_free(S5400_PACKETS, S5400_PACKETS_SIZE, "the packets' memory") ||
	    !is_free(S5400_BOOTINFO, S5400_BOOTINFO_SIZE, "the boot words' page")) {
		return "the memory the modem shares with the phone is in use: the loader has to keep it free (docs/pixel10-modem.md)";
	}
	/* a page of XNU's is larger than the boot words' */
	s5400.bootinfo = (uint8_t *)hakios_physmap_wc(S5400_BOOTINFO, S5400_BOOTINFO_SIZE);
	s5400.shared = (uint8_t *)hakios_physmap_wc(S5400_SHARED, S5400_SHARED_SIZE);
	s5400.packets = (uint8_t *)hakios_physmap_wc(S5400_PACKETS, S5400_PACKETS_SIZE);
	return s5400.bootinfo == NULL || s5400.shared == NULL || s5400.packets == NULL ? "its memory cannot be mapped" : NULL;
}

/* ---- the lines ---- */

/* its level; a pad that cannot be read is said and counts as low, which nothing here takes for good news */
bool
s5400_line_is(enum s5400_line line)
{
	struct lga_pad_state pad;
	const char *why = hakios_lga_gpio_read(lines[line].bank, lines[line].pad, &pad);

	if (why != NULL) {
		say("s5400: %s cannot be read: %s\n", lines[line].name, why);
		return false;
	}
	return pad.level;
}

const char *
s5400_line(enum s5400_line line, bool high)
{
	if (line >= S5400_LINES_DRIVEN || !s5400.lines) {
		return "a line of the modem's that is not to be driven";
	}
	return hakios_lga_gpio_drive(lines[line].bank, lines[line].pad, high);
}

const char *
s5400_lines_do(const struct s5400_line_step *steps, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		const char *why = s5400_line(steps[i].line, steps[i].high);

		if (why != NULL) {
			say("s5400: %s: %s\n", lines[steps[i].line].name, why);
			return "one of its lines cannot be driven";
		}
		if (steps[i].then_ms != 0) {
			s5400_wait(steps[i].then_ms);
		}
	}
	return NULL;
}

static void
say_line(enum s5400_line line)
{
	struct lga_pad_state pad;
	const char *why = hakios_lga_gpio_read(lines[line].bank, lines[line].pad, &pad);

	if (why != NULL) {
		say("s5400: %s: %s\n", lines[line].name, why);
	} else {
		say("s5400: %s: %s, %s, function word %x, pull %u\n", lines[line].name, pad.level ? "high" : "low",
		    pad.driven ? "driven" : "not driven", pad.function, pad.pull);
	}
}

/* step 1: nothing is switched. The pads of a subsystem that may be off are not looked at: a read there does not come back */
void
s5400_look(void)
{
	static const struct {
		uint8_t subsystem;
		const char *what;
	} sets[] = {
		{ CPM_SS_HSIO_N, "HSIO_N (its PCIe port)" }, { CPM_SS_HSIO_S, "HSIO_S (its power and reset lines)" },
		{ CPM_SS_LSIO_E, "LSIO_E (its partial reset)" }, { CPM_SS_LSIO_S, "LSIO_S (the line that wakes it)" },
	};

	for (size_t i = 0; i < sizeof(sets) / sizeof(sets[0]); i++) {
		uint32_t state = 0;
		const char *why = hakios_lga_cpm_power_get(sets[i].subsystem, &state);

		if (why != NULL) {
			say("s5400: %s: %s\n", sets[i].what, why);
		} else {
			say("s5400: %s is in state %u\n", sets[i].what, state);
		}
	}
	for (unsigned line = S5400_CP_WAKES_AP; line < S5400_LINES; line++) {
		say_line((enum s5400_line)line);
	}
}

const char *
s5400_lines_take(void)
{
	static const uint8_t sets[] = { CPM_SS_HSIO_S, CPM_SS_LSIO_E, CPM_SS_LSIO_S };
	const char *why = NULL;

	for (size_t i = 0; i < sizeof(sets) && why == NULL; i++) {
		why = hakios_lga_cpm_power_set(sets[i], true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_domain(CPM_PD_LSIO_E, CPM_PD_LSIO_CLI, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_domain(CPM_PD_LSIO_S, CPM_PD_LSIO_CLI, true);
	}
	if (why != NULL) {
		return why;
	}
	for (unsigned line = 0; line < S5400_LINES; line++) {
		struct lga_pad_state pad;

		say_line((enum s5400_line)line);        /* as the boot loader left it */
		why = hakios_lga_gpio_read(lines[line].bank, lines[line].pad, &pad);
		if (why == NULL && line < S5400_LINES_DRIVEN && !pad.driven) {
			why = hakios_lga_gpio_function(lines[line].bank, lines[line].pad, LGA_PAD_PLAIN);
		}
		if (why == NULL && line >= S5400_LINES_DRIVEN) {
			why = hakios_lga_gpio_input(lines[line].bank, lines[line].pad);
		}
		if (why != NULL) {
			return why;
		}
	}
	s5400.lines = true;
	return NULL;
}

/* ---- the link ---- */

/*
 * Its interrupts: words it writes to the page Android has for them. Nobody takes them here, everything is looked at instead
 * (the port's driver has no interrupts). But they have to be on: a Pixel 10a's ROM never wrote its boot stage before they were,
 * and offered one vector only, some time after the link (docs/pixel10-modem.md).
 */
static const char *
messages_on(const struct pci_cfg *cfg)
{
	uint32_t waited = 0, word;
	uint8_t at;

	while ((at = pci_cfg_find_cap(cfg, CAP_MSI)) == 0) {
		if (waited++ == MSI_WAIT_MS) {
			return "it offers no message interrupts";
		}
		s5400_wait(1);
	}
	word = cfg->rd32(cfg->ctx, at);
	cfg->wr32(cfg->ctx, at + 4, (uint32_t)S5400_BOOTINFO);
	if (word & MSI_64) {
		cfg->wr32(cfg->ctx, at + 8, 0);
	}
	cfg->wr32(cfg->ctx, at + ((word & MSI_64) ? 12 : 8), 0);
	{
		uint32_t offered = (word >> 17) & 7, take = offered < MSI_VECTORS ? offered : MSI_VECTORS;

		cfg->wr32(cfg->ctx, at, (word & ~(7u << 20)) | take << 20 | MSI_ENABLE);
	}
	return (cfg->rd32(cfg->ctx, at) & MSI_ENABLE) != 0 ? NULL : "its message interrupts do not stay on";
}

/* what the port found behind it, made ready for use: its first BAR's first word is the doorbell */
static const char *
endpoint_ready(void)
{
	struct hakios_lga_pcie_endpoint ep;
	const char *why;

	if (!hakios_lga_pcie_endpoint(PORT, &ep)) {
		return "nothing is behind the port";
	}
	if (ep.ident.vendor != S5400_PCI_VENDOR || ep.ident.device != S5400_PCI_DEVICE) {
		say("s5400: behind the port is %04x:%04x\n", ep.ident.vendor, ep.ident.device);
		return "what is behind the port is not this modem";
	}
	if (!ep.bars[0].present || ep.bars[0].io || ep.bars[0].size < 4 || ep.bars[0].addr == 0) {
		return "it has no doorbell";
	}
	if (bell_va == 0 || bell_pa != ep.bars[0].addr) {
		bell_pa = ep.bars[0].addr;
		bell_va = ml_io_map(bell_pa, PAGE_SIZE);
		if (bell_va == 0) {
			return "its doorbell cannot be mapped";
		}
	}
	if ((why = messages_on(&ep.cfg)) != NULL) {
		return why;
	}
	if (!lga_pcie_smmu_ok(hakios_lga_pcie_smmu("s5400", "before the modem may reach memory"))) {
		return "its addresses would not go through as they are: it is not let at memory";
	}
	pci_cfg_command(&ep.cfg, true, true);
	say("s5400: the link is up: generation %u, %u lane(s), revision %02x, a doorbell of %llu bytes\n", ep.speed, ep.width, ep.ident.revision,
	    ep.bars[0].size);
	return NULL;
}

const char *
s5400_link_up(uint8_t speed)
{
	const struct hakios_lga_pcie_want want = { .step = 5, .phy_table = s5400.files.phy, .phy_table_length = s5400.files.phy_size,
		.speed = speed };
	const char *why = hakios_lga_pcie_bring_up(PORT, &want);

	if (why != NULL) {
		return why;
	}
	s5400.link = true;
	if ((why = endpoint_ready()) != NULL) {
		s5400_link_down();
	}
	return why;
}

/* the port's driver takes its leave to write memory first. Its doorbell must not be touched from here on: a read would not end */
void
s5400_link_down(void)
{
	if (s5400.link) {
		s5400.link = false;
		hakios_lga_pcie_down(PORT);
	}
}

const char *
s5400_ring(uint32_t bell)
{
	if (!s5400.link) {
		return "the link is down";
	}
	s5400_sync();
	for (uint32_t i = 0; i < BELL_TRIES; i++) {
		ml_io_write32(bell_va, S5400_BELL | bell);
		if (ml_io_read32(bell_va) != 0xffffffffu) {
			return NULL;
		}
		s5400_wait(1);
	}
	return "its doorbell does not answer";
}
