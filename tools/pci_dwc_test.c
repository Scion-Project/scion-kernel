// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/pci/hakios.pci_cfg.h and hakios.dwc_pcie.h on a computer (tools/pci-dwc-test.sh, under the sanitizers):
 * a made-up endpoint's configuration space, honest and hostile, and a model of the DesignWare core that keeps its
 * registers, guards its read-only fields and routes a CPU address through its iATU the way the core does, in both
 * layouts. The script then builds it against copies of the headers with one mistake put into each, and each must make
 * it fail.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.dwc_pcie.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* ---- an endpoint: 256 bytes of configuration space, BARs that size the standard way ---- */
struct ep {
	uint32_t w[64];
	uint64_t bar_size[6];           /* 0: not there */
	uint8_t bar_low[6];             /* the type bits of the lower word */
	bool upper[6];                  /* this word is the upper half of the BAR before it */
	unsigned writes;
};

static uint32_t
ep_rd(void *ctx, uint16_t off)
{
	struct ep *e = ctx;
	return off < 256 ? e->w[off / 4] : 0xffffffffu;
}

static void
ep_wr(void *ctx, uint16_t off, uint32_t v)
{
	struct ep *e = ctx;
	e->writes++;
	if (off >= 0x10 && off < 0x28) {
		unsigned i = (off - 0x10) / 4;
		if (e->upper[i]) {
			uint64_t mask = ~(e->bar_size[i - 1] - 1);
			e->w[off / 4] = v & (uint32_t)(mask >> 32);
		} else if (e->bar_size[i]) {
			uint64_t mask = ~(e->bar_size[i] - 1);
			e->w[off / 4] = (v & (uint32_t)mask & ~0xfu) | e->bar_low[i];
		}
		return;                 /* a BAR that is not there reads as zero whatever is written */
	}
	if (off == 4) {
		e->w[1] = (e->w[1] & 0xffff0000u) | (v & 0xffff);
		return;
	}
	if (off < 256 && off >= 0x40) {
		e->w[off / 4] = v;
	}
}

/* a Broadcom-like radio: a 64-bit 32 KB BAR, a 64-bit 8 MB BAR, a 32-bit 4 KB one, capabilities at 0x48 -> 0x58 -> 0xac */
static void
ep_make(struct ep *e)
{
	memset(e, 0, sizeof(*e));
	e->w[0] = 0x441f14e4;
	e->w[1] = (1u << 20);                           /* a capability list; decoding off */
	e->w[2] = (0x028000u << 8) | 0x02;
	e->w[0x34 / 4] = 0x48;
	e->w[0x48 / 4] = 0x5801;                        /* power management, next 0x58 */
	e->w[0x58 / 4] = 0xac05;                        /* MSI, next 0xac */
	e->w[0xac / 4] = 0x0010;                        /* PCI Express, the last */
	e->bar_size[0] = 0x8000;    e->bar_low[0] = 4;  e->upper[1] = true;
	e->bar_size[2] = 0x800000;  e->bar_low[2] = 4;  e->upper[3] = true;
	e->bar_size[4] = 0x1000;    e->bar_low[4] = 0;
	for (int i = 0; i < 6; i++) {
		if (e->bar_size[i]) {
			e->w[4 + i] = e->bar_low[i];
		}
	}
}

static void
cfg_tests(void)
{
	struct ep e;
	ep_make(&e);
	struct pci_cfg c = { ep_rd, ep_wr, &e };
	struct pci_ident id;
	CHECK(pci_cfg_ident(&c, &id) && id.vendor == 0x14e4 && id.device == 0x441f && id.class_code == 0x028000 &&
	    id.revision == 2 && id.header == 0, "the identity");
	CHECK(pci_cfg_find_cap(&c, PCI_CAP_EXPRESS) == 0xac && pci_cfg_find_cap(&c, PCI_CAP_MSI) == 0x58, "capabilities found");
	CHECK(pci_cfg_find_cap(&c, 0x11) == 0, "a capability that is not there");

	struct pci_bar b[PCI_CFG_BARS];
	CHECK(pci_cfg_probe_bars(&c, b), "the BARs probed");
	CHECK(b[0].present && b[0].is64 && b[0].size == 0x8000 && !b[1].present, "BAR 0: 64-bit, 32 KB, and BAR 1 its upper half");
	CHECK(b[2].present && b[2].is64 && b[2].size == 0x800000 && !b[3].present, "BAR 2: 64-bit, 8 MB");
	CHECK(b[4].present && !b[4].is64 && b[4].size == 0x1000 && !b[5].present, "BAR 4: 32-bit, 4 KB; BAR 5 absent");
	CHECK(e.w[4] == 4 && e.w[5] == 0 && e.w[6] == 4 && e.w[8] == 0, "probing puts every BAR back");

	unsigned before = e.writes;
	CHECK(!pci_cfg_place_bars(&c, b, 0x40200000, 0x800000) && e.writes == before, "a window too small: refused, nothing written");
	CHECK(pci_cfg_place_bars(&c, b, 0x40200000, 0x1fe00000), "the BARs placed");
	CHECK(b[2].addr == 0x40800000 && b[0].addr == 0x41000000 && b[4].addr == 0x41008000, "largest first, each on its own size");
	CHECK((e.w[6] & ~0xfu) == 0x40800000 && (e.w[4] & ~0xfu) == 0x41000000 && e.w[8] == 0x41008000, "the BARs hold the addresses");
	for (int i = 0; i < 6; i++) {
		for (int j = i + 1; j < 6; j++) {
			if (b[i].present && b[j].present) {
				CHECK(b[i].addr + b[i].size <= b[j].addr || b[j].addr + b[j].size <= b[i].addr, "no two overlap");
			}
		}
	}
	pci_cfg_command(&c, true, false);
	CHECK((e.w[1] & 7) == PCI_COMMAND_MEMORY && (e.w[1] >> 16) == 0x10, "memory on, mastering off, the status left");
	CHECK(!pci_cfg_probe_bars(&c, b), "probing refused while the function decodes");

	/* a 32-bit BAR may not land above 4 GB, a 64-bit one may */
	ep_make(&e);
	CHECK(pci_cfg_probe_bars(&c, b) && !pci_cfg_place_bars(&c, b, 0x100000000ull, 0x10000000), "a 32-bit BAR above 4 GB: refused");
	e.bar_size[4] = 0; e.w[8] = 0;
	CHECK(pci_cfg_probe_bars(&c, b) && pci_cfg_place_bars(&c, b, 0x100000000ull, 0x10000000) && e.w[7] == 1, "64-bit BARs above 4 GB");
	CHECK(!pci_cfg_place_bars(&c, b, 0xfffffffffff00000ull, 0x200000), "a window that wraps: refused");

	/* hostile: what an endpoint may say */
	ep_make(&e);
	e.w[0] = 0xffffffff;
	CHECK(!pci_cfg_ident(&c, &id), "all ones: nothing there");
	e.w[0] = 0;
	CHECK(!pci_cfg_ident(&c, &id), "all zeroes: nothing there");
	ep_make(&e);
	e.w[0xac / 4] = 0x4899;                         /* the list loops back to 0x48 */
	CHECK(pci_cfg_find_cap(&c, PCI_CAP_EXPRESS) == 0, "a capability list that never ends, ended");
	ep_make(&e);
	e.w[0x34 / 4] = 0x10;
	CHECK(pci_cfg_find_cap(&c, PCI_CAP_MSI) == 0, "a capability pointer into the header: the end");
	e.w[0x34 / 4] = 0x4a;
	CHECK(pci_cfg_find_cap(&c, PCI_CAP_MSI) == 0, "an unaligned capability pointer: the end");
	ep_make(&e);
	e.w[1] = 0;
	CHECK(pci_cfg_find_cap(&c, PCI_CAP_MSI) == 0, "no capability list bit: none looked for");
	ep_make(&e);
	e.bar_size[4] = 0; e.w[8] = 0;
	e.bar_size[5] = 0x10000; e.bar_low[5] = 4; e.w[9] = 4;  /* a 64-bit BAR in the last word */
	CHECK(pci_cfg_probe_bars(&c, b) && !b[5].present, "a 64-bit BAR with no upper half: not a BAR");
	ep_make(&e);
	e.bar_size[4] = 0x1800; e.w[8] = 0;             /* not a power of two */
	CHECK(pci_cfg_probe_bars(&c, b) && (!b[4].present || (b[4].size & (b[4].size - 1)) == 0), "a size that is not a power of two is never believed");
}

/* ---- the core: DBI, an iATU of 4 outbound regions in either layout, and what a CPU address reaches ---- */
struct core {
	uint32_t dbi[0x1000 / 4];
	uint32_t atu[4][8];             /* CTRL1, CTRL2, LOWER_BASE, UPPER_BASE, LIMIT, LOWER_TARGET, UPPER_TARGET */
	bool unroll;
	uint32_t viewport;
	int enable_lag;                 /* reads of CTRL2 before a new enable shows */
	int lag_left[4];
	bool never_enable;
	unsigned ro_violations, waits;
	uint32_t class_at_reset;
};

#define EXP 0x70                        /* the root port's PCI Express capability */

static void
core_make(struct core *k, bool unroll)
{
	memset(k, 0, sizeof(*k));
	k->unroll = unroll;
	k->dbi[0] = 0xabcd16c3;
	k->dbi[1] = 1u << 20;
	k->class_at_reset = (0x0b2000u << 8) | 1;       /* built as a processor, as some are */
	k->dbi[2] = k->class_at_reset;
	k->dbi[0x34 / 4] = 0x40;
	k->dbi[0x40 / 4] = 0x7001;
	k->dbi[EXP / 4] = 0x0010;
	k->dbi[(EXP + 0x0c) / 4] = 0x00435c44;          /* LNKCAP: generation 4 */
	k->dbi[(EXP + 0x10) / 4] = (0x13u << 16);       /* LNKSTA: generation 3, one lane */
	k->dbi[DWC_PORT_LINK_CTRL / 4] = 0x00070120;    /* four lanes at reset */
	k->dbi[DWC_LINK_WIDTH_SPEED_CTRL / 4] = 0x0000040c;
	k->dbi[DWC_VC0_P_RX_Q_CTRL / 4] = 0xc0000abc;
}

static uint32_t *
core_atu_reg(struct core *k, unsigned region, uint32_t reg)
{
	static uint32_t sink;
	return region < 4 && reg <= DWC_ATU_UPPER_TARGET ? &k->atu[region][reg / 4] : &sink;
}

static uint32_t
core_atu_rd(struct core *k, unsigned region, uint32_t reg)
{
	uint32_t v = *core_atu_reg(k, region, reg);
	if (reg == DWC_ATU_CTRL2 && region < 4 && (v & DWC_ATU_ENABLE)) {
		if (k->never_enable) {
			return v & ~DWC_ATU_ENABLE;
		}
		if (k->lag_left[region] > 0) {
			k->lag_left[region]--;
			return v & ~DWC_ATU_ENABLE;
		}
	}
	return v;
}

static void
core_atu_wr(struct core *k, unsigned region, uint32_t reg, uint32_t v)
{
	if (reg == DWC_ATU_CTRL2 && region < 4 && (v & DWC_ATU_ENABLE)) {
		k->lag_left[region] = k->enable_lag;
	}
	*core_atu_reg(k, region, reg) = v;
}

static uint32_t
core_rd(void *ctx, enum dwc_space space, uint32_t off)
{
	struct core *k = ctx;
	if (space == DWC_ATU) {
		CHECK(k->unroll, "the ATU block asked for only when the iATU is unrolled");
		return core_atu_rd(k, off / DWC_ATU_UNROLL_REGION, off % DWC_ATU_UNROLL_REGION);
	}
	if (!k->unroll && off >= DWC_ATU_VIEWPORT_REGS && off <= DWC_ATU_VIEWPORT_REGS + DWC_ATU_UPPER_TARGET) {
		return core_atu_rd(k, k->viewport, off - DWC_ATU_VIEWPORT_REGS);
	}
	return off < 0x1000 ? k->dbi[off / 4] : 0;
}

static void
core_wr(void *ctx, enum dwc_space space, uint32_t off, uint32_t v)
{
	struct core *k = ctx;
	if (space == DWC_ATU) {
		CHECK(k->unroll, "the ATU block written only when the iATU is unrolled");
		core_atu_wr(k, off / DWC_ATU_UNROLL_REGION, off % DWC_ATU_UNROLL_REGION, v);
		return;
	}
	if (!k->unroll && off == DWC_ATU_VIEWPORT) {
		k->viewport = v;
		return;
	}
	if (!k->unroll && off >= DWC_ATU_VIEWPORT_REGS && off <= DWC_ATU_VIEWPORT_REGS + DWC_ATU_UPPER_TARGET) {
		core_atu_wr(k, k->viewport, off - DWC_ATU_VIEWPORT_REGS, v);
		return;
	}
	if (off >= 0x1000) {
		return;
	}
	bool ro_open = k->dbi[DWC_MISC_CONTROL_1 / 4] & DWC_DBI_RO_WR_EN;
	if ((off == PCI_CFG_CLASS || off == EXP + DWC_EXP_LNKCAP) && !ro_open) {
		if (v != k->dbi[off / 4]) {
			k->ro_violations++;
		}
		return;                                 /* read-only: the write is lost */
	}
	if (off == EXP + DWC_EXP_LNKCTL) {
		k->dbi[off / 4] = (k->dbi[off / 4] & ~(v & 0xffff0000u) & 0xffff0000u) | (v & 0xffff);   /* LNKSTA clears on 1 */
		return;
	}
	if (off == PCI_CFG_COMMAND) {
		k->dbi[1] = (k->dbi[1] & 0xffff0000u) | (v & 0xffff);
		return;
	}
	k->dbi[off / 4] = v;
}

static void
core_wait(void *ctx, uint32_t us)
{
	(void)us;
	((struct core *)ctx)->waits++;
}

/* what the core makes of a CPU address: 0 nothing (no region claims it), else the type + 1, and the request's address */
static int
core_route(struct core *k, uint64_t cpu, uint64_t *bus_addr)
{
	for (unsigned r = 0; r < 4; r++) {
		uint32_t *a = k->atu[r];
		if (!(a[1] & DWC_ATU_ENABLE)) {
			continue;
		}
		uint64_t base = ((uint64_t)a[3] << 32) | a[2], limit = ((uint64_t)a[3] << 32) | a[4];
		if (cpu >= base && cpu <= limit) {
			*bus_addr = (((uint64_t)a[6] << 32) | a[5]) + (cpu - base);
			return (int)(a[0] & 0x1f) + 1;
		}
	}
	return 0;
}

static struct dwc_pcie
lga_like(struct core *k)
{
	/* the Tensor G5's first port, from its device tree: config at 0x40000000 (1 MB), memory from 0x40200000 */
	return (struct dwc_pcie){ core_rd, core_wr, core_wait, k, k->unroll, 0x40000000, 0x100000, 0x40200000, 0x1fe00000, 1, 3 };
}

static void
dwc_tests(bool unroll)
{
	struct core k;
	core_make(&k, unroll);
	struct dwc_pcie p = lga_like(&k);
	uint64_t bus;

	CHECK(dwc_rc_setup(&p), "the root port set up");
	CHECK((k.dbi[2] >> 8) == 0x060400 && (k.dbi[2] & 0xff) == 1, "a bridge now, its revision kept");
	CHECK(k.ro_violations == 0, "no read-only field written while the fields are closed");
	CHECK(!(k.dbi[DWC_MISC_CONTROL_1 / 4] & DWC_DBI_RO_WR_EN), "the read-only fields closed again");
	CHECK((k.dbi[(EXP + 0x0c) / 4] & 0xf) == 3 && (k.dbi[(EXP + 0x30) / 4] & 0xf) == 3, "generation 3 the most, and the target");
	CHECK((k.dbi[(EXP + 0x0c) / 4] & ~0xfu) == 0x00435c40, "the rest of LNKCAP kept");
	CHECK((k.dbi[DWC_PORT_LINK_CTRL / 4] & DWC_PORT_LINK_MODE_MASK) == (1u << 16) && (k.dbi[DWC_PORT_LINK_CTRL / 4] & DWC_PORT_LINK_DLL_EN),
	    "one lane in the link mode");
	CHECK((k.dbi[DWC_LINK_WIDTH_SPEED_CTRL / 4] & DWC_NUM_LANES_MASK) == (1u << 8) && (k.dbi[DWC_LINK_WIDTH_SPEED_CTRL / 4] & DWC_SPEED_CHANGE),
	    "one lane in the width, a speed change asked for");
	CHECK((k.dbi[0x18 / 4] & 0xffffff) == 0x010100, "bus 0 above, bus 1 below");
	CHECK((k.dbi[1] & 7) == (PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER), "the port forwards memory and masters");

	uint8_t speed, width;
	CHECK(dwc_link_now(&p, &speed, &width) && speed == 3 && width == 1, "the link's speed and width");
	k.dbi[(EXP + 0x10) / 4] |= DWC_EXP_LNKSTA_TRAINING | (1u << 30);
	CHECK(dwc_link_training(&p), "training seen");
	CHECK(dwc_retrain(&p) && (k.dbi[(EXP + 0x10) / 4] & DWC_EXP_LNKCTL_RETRAIN) && (k.dbi[(EXP + 0x10) / 4] & (1u << 30)),
	    "a retrain asked for without clearing a status bit");

	dwc_rc_tune(&p, false, 0);
	CHECK(!(k.dbi[DWC_GEN3_RELATED / 4] & DWC_GEN3_EQ_DISABLE) && k.dbi[DWC_VC0_P_RX_Q_CTRL / 4] == 0xc0000abc, "nothing tuned unless asked");
	dwc_rc_tune(&p, true, 0x51);
	CHECK((k.dbi[DWC_GEN3_RELATED / 4] & DWC_GEN3_EQ_DISABLE) && k.dbi[DWC_VC0_P_RX_Q_CTRL / 4] == 0xc0000051, "equalization off, 0x51 credits");

	CHECK(core_route(&k, 0x40000000, &bus) == 0, "before a mapping, the window reaches nothing");
	CHECK(dwc_map_cfg(&p, 1, 0, 0), "the window aimed at 1:0.0");
	CHECK(core_route(&k, 0x40000010, &bus) == DWC_ATU_TYPE_CFG0 + 1 && bus == 0x01000010, "a type 0 request to 1:0.0, register 0x10");
	CHECK(core_route(&k, 0x400fffff, &bus) == DWC_ATU_TYPE_CFG0 + 1 && core_route(&k, 0x40100000, &bus) == 0, "the window ends where it should");
	CHECK(dwc_map_cfg(&p, 2, 3, 1) && core_route(&k, 0x40000000, &bus) == DWC_ATU_TYPE_CFG1 + 1 && bus == 0x02190000, "a type 1 request to 2:3.1");
	CHECK(!dwc_map_cfg(&p, 0, 0, 0) && !dwc_map_cfg(&p, 1, 32, 0) && !dwc_map_cfg(&p, 1, 0, 8), "the port itself and bad numbers refused");

	CHECK(dwc_map_mem(&p), "the memory window opened");
	CHECK(core_route(&k, 0x40200000, &bus) == DWC_ATU_TYPE_MEM + 1 && bus == 0x40200000, "memory: CPU address = bus address");
	CHECK(core_route(&k, 0x5fffffff, &bus) == DWC_ATU_TYPE_MEM + 1 && bus == 0x5fffffff && core_route(&k, 0x60000000, &bus) == 0, "to its last byte and no further");
	CHECK(core_route(&k, 0x40000000, &bus) == DWC_ATU_TYPE_CFG1 + 1, "the configuration window still its own region");

	/* the enable shows late: waited for; never: reported */
	k.enable_lag = 3;
	unsigned waits = k.waits;
	CHECK(dwc_map_cfg(&p, 1, 0, 0) && k.waits == waits + 3, "an enable that shows on the fourth read: waited three times");
	k.never_enable = true;
	CHECK(!dwc_map_cfg(&p, 1, 0, 0), "an enable that never shows: reported");
	k.never_enable = false;
	k.enable_lag = 0;

	/* the whole way: the endpoint found and set up through the window */
	struct ep e;
	ep_make(&e);
	struct pci_cfg c = { ep_rd, ep_wr, &e };
	struct pci_ident id;
	struct pci_bar b[PCI_CFG_BARS];
	CHECK(dwc_map_cfg(&p, 1, 0, 0) && core_route(&k, p.cfg_base, &bus) == DWC_ATU_TYPE_CFG0 + 1 &&
	    pci_cfg_ident(&c, &id) && pci_cfg_probe_bars(&c, b) && pci_cfg_place_bars(&c, b, p.mem_base, p.mem_size), "an endpoint set up");
	for (int i = 0; i < 6; i++) {
		if (b[i].present) {
			CHECK(core_route(&k, b[i].addr, &bus) == DWC_ATU_TYPE_MEM + 1 && core_route(&k, b[i].addr + b[i].size - 1, &bus) == DWC_ATU_TYPE_MEM + 1,
			    "each BAR inside the memory window");
		}
	}

	/* parameters that make no sense: nothing written */
	struct core fresh;
	core_make(&fresh, unroll);
	struct dwc_pcie bad = lga_like(&fresh);
	struct core snap = fresh;
	bad.lanes = 3;
	CHECK(!dwc_rc_setup(&bad) && !memcmp(&snap, &fresh, sizeof(snap)), "three lanes: refused, nothing written");
	bad = lga_like(&fresh); bad.max_speed = 5;
	CHECK(!dwc_rc_setup(&bad) && !memcmp(&snap, &fresh, sizeof(snap)), "generation 5: refused");
	bad = lga_like(&fresh); bad.cfg_base = 0xfffff000; bad.cfg_size = 0x2000;
	CHECK(!dwc_map_cfg(&bad, 1, 0, 0), "a configuration window across 4 GB: refused");
	bad = lga_like(&fresh); bad.mem_base = 0x40080000;
	CHECK(!dwc_map_mem(&bad), "a memory window over the configuration window: refused");
	fresh.dbi[1] = 0;                               /* a core with no capability list */
	snap = fresh;
	bad = lga_like(&fresh);
	CHECK(!dwc_rc_setup(&bad) && !memcmp(&snap, &fresh, sizeof(snap)), "no PCI Express capability: refused, nothing written");
	CHECK(!dwc_link_now(&bad, &speed, &width) && !dwc_retrain(&bad) && !dwc_link_training(&bad), "and no link to speak of");
}

int
main(void)
{
	cfg_tests();
	dwc_tests(true);
	dwc_tests(false);
	printf("pci_dwc_test: %d checks, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
