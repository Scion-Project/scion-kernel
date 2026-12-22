/*
 * The Pixel 10's PCIe ports (Google's glue around a DesignWare core, "google,lga-pcie"): one port brought from
 * switched off to a trained link, and the one endpoint behind it found and given its memory. Port 0 has the modem,
 * port 1 Wi-Fi. This file is the hardware and the policy; the parts are plain C beside it, each run on a computer:
 * the order of the bring-up (hakios.lga_pcie_seq.h, tools/lga-pcie-test.sh), the DesignWare core's common part and a
 * function's configuration space (drivers/soc/pci, tools/pci-dwc-test.sh). Power, resets and pads are asked of
 * hakios.lga_cpm.c and hakios.lga_gpio.c, so lga_cpm=3 and lga_gpio=2 have to be there too.
 *
 *   lga_pcie_port=N  which port, 0 (the default) or 1
 *   lga_pcie=1   a look: the port's facts, and the state of its subsystem as the CPM gives it. Nothing switched
 *   lga_pcie=2   ... the port powered: subsystem, PERST# low, (port 1: its auxiliary clock, by the secure monitor,)
 *                its power domain, three resets released; then four of its registers said
 *   lga_pcie=3   ... the PHY started on its ROM's firmware
 *   lga_pcie=4   ... the core set up and the link started; its speed and width said, or where training stuck
 *   lga_pcie=5   ... the endpoint identified, its BARs sized and placed, memory and mastering on; then
 *                hakios_lga_pcie_endpoint() gives it to the chip's driver
 * Nothing is touched without lga_pcie=. Whatever step fails, the port is switched off again (resets held, its domain
 * off) and the failure said once. The subsystem is never switched off: UFS and USB are in them.
 *
 * Not done here: interrupts (nothing is taken; a chip's driver polls for now), the low-power link states, and the
 * PHY's firmware corrections (see hakios.lga_pcie_seq.h: Google's table is not in this repository).
 *
 * Sources: the headers above say where each fact is from (Google's GPL-2.0 driver, read for the facts; the stock
 * device tree for the addresses and numbers). The secure monitor's clock call is the one hakios.ufshc.lga.h already
 * makes for storage. Compiled against stand-ins of the kernel's headers only. Not run on a phone: whether the link
 * trains without the corrections, and what the boot loader leaves of the port, is unknown.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_pcie.h"
#include "hakios.lga_pcie_seq.h"

#define SIP_CLK_CONTROL         0x82000702u     /* the clocks the stock tree marks use-smc */
#define START_WAIT_MS           500             /* after the CPM's and the pads' own start */

static const struct lga_pcie_port *port;
static unsigned port_nr;
static vm_offset_t sii_va, top_va, dbi_va, atu_va, cfg_va;
static struct lga_pcie_hw hw;
static struct dwc_pcie core;
static struct hakios_lga_pcie_endpoint endpoint;
static volatile bool endpoint_ready;
static thread_call_t start_call;
static uint32_t mode;

static uint32_t
glue_rd(void *ctx __unused, enum lga_pcie_space space, uint32_t off)
{
	return *(volatile uint32_t *)((space == LGA_PCIE_TOP ? top_va : sii_va) + off);
}

static void
glue_wr(void *ctx __unused, enum lga_pcie_space space, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)((space == LGA_PCIE_TOP ? top_va : sii_va) + off) = v;
}

static uint32_t
core_rd(void *ctx __unused, enum dwc_space space, uint32_t off)
{
	return *(volatile uint32_t *)((space == DWC_ATU ? atu_va : dbi_va) + off);
}

static void
core_wr(void *ctx __unused, enum dwc_space space, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)((space == DWC_ATU ? atu_va : dbi_va) + off) = v;
}

static uint32_t
ep_rd(void *ctx __unused, uint16_t off)
{
	return *(volatile uint32_t *)(cfg_va + (off & ~3u));
}

static void
ep_wr(void *ctx __unused, uint16_t off, uint32_t v)
{
	*(volatile uint32_t *)(cfg_va + (off & ~3u)) = v;
}

static void
wait_us(void *ctx __unused, uint32_t us)
{
	delay((int)us);
}

static const char *
power(void *ctx __unused, uint8_t subsystem)
{
	return hakios_lga_cpm_power_set(subsystem, true);
}

static const char *
domain(void *ctx __unused, uint8_t group, uint8_t id, bool on)
{
	return hakios_lga_cpm_domain(group, id, on);
}

static const char *
reset(void *ctx __unused, uint8_t lpcm, uint8_t id, bool released)
{
	return hakios_lga_cpm_reset(lpcm, id, released);
}

/* the same call Google's kernel makes for a clock marked use-smc */
static const char *
aux_clock(void *ctx __unused, uint8_t lpcm, uint8_t id, bool running)
{
	register uint64_t x0 __asm__("x0") = SIP_CLK_CONTROL;
	register uint64_t x1 __asm__("x1") = lpcm;
	register uint64_t x2 __asm__("x2") = id;
	register uint64_t x3 __asm__("x3") = running;

	__asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) : :
		      "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0 == 0 && x1 == 0 ? NULL : "the secure monitor refused the port's auxiliary clock";
}

static const char *
pad(void *ctx __unused, uint8_t bank, uint32_t nr, bool high)
{
	return hakios_lga_gpio_drive((enum lga_gpio_bank)bank, nr, high);
}

bool
hakios_lga_pcie_endpoint(unsigned nr, struct hakios_lga_pcie_endpoint *ep)
{
	if (!endpoint_ready || nr != port_nr) {
		return false;
	}
	*ep = endpoint;
	return true;
}

/* lga_pcie=4: NULL with the link up */
static const char *
link(void)
{
	uint8_t ltssm = 0;
	if (!dwc_rc_setup(&core)) {
		return "the core is not a PCIe root port as this kernel knows one";
	}
	dwc_rc_tune(&core, port->eq_off, port->rx_data_credits);
	const char *why = lga_pcie_link_start(&hw, port);
	if (why == NULL) {
		why = lga_pcie_link_wait(&hw, port, &core, &ltssm);
		if (why != NULL) {
			say("lga_pcie: training stopped in state %x\n", ltssm);
		}
	}
	if (why == NULL && dwc_link_now(&core, &endpoint.speed, &endpoint.width)) {
		say("lga_pcie: the link is up: generation %u, %u lane(s)\n", endpoint.speed, endpoint.width);
	}
	return why;
}

/* lga_pcie=5: NULL with the endpoint decoding its memory */
static const char *
find(void)
{
	endpoint.cfg = (struct pci_cfg){ ep_rd, ep_wr, NULL };
	if (!dwc_map_cfg(&core, 1, 0, 0)) {
		return "the core did not take the configuration window";
	}
	if (!pci_cfg_ident(&endpoint.cfg, &endpoint.ident)) {
		return "nothing answers behind the port";
	}
	say("lga_pcie: %04x:%04x, class %06x, revision %x\n", endpoint.ident.vendor, endpoint.ident.device,
	    endpoint.ident.class_code, endpoint.ident.revision);
	if (!pci_cfg_probe_bars(&endpoint.cfg, endpoint.bars)) {
		return "the endpoint was already decoding: its BARs are not sized";
	}
	if (!pci_cfg_place_bars(&endpoint.cfg, endpoint.bars, core.mem_base, core.mem_size)) {
		return "the endpoint's BARs do not fit the port's window";
	}
	if (!dwc_map_mem(&core)) {
		return "the core did not take the memory window";
	}
	pci_cfg_command(&endpoint.cfg, true, true);
	for (unsigned i = 0; i < PCI_CFG_BARS; i++) {
		if (endpoint.bars[i].present) {
			say("lga_pcie: BAR %u: %llx bytes at %llx%s\n", i, (unsigned long long)endpoint.bars[i].size, (unsigned long long)endpoint.bars[i].addr,
			    endpoint.bars[i].is64 ? " (64-bit)" : "");
		}
	}
	return NULL;
}

static void
start(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	uint32_t state = 0;
	const char *why = hakios_lga_cpm_power_get(port->subsystem, &state);
	say("lga_pcie: port %u (%s): registers at %llx, windows at %llx and %llx, %u lane(s), up to generation %u\n", port_nr, port->what,
	    (unsigned long long)port->sii_pa, (unsigned long long)port->cfg_pa, (unsigned long long)port->mem_pa, port->lanes, port->max_speed);
	if (why != NULL) {
		say("lga_pcie: the CPM: %s: nothing switched\n", why);
		return;
	}
	say("lga_pcie: subsystem %u is in state %u\n", port->subsystem, state);
	if (mode < 2) {
		return;
	}
	why = lga_pcie_power_on(&hw, port);
	if (why != NULL) {
		say("lga_pcie: power: %s\n", why);
		return;
	}
	say("lga_pcie: powered: PHY config %x, PHY status %x, link status %x, reset status %x\n", glue_rd(NULL, LGA_PCIE_TOP, LGA_PCIE_PHY_CFG1),
	    glue_rd(NULL, LGA_PCIE_TOP, LGA_PCIE_PHY_STATUS1), glue_rd(NULL, LGA_PCIE_TOP, LGA_PCIE_CTL_STATUS1),
	    glue_rd(NULL, LGA_PCIE_TOP, LGA_PCIE_RESET_STATUS));
	if (mode >= 3) {
		why = lga_pcie_phy_start(&hw, port);
		if (why == NULL) {
			say("lga_pcie: the PHY is started: status %x, pipe %x, power state %x\n", glue_rd(NULL, LGA_PCIE_TOP, LGA_PCIE_PHY_STATUS1),
			    glue_rd(NULL, LGA_PCIE_TOP, LGA_PCIE_PIPE_COMMON_STATUS), glue_rd(NULL, LGA_PCIE_SII, LGA_PCIE_PM_STATE));
		}
	}
	if (why == NULL && mode >= 4) {
		why = link();
	}
	if (why == NULL && mode >= 5) {
		why = find();
		if (why != NULL) {
			lga_pcie_link_stop(&hw, port);
		}
	}
	if (why != NULL) {
		say("lga_pcie: %s: the port is switched off again\n", why);
		lga_pcie_power_off(&hw, port);
		return;
	}
	endpoint_ready = mode >= 5;
}

__startup_func
static void
lga_pcie_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_pcie", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	(void)PE_parse_boot_argn("lga_pcie_port", &port_nr, sizeof(port_nr));
	if (port_nr >= LGA_PCIE_PORTS) {
		say("lga_pcie: no port %u: nothing started\n", port_nr);
		mode = 0;
		return;
	}
	port = &lga_pcie_ports[port_nr];
	sii_va = ml_io_map((vm_offset_t)port->sii_pa, LGA_PCIE_SII_SIZE);
	top_va = ml_io_map((vm_offset_t)port->top_pa, LGA_PCIE_TOP_SIZE);
	dbi_va = ml_io_map((vm_offset_t)port->dbi_pa, LGA_PCIE_DBI_SIZE);
	atu_va = ml_io_map((vm_offset_t)port->atu_pa, LGA_PCIE_ATU_SIZE);
	cfg_va = ml_io_map((vm_offset_t)port->cfg_pa, 0x1000);
	start_call = thread_call_allocate(start, NULL);
	if (sii_va == 0 || top_va == 0 || dbi_va == 0 || atu_va == 0 || cfg_va == 0 || start_call == NULL) {
		say("lga_pcie: no mapping of the port, or no call to start from: nothing started\n");
		mode = 0;
		return;
	}
	hw = (struct lga_pcie_hw){ glue_rd, glue_wr, power, domain, reset, aux_clock, pad, wait_us, NULL };
	core = (struct dwc_pcie){ core_rd, core_wr, wait_us, NULL, true, port->cfg_pa, LGA_PCIE_CFG_SIZE, port->mem_pa, LGA_PCIE_MEM_SIZE,
		                  port->lanes, port->max_speed };
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_pcie_init);
