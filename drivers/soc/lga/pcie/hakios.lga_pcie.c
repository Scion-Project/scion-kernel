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
 * A chip's own driver does not need these: it asks for its port with hakios_lga_pcie_bring_up() (hakios.lga_pcie.h) and
 * switches it off with hakios_lga_pcie_down(). Nothing is touched without lga_pcie= or such a driver. Whatever step fails,
 * the port is switched off again (resets held, its domain off) and the failure said once. The subsystem is never switched
 * off: UFS and USB are in them.
 *
 * Not done here: interrupts (nothing is taken; a chip's driver polls for now) and the low-power link states. The PHY's
 * firmware corrections are Google's and not in this repository: a driver that has read the phone's own copy hands it over
 * (hakios.lga_pcie_phy_table.h); lga_pcie= alone runs the PHY on its ROM's firmware.
 *
 * Sources: the headers above say where each fact is from (Google's GPL-2.0 driver, read for the facts; the stock
 * device tree for the addresses and numbers). The secure monitor's clock call is the one hakios.ufshc.lga.h already
 * makes for storage. Compiled against stand-ins of the kernel's headers only. Not run on a phone: whether the link
 * trains without the corrections, and what the boot loader leaves of the port, is unknown.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_pcie.h"
#include "hakios.lga_pcie_phy_table.h"
#include "hakios.lga_pcie_seq.h"

#define SIP_CLK_CONTROL         0x82000702u     /* the clocks the stock tree marks use-smc */
#define START_WAIT_MS           500             /* after the CPM's and the pads' own start */

/* one port: its mappings, how its parts are reached (each function below gets this as its context), and how far it is */
struct port {
	const struct lga_pcie_port *facts;
	unsigned nr;
	vm_offset_t sii, top, phy, dbi, atu, cfg;
	struct lga_pcie_hw hw;
	struct dwc_pcie core;
	struct hakios_lga_pcie_endpoint endpoint;
	bool powered, linked;
	volatile bool ready;
};

static LCK_GRP_DECLARE(pcie_group, "hakios-lga-pcie");
static LCK_MTX_DECLARE(pcie_lock, &pcie_group);          /* a port on its way up or down */
static struct port ports[LGA_PCIE_PORTS];
static thread_call_t start_call;
static uint32_t mode;                                   /* lga_pcie= */
static unsigned mode_port;                              /* lga_pcie_port= */

static uint32_t
glue_rd(void *ctx, enum lga_pcie_space space, uint32_t off)
{
	struct port *p = ctx;
	return *(volatile uint32_t *)((space == LGA_PCIE_TOP ? p->top : p->sii) + off);
}

static void
glue_wr(void *ctx, enum lga_pcie_space space, uint32_t off, uint32_t v)
{
	struct port *p = ctx;
	*(volatile uint32_t *)((space == LGA_PCIE_TOP ? p->top : p->sii) + off) = v;
}

static void
phy_ram(void *ctx, uint32_t off, uint16_t v)
{
	*(volatile uint16_t *)(((struct port *)ctx)->phy + off) = v;
}

static uint32_t
core_rd(void *ctx, enum dwc_space space, uint32_t off)
{
	struct port *p = ctx;
	return *(volatile uint32_t *)((space == DWC_ATU ? p->atu : p->dbi) + off);
}

static void
core_wr(void *ctx, enum dwc_space space, uint32_t off, uint32_t v)
{
	struct port *p = ctx;
	*(volatile uint32_t *)((space == DWC_ATU ? p->atu : p->dbi) + off) = v;
}

static uint32_t
ep_rd(void *ctx, uint16_t off)
{
	return *(volatile uint32_t *)(((struct port *)ctx)->cfg + (off & ~3u));
}

static void
ep_wr(void *ctx, uint16_t off, uint32_t v)
{
	*(volatile uint32_t *)(((struct port *)ctx)->cfg + (off & ~3u)) = v;
}

/* the long waits (an endpoint's power, PERST#) without the CPU, which the callers may: they are threads */
static void
wait_us(void *ctx __unused, uint32_t us)
{
	if (us >= 1000) {
		delay_for_interval(us, NSEC_PER_USEC);
	} else {
		delay((int)us);
	}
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

/* a port's registers mapped, and the functions above given to its parts; once. False: no such port, or no mapping */
static bool
prepare(unsigned nr)
{
	if (nr >= LGA_PCIE_PORTS) {
		return false;
	}
	struct port *p = &ports[nr];
	const struct lga_pcie_port *f = &lga_pcie_ports[nr];
	if (p->facts != NULL) {
		return true;
	}
	p->nr = nr;
	p->sii = ml_io_map((vm_offset_t)f->sii_pa, LGA_PCIE_SII_SIZE);
	p->top = ml_io_map((vm_offset_t)f->top_pa, LGA_PCIE_TOP_SIZE);
	p->phy = ml_io_map((vm_offset_t)f->phy_pa, LGA_PCIE_PHY_RAM_SIZE);
	p->dbi = ml_io_map((vm_offset_t)f->dbi_pa, LGA_PCIE_DBI_SIZE);
	p->atu = ml_io_map((vm_offset_t)f->atu_pa, LGA_PCIE_ATU_SIZE);
	p->cfg = ml_io_map((vm_offset_t)f->cfg_pa, 0x1000);
	if (p->sii == 0 || p->top == 0 || p->phy == 0 || p->dbi == 0 || p->atu == 0 || p->cfg == 0) {
		return false;
	}
	p->hw = (struct lga_pcie_hw){ glue_rd, glue_wr, phy_ram, power, domain, reset, aux_clock, pad, wait_us, p };
	p->core = (struct dwc_pcie){ core_rd, core_wr, wait_us, p, true, f->cfg_pa, LGA_PCIE_CFG_SIZE, f->mem_pa, LGA_PCIE_MEM_SIZE,
		                     f->lanes, f->max_speed };
	p->facts = f;
	return true;
}

bool
hakios_lga_pcie_endpoint(unsigned nr, struct hakios_lga_pcie_endpoint *ep)
{
	if (nr >= LGA_PCIE_PORTS || !ports[nr].ready) {
		return false;
	}
	*ep = ports[nr].endpoint;
	return true;
}

enum lga_pcie_smmu
hakios_lga_pcie_smmu(const char *who, const char *when)
{
	static const char *const does[] = {
		[LGA_PCIE_SMMU_BYPASS] = "everything passes through it as it is",
		[LGA_PCIE_SMMU_REFUSES] = "IT REFUSES what it does not translate",
		[LGA_PCIE_SMMU_TRANSLATES] = "IT TRANSLATES",
		[LGA_PCIE_SMMU_CHANGING] = "IT IS BEING CHANGED",
	};
	static vm_offset_t smmu;
	uint32_t cr0, ack, gbpa;
	enum lga_pcie_smmu state;

	lck_mtx_lock(&pcie_lock);
	if (smmu == 0) {
		smmu = ml_io_map(LGA_PCIE_SMMU_PA, LGA_PCIE_SMMU_SIZE);
	}
	lck_mtx_unlock(&pcie_lock);
	if (smmu == 0) {
		say("%s: the port's SMMU cannot be mapped\n", who);
		return LGA_PCIE_SMMU_CHANGING;
	}
	cr0 = *(volatile uint32_t *)(smmu + LGA_PCIE_SMMU_CR0);
	ack = *(volatile uint32_t *)(smmu + LGA_PCIE_SMMU_CR0ACK);
	gbpa = *(volatile uint32_t *)(smmu + LGA_PCIE_SMMU_GBPA);
	state = lga_pcie_smmu_does(cr0, ack, gbpa);
	say("%s: %s: the port's SMMU: CR0 %x (acknowledged %x), GBPA %x: %s\n", who, when, cr0, ack, gbpa, does[state]);
	return state;
}

/* step 4: NULL with the link up */
static const char *
link(struct port *p, uint8_t speed)
{
	uint8_t ltssm = 0;
	p->core.max_speed = lga_pcie_speed(p->facts, speed);
	if (!dwc_rc_setup(&p->core)) {
		return "the core is not a PCIe root port as this kernel knows one";
	}
	dwc_rc_tune(&p->core, p->facts->eq_off, p->facts->rx_data_credits);
	const char *why = lga_pcie_link_start(&p->hw, p->facts);
	if (why == NULL) {
		why = lga_pcie_link_wait(&p->hw, p->facts, &p->core, &ltssm);
		if (why != NULL) {
			say("lga_pcie: training stopped in state %x\n", ltssm);
		}
	}
	p->linked = why == NULL;
	if (why == NULL && dwc_link_now(&p->core, &p->endpoint.speed, &p->endpoint.width)) {
		say("lga_pcie: the link is up: generation %u, %u lane(s)\n", p->endpoint.speed, p->endpoint.width);
	}
	return why;
}

/* step 5: NULL with the endpoint decoding its memory */
static const char *
find(struct port *p, bool mastering)
{
	struct hakios_lga_pcie_endpoint *ep = &p->endpoint;
	ep->cfg = (struct pci_cfg){ ep_rd, ep_wr, p };
	if (!dwc_map_cfg(&p->core, 1, 0, 0)) {
		return "the core did not take the configuration window";
	}
	if (!pci_cfg_ident(&ep->cfg, &ep->ident)) {
		return "nothing answers behind the port";
	}
	say("lga_pcie: %04x:%04x, class %06x, revision %x\n", ep->ident.vendor, ep->ident.device, ep->ident.class_code, ep->ident.revision);
	if (!pci_cfg_probe_bars(&ep->cfg, ep->bars)) {
		return "the endpoint was already decoding: its BARs are not sized";
	}
	if (!pci_cfg_place_bars(&ep->cfg, ep->bars, p->core.mem_base, p->core.mem_size)) {
		return "the endpoint's BARs do not fit the port's window";
	}
	if (!dwc_map_mem(&p->core)) {
		return "the core did not take the memory window";
	}
	pci_cfg_command(&ep->cfg, true, mastering);
	for (unsigned i = 0; i < PCI_CFG_BARS; i++) {
		if (ep->bars[i].present) {
			say("lga_pcie: BAR %u: %llx bytes at %llx%s\n", i, (unsigned long long)ep->bars[i].size, (unsigned long long)ep->bars[i].addr,
			    ep->bars[i].is64 ? " (64-bit)" : "");
		}
	}
	return NULL;
}

/* with the lock held */
static void
down(struct port *p)
{
	if (p->ready) {
		p->ready = false;
		pci_cfg_command(&p->endpoint.cfg, false, false);
	}
	if (p->linked) {
		p->linked = false;
		lga_pcie_link_stop(&p->hw, p->facts);
	}
	if (p->powered) {
		p->powered = false;
		lga_pcie_power_off(&p->hw, p->facts);
	}
}

static const char *
up(struct port *p, const struct hakios_lga_pcie_want *want)
{
	const struct lga_pcie_port *f = p->facts;
	const uint8_t *table = want->phy_table;
	uint32_t state = 0;
	const char *why = hakios_lga_cpm_power_get(f->subsystem, &state);
	say("lga_pcie: port %u (%s): registers at %llx, windows at %llx and %llx, %u lane(s), up to generation %u\n", p->nr, f->what,
	    (unsigned long long)f->sii_pa, (unsigned long long)f->cfg_pa, (unsigned long long)f->mem_pa, f->lanes, f->max_speed);
	if (why != NULL) {
		say("lga_pcie: the CPM: nothing switched\n");
		return why;
	}
	say("lga_pcie: subsystem %u is in state %u\n", f->subsystem, state);
	if (want->step < 2) {
		return NULL;
	}
	why = lga_pcie_power_on(&p->hw, f);
	if (why != NULL) {
		return why;
	}
	p->powered = true;
	say("lga_pcie: powered: PHY config %x, PHY status %x, link status %x, reset status %x\n", glue_rd(p, LGA_PCIE_TOP, LGA_PCIE_PHY_CFG1),
	    glue_rd(p, LGA_PCIE_TOP, LGA_PCIE_PHY_STATUS1), glue_rd(p, LGA_PCIE_TOP, LGA_PCIE_CTL_STATUS1),
	    glue_rd(p, LGA_PCIE_TOP, LGA_PCIE_RESET_STATUS));
	if (want->step >= 3) {
		if (table != NULL && !lga_pcie_phy_table_ok(table, want->phy_table_length)) {
			say("lga_pcie: the PHY's corrections (%zu bytes) are not a table this kernel knows: left out\n", want->phy_table_length);
			table = NULL;
		}
		why = lga_pcie_phy_start(&p->hw, f, table);
		if (why == NULL) {
			say("lga_pcie: the PHY is started on %s: status %x, pipe %x, power state %x\n", table != NULL ? "the phone's own corrections" :
			    "its ROM's firmware alone", glue_rd(p, LGA_PCIE_TOP, LGA_PCIE_PHY_STATUS1),
			    glue_rd(p, LGA_PCIE_TOP, LGA_PCIE_PIPE_COMMON_STATUS), glue_rd(p, LGA_PCIE_SII, LGA_PCIE_PM_STATE));
		}
	}
	if (why == NULL && want->step >= 4) {
		why = link(p, want->speed);
	}
	if (why == NULL && want->step >= 5) {
		why = find(p, want->mastering);
		p->ready = why == NULL;
	}
	if (why != NULL) {
		down(p);
		say("lga_pcie: port %u is switched off again\n", p->nr);
	}
	return why;
}

const char *
hakios_lga_pcie_bring_up(unsigned nr, const struct hakios_lga_pcie_want *want)
{
	const char *why;
	lck_mtx_lock(&pcie_lock);
	if (!prepare(nr)) {
		why = "no such port, or no mapping of its registers";
	} else if (ports[nr].powered) {
		why = "the port is already up for another";
	} else {
		why = up(&ports[nr], want);
	}
	lck_mtx_unlock(&pcie_lock);
	return why;
}

void
hakios_lga_pcie_down(unsigned nr)
{
	if (nr >= LGA_PCIE_PORTS) {
		return;
	}
	lck_mtx_lock(&pcie_lock);
	down(&ports[nr]);
	lck_mtx_unlock(&pcie_lock);
}

static void
start(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	const struct hakios_lga_pcie_want want = { .step = mode, .mastering = true };
	const char *why = hakios_lga_pcie_bring_up(mode_port, &want);
	if (why != NULL) {
		say("lga_pcie: %s\n", why);
	}
}

__startup_func
static void
lga_pcie_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_pcie", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	(void)PE_parse_boot_argn("lga_pcie_port", &mode_port, sizeof(mode_port));
	if (mode_port >= LGA_PCIE_PORTS) {
		say("lga_pcie: no port %u: nothing started\n", mode_port);
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_pcie: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_pcie_init);
