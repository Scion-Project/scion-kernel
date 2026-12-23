// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/lga/gpio/hakios.lga_pad.h and hakios.lga_pcie_seq.h (with the ports of hakios.lga_pcie_ports.h) on a computer
 * (tools/lga-pcie-test.sh, under the sanitizers): a made-up pin controller, and a model of one PCIe port of the
 * Tensor G5 that keeps the order things were done in and counts what a real port would not forgive: a register read
 * while the port has no power, the PHY let go before its firmware was accepted, a link started with the endpoint
 * still in reset. The CPM, the secure monitor's clock and the pads can each be made to refuse.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.lga_pcie_seq.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

/* ---- a pin controller of four pads ---- */
static uint32_t padreg[4][8];
static unsigned pad_writes;

static uint32_t
pad_rd(void *ctx, uint32_t off)
{
	(void)ctx;
	return padreg[off / LGA_PAD_STRIDE][(off % LGA_PAD_STRIDE) / 4];
}

static void
pad_wr(void *ctx, uint32_t off, uint32_t v)
{
	(void)ctx;
	pad_writes++;
	padreg[off / LGA_PAD_STRIDE][(off % LGA_PAD_STRIDE) / 4] = v;
}

static void
pads(void)
{
	struct lga_pads b = { pad_rd, pad_wr, NULL, 4 };
	struct lga_pad_state s;
	padreg[2][1] = 5;               /* DMUXSEL */
	padreg[2][2] = 0x2;             /* pulled up, not driven */
	padreg[2][4] = 0xb;             /* high, and a trigger type in the bits above */
	CHECK(lga_pad_read(&b, 2, &s) && s.function == 5 && s.pull == 2 && !s.driven && !s.out_level && s.level, "a pad read");
	CHECK(pad_writes == 0, "reading writes nothing");
	CHECK(lga_pad_drive(&b, 2, true) && padreg[2][2] == 0xe && pad_writes == 1, "driven high in one write, the pull kept");
	CHECK(lga_pad_drive(&b, 2, false) && padreg[2][2] == 0xa && pad_writes == 2, "driven low in one write");
	CHECK(lga_pad_read(&b, 2, &s) && s.driven && !s.out_level, "and read back as driven low");
	padreg[2][2] = 0xe;
	CHECK(lga_pad_release(&b, 2) && padreg[2][2] == 0x6, "let go: the pull and the level kept, no longer driven");
	padreg[1][2] = 0xfffffff1;
	CHECK(lga_pad_drive(&b, 1, true) && padreg[1][2] == 0xd, "bits this kernel does not know are not written back");
	pad_writes = 0;
	CHECK(!lga_pad_drive(&b, 4, true) && !lga_pad_read(&b, 4, &s) && !lga_pad_release(&b, 9) && pad_writes == 0, "a pad the controller does not have");
	CHECK(padreg[0][2] == 0 && padreg[3][2] == 0, "the neighbours untouched");
	/* a pad's function: one bit in DMUXSEL, bit n the n-th function */
	CHECK(lga_pad_function_of(1) == 0 && lga_pad_function_of(2) == 1 && lga_pad_function_of(0x100) == 8, "which function a pad is on");
	CHECK(lga_pad_function_of(0) == 9 && lga_pad_function_of(3) == 9 && lga_pad_function_of(0x200) == 9 && lga_pad_function_of(5) == 9,
	    "a DMUXSEL that is not one of the nine");
	padreg[3][1] = 1;
	padreg[3][2] = 0x2;             /* pulled up, not driven */
	pad_writes = 0;
	CHECK(lga_pad_function(&b, 3, 1) && padreg[3][1] == 2 && padreg[3][2] == 0x2 && pad_writes == 1, "handed to its second function in one write, the pull kept");
	CHECK(lga_pad_function(&b, 3, 8) && padreg[3][1] == 0x100, "its ninth function");
	CHECK(lga_pad_function(&b, 3, 0) && padreg[3][1] == 1, "and a plain pad again");
	pad_writes = 0;
	CHECK(!lga_pad_function(&b, 3, 9) && !lga_pad_function(&b, 4, 1) && pad_writes == 0 && padreg[3][1] == 1, "a function or a pad there is not");
	padreg[3][2] = 0xa;             /* driven low from here */
	CHECK(!lga_pad_function(&b, 3, 1) && pad_writes == 0 && padreg[3][1] == 1, "a pad this kernel is driving is not handed to a block");

	padreg[3][0] = 0x35;
	CHECK(lga_pad_input(&b, 3) && padreg[3][0] == 0x135 && pad_writes == 1, "its input let in, the drive strength kept");
	CHECK(lga_pad_input(&b, 3) && padreg[3][0] == 0x135 && pad_writes == 1, "already let in: nothing written");
	CHECK(!lga_pad_input(&b, 4) && pad_writes == 1, "nor on a pad there is not");
	/* a shared wire: driven low or let go, never driven high, whatever was driven before */
	padreg[3][2] = 0xe;             /* driven high, pulled up */
	pad_writes = 0;
	CHECK(lga_pad_open_drain(&b, 3, false) && padreg[3][2] == 0xa && pad_writes == 1, "a shared wire driven low in one write, the pull kept");
	padreg[3][2] = 0xe;
	CHECK(lga_pad_open_drain(&b, 3, true) && padreg[3][2] == 0x2 && pad_writes == 2, "and let go: no level left to drive");
	CHECK(lga_pad_pull(&b, 3, LGA_PAD_PULL_NONE) && padreg[3][2] == 0x0 && lga_pad_pull(&b, 3, LGA_PAD_PULL_UP) && padreg[3][2] == 0x2, "its pull");
	padreg[3][2] = 0xffffffff;
	CHECK(lga_pad_pull(&b, 3, 1) && padreg[3][2] == 0xd, "its pull alone: what it drives stays, bits this kernel does not know do not");
	pad_writes = 0;
	CHECK(!lga_pad_pull(&b, 3, 4) && !lga_pad_pull(&b, 4, 2) && !lga_pad_open_drain(&b, 4, false) && pad_writes == 0, "a pull or a pad there is not");
	padreg[3][1] = 0;
	padreg[3][2] = 0;
}

/* a pad's interrupt: its four registers, in the order that lets nothing old through */
static uint32_t irq_order[12][2];
static unsigned irq_writes;

static void
irq_wr(void *ctx, uint32_t off, uint32_t v)
{
	if (irq_writes < 12) {
		irq_order[irq_writes][0] = off;
		irq_order[irq_writes][1] = v;
	}
	irq_writes++;
	if (off % LGA_PAD_STRIDE <= 0x1c) {
		pad_wr(ctx, off, v);
	}
}

static uint32_t
irq_rd(void *ctx, uint32_t off)
{
	return pad_rd(ctx, off);
}

static void
pad_irqs(void)
{
	static const uint32_t want[6][2] = { { 0x2020, 0 }, { 0x2010, 0xffffff09 }, { 0x2014, 1 }, { 0x2018, 1 }, { 0x201c, 1 }, { 0x2020, 1 } };
	struct lga_pads b = { irq_rd, irq_wr, NULL, 4 };
	padreg[2][1] = 1;               /* a plain pad */
	padreg[2][2] = 0x2;
	padreg[2][4] = 0xffffff0f;      /* high, some other trigger, and bits this kernel does not know */
	irq_writes = 0;
	CHECK(lga_pad_low_irq(&b, 2) && irq_writes == 6 && memcmp(irq_order, want, sizeof(want)) == 0,
	    "a pad's interrupt on while it is low: masked, the trigger, the old cleared, caught, let through");
	irq_writes = 0;
	CHECK(lga_pad_irq_done(&b, 2) && irq_writes == 2 && irq_order[0][0] == 0x2014 && irq_order[0][1] == 1 && irq_order[1][0] == 0x2018 &&
	    irq_order[1][1] == 1, "cleared: both of its registers");
	irq_writes = 0;
	CHECK(lga_pad_no_irq(&b, 2) && irq_writes == 2 && irq_order[0][0] == 0x2020 && irq_order[0][1] == 0 && irq_order[1][0] == 0x201c &&
	    irq_order[1][1] == 0, "off: masked first");
	irq_writes = 0;
	padreg[2][1] = 2;
	CHECK(!lga_pad_low_irq(&b, 2), "not for a pad a block has");
	padreg[2][1] = 1;
	padreg[2][2] = 0xa;
	CHECK(!lga_pad_low_irq(&b, 2), "nor for one that is driven from here");
	CHECK(!lga_pad_low_irq(&b, 4) && !lga_pad_irq_done(&b, 4) && !lga_pad_no_irq(&b, 4) && irq_writes == 0, "nor for one there is not");
	memset(padreg, 0, sizeof(padreg));
}

/* the AoC's controller: where the second pages of its shared pads are, every register of its 91 pads */
static void
second_pages(void)
{
	static const int page_of[91] = { [12] = 1, [13] = 2, [14] = 3, [15] = 4, [16] = 5, [17] = 6, [22] = 7, [23] = 8, [24] = 9, [25] = 10,
		[41] = 11, [42] = 12, [55] = 13, [56] = 14, [57] = 15, [58] = 16, [65] = 17, [66] = 18 };
	for (uint32_t pad = 0; pad < 91; pad++) {
		for (uint32_t reg = 0; reg < 0x1000; reg += 4) {
			uint32_t second = 0xdeadbeef;
			bool there = lga_pad_aoc_second(pad * 0x1000 + reg, &second), want = page_of[pad] != 0 && reg >= 8;
			CHECK(there == want, "which registers have a second page");
			CHECK(second == (want ? (uint32_t)(page_of[pad] - 1) * 0x1000 + reg : 0xdeadbeefu), "where it is");
		}
	}
}

/* ---- a port ---- */
enum { EV_POWER = 1, EV_PERST_LOW, EV_PERST_HIGH, EV_EN_HIGH, EV_EN_LOW, EV_AUX_ON, EV_AUX_OFF, EV_PD_ON, EV_PD_OFF,
       EV_RST = 0x10 /* + id * 2 + released */, EV_EXT_LD = 0x40, EV_PG_MODE, EV_QOS, EV_LTSSM_ON, EV_LTSSM_OFF };

struct port {
	const struct lga_pcie_port *p;
	uint32_t top[0x30];
	bool subsystem, domain, aux, rst[8], perst_high, enable_high;
	uint8_t ev[64];
	unsigned nev;
	uint64_t now, perst_high_at, enable_at;
	/* how it behaves */
	unsigned sram_after;            /* reads of PHY_STATUS1 before INIT_DONE; ~0u never */
	unsigned link_after;            /* polls after the link is started; ~0u never */
	const char *refuse_power, *refuse_domain, *refuse_aux, *refuse_pad;
	int refuse_reset;               /* id whose release is refused, -1 none */
	uint32_t refuse_pad_nr;
	/* what a real port would not forgive */
	unsigned unpowered, phy_early, link_early, enable_late;
	unsigned sram_reads, link_polls;
	bool phy_ok, started;
	uint16_t ram[0x5000];           /* the PHY's program */
	unsigned ram_writes, ram_bad;
	uint32_t debug1;
};

static void
ev(struct port *m, uint8_t e)
{
	if (m->nev < sizeof(m->ev)) {
		m->ev[m->nev++] = e;
	}
}

static bool
alive(const struct port *m)
{
	return m->subsystem && m->domain && m->rst[m->p->rst_init] && m->rst[m->p->rst_power_up];
}

static uint32_t
m_rd(void *ctx, enum lga_pcie_space space, uint32_t off)
{
	struct port *m = ctx;
	if (!alive(m)) {
		m->unpowered++;
		return 0xffffffffu;
	}
	if (space != LGA_PCIE_TOP) {
		return 0;
	}
	if (off == LGA_PCIE_PHY_STATUS1) {
		return m->sram_reads++ >= m->sram_after ? LGA_PCIE_SRAM_INIT_DONE : 0;
	}
	if (off == LGA_PCIE_CTL_STATUS1) {
		/* first the lower layer alone and no training said, then both layers while still training, then up */
		unsigned polls = m->started ? m->link_polls++ : 0;
		bool both = m->started && m->link_after != ~0u && polls >= m->link_after / 3;
		bool up = both && polls >= m->link_after;
		m->debug1 = both && !up ? DWC_DEBUG1_IN_TRAINING : 0;
		return (both ? LGA_PCIE_LINKUP : LGA_PCIE_SMLH_LINKUP) | 0x11;
	}
	return m->top[off / 4];
}

static void
m_wr(void *ctx, enum lga_pcie_space space, uint32_t off, uint32_t v)
{
	struct port *m = ctx;
	if (!alive(m)) {
		m->unpowered++;
		return;
	}
	if (space != LGA_PCIE_TOP) {
		return;
	}
	uint32_t was = m->top[off / 4];
	m->top[off / 4] = v;
	if (off == LGA_PCIE_PHY_CFG1) {
		if ((v & ~was) & LGA_PCIE_SRAM_EXT_LD_DONE) {
			ev(m, EV_EXT_LD);
			if (m->sram_reads <= m->sram_after) {
				m->phy_early++;         /* accepted before the ROM's copy was there */
			}
		}
		if ((v & ~was) & LGA_PCIE_PG_MODE_EN) {
			ev(m, EV_PG_MODE);
		}
	} else if (off == LGA_PCIE_AXI_QOS) {
		ev(m, EV_QOS);
	} else if (off == LGA_PCIE_CTL_CFG1) {
		if ((v & ~was) & LGA_PCIE_LTSSM_ENABLE) {
			ev(m, EV_LTSSM_ON);
			m->started = true;
			m->link_polls = 0;
			if (!m->perst_high || !m->phy_ok || m->now - m->perst_high_at < m->p->perst_delay_us) {
				m->link_early++;
			}
			if (m->p->enable_pad != LGA_PCIE_NO_PAD && !m->enable_high) {
				m->link_early++;
			}
		}
		if ((was & ~v) & LGA_PCIE_LTSSM_ENABLE) {
			ev(m, EV_LTSSM_OFF);
			m->started = false;
		}
	}
}

static void
m_phy_ram(void *ctx, uint32_t off, uint16_t v)
{
	struct port *m = ctx;
	if (!alive(m) || (off & 1) || off >= 0xa000 || m->sram_reads <= m->sram_after || (m->top[LGA_PCIE_PHY_CFG1 / 4] & LGA_PCIE_SRAM_EXT_LD_DONE)) {
		m->ram_bad++;                   /* without power, outside the RAM, before the ROM is done with it, or after it was accepted */
		return;
	}
	m->ram_writes++;
	m->ram[off / 2] = v;
}

static const char *
m_power(void *ctx, uint8_t subsystem)
{
	struct port *m = ctx;
	if (m->refuse_power || subsystem != m->p->subsystem) {
		return m->refuse_power ? m->refuse_power : "the wrong subsystem";
	}
	ev(m, EV_POWER);
	m->subsystem = true;
	return NULL;
}

static const char *
m_domain(void *ctx, uint8_t group, uint8_t id, bool on)
{
	struct port *m = ctx;
	if (group != m->p->pd_group || id != m->p->pd_id) {
		return "the wrong domain";
	}
	if (on && m->refuse_domain) {
		return m->refuse_domain;
	}
	if (on && (!m->subsystem || (m->p->aux_clock != LGA_PCIE_NO_CLOCK && !m->aux))) {
		return "the domain before what it needs";
	}
	ev(m, on ? EV_PD_ON : EV_PD_OFF);
	m->domain = on;
	if (!on) {
		memset(m->top, 0, sizeof(m->top));
		m->started = m->phy_ok = false;
	}
	return NULL;
}

static const char *
m_reset(void *ctx, uint8_t lpcm, uint8_t id, bool released)
{
	struct port *m = ctx;
	if (lpcm != m->p->lpcm || id >= 8) {
		return "the wrong reset";
	}
	if (released && (int)id == m->refuse_reset) {
		return "the CPM refused the reset";
	}
	ev(m, (uint8_t)(EV_RST + id * 2 + released));
	if (released && id == m->p->rst_hold_phy) {
		uint32_t cfg = m->top[LGA_PCIE_PHY_CFG1 / 4];
		m->phy_ok = (cfg & LGA_PCIE_SRAM_EXT_LD_DONE) && (cfg & LGA_PCIE_PG_MODE_EN) && m->phy_early == 0;
		if (!m->phy_ok) {
			m->phy_early++;
		}
	}
	m->rst[id] = released;
	return NULL;
}

static const char *
m_aux(void *ctx, uint8_t lpcm, uint8_t id, bool running)
{
	struct port *m = ctx;
	if (lpcm != m->p->lpcm || id != m->p->aux_clock) {
		return "the wrong clock";
	}
	if (running && m->refuse_aux) {
		return m->refuse_aux;
	}
	ev(m, running ? EV_AUX_ON : EV_AUX_OFF);
	m->aux = running;
	return NULL;
}

static const char *
m_pad(void *ctx, uint8_t bank, uint32_t pad, bool high)
{
	struct port *m = ctx;
	if (bank != m->p->bank || !m->subsystem) {
		return "the wrong pin controller, or one without power";
	}
	if (m->refuse_pad && pad == m->refuse_pad_nr && high) {
		return m->refuse_pad;
	}
	if (pad == m->p->perst_pad) {
		ev(m, high ? EV_PERST_HIGH : EV_PERST_LOW);
		m->perst_high = high;
		m->perst_high_at = m->now;
		if (high && m->p->enable_pad != LGA_PCIE_NO_PAD && (!m->enable_high || m->now - m->enable_at < 200000)) {
			m->enable_late++;
		}
	} else if (pad == m->p->enable_pad && pad != LGA_PCIE_NO_PAD) {
		ev(m, high ? EV_EN_HIGH : EV_EN_LOW);
		m->enable_high = high;
		m->enable_at = m->now;
	} else {
		return "a pad that is not the port's";
	}
	return NULL;
}

static void
m_wait(void *ctx, uint32_t us)
{
	((struct port *)ctx)->now += us;
}

static uint32_t
core_rd(void *ctx, enum dwc_space space, uint32_t off)
{
	(void)space;
	return off == DWC_PORT_DEBUG1 ? ((struct port *)ctx)->debug1 : 0;
}

static void
core_wr(void *ctx, enum dwc_space space, uint32_t off, uint32_t v)
{
	(void)ctx; (void)space; (void)off; (void)v;
}

static struct port m;
static struct lga_pcie_hw hw;
static struct dwc_pcie core;

static void
fresh(unsigned port)
{
	memset(&m, 0, sizeof(m));
	m.p = &lga_pcie_ports[port];
	m.refuse_reset = -1;
	m.sram_after = 3;
	m.link_after = 700;
	hw = (struct lga_pcie_hw){ m_rd, m_wr, m_phy_ram, m_power, m_domain, m_reset, m_aux, m_pad, m_wait, &m };
	core = (struct dwc_pcie){ .rd32 = core_rd, .wr32 = core_wr, .ctx = &m };
}

static bool
order(const uint8_t *want, unsigned n)
{
	return m.nev == n && memcmp(m.ev, want, n) == 0;
}

static bool
all_held(void)
{
	return !m.domain && !m.aux && !m.rst[m.p->rst_init] && !m.rst[m.p->rst_power_up] && !m.rst[m.p->rst_perst] && !m.rst[m.p->rst_hold_phy];
}

static void
whole(unsigned port)
{
	const struct lga_pcie_port *p = &lga_pcie_ports[port];
	uint8_t ltssm = 0;
	fresh(port);
	CHECK(lga_pcie_power_on(&hw, p) == NULL && alive(&m) && m.rst[p->rst_perst] && !m.rst[p->rst_hold_phy] && !m.perst_high, "power on: alive, the PHY still held, the endpoint in reset");
	if (port == 0) {
		const uint8_t want[] = { EV_POWER, EV_PERST_LOW, EV_PD_ON, EV_RST + 2 * 2 + 1, EV_RST + 3 * 2 + 1, EV_RST + 0 * 2 + 1 };
		CHECK(order(want, sizeof(want)), "the modem's port: the subsystem, PERST# low, the domain, then init, power_up, perst");
	} else {
		const uint8_t want[] = { EV_POWER, EV_PERST_LOW, EV_AUX_ON, EV_PD_ON, EV_RST + 4 * 2 + 1, EV_RST + 2 * 2 + 1, EV_RST + 0 * 2 + 1 };
		CHECK(order(want, sizeof(want)), "the Wi-Fi port: its auxiliary clock before the domain, and its own reset numbers");
	}
	m.nev = 0;
	CHECK(lga_pcie_phy_start(&hw, p, NULL) == NULL && m.phy_ok && m.phy_early == 0, "the PHY let go with its firmware accepted first");
	{
		const uint8_t want[] = { EV_EXT_LD, EV_PG_MODE, EV_RST + 1 * 2 + 1, EV_QOS };
		CHECK(order(want, sizeof(want)) && m.top[LGA_PCIE_AXI_QOS / 4] == 0x09, "accepted, power-gating mode, the PHY's reset, then channel 1 both ways");
	}
	m.nev = 0;
	uint64_t before = m.now;
	CHECK(lga_pcie_link_start(&hw, p) == NULL && m.started && m.link_early == 0 && m.enable_late == 0 && m.now - before >= p->perst_delay_us,
	    "the link started only after PERST# was high for the port's time");
	CHECK(!lga_pcie_link_up(&hw, &core), "not up at once");
	CHECK(lga_pcie_link_wait(&hw, p, &core, &ltssm) == NULL && m.link_polls > m.link_after && lga_pcie_link_up(&hw, &core), "up after seven hundred polls, not while it still trained");
	CHECK(m.unpowered == 0, "no register touched without power");
	m.nev = 0;
	lga_pcie_link_stop(&hw, p);
	CHECK(!m.started && !m.perst_high && !m.enable_high, "stopped: PERST# low, the endpoint's power off");
	lga_pcie_power_off(&hw, p);
	CHECK(all_held() && m.subsystem && m.unpowered == 0, "off: every reset held, the domain off, the subsystem left on");
	CHECK(m.ev[m.nev - (port ? 2 : 1)] == EV_PD_OFF && m.ev[m.nev - (port ? 3 : 2)] == EV_RST + p->rst_init * 2, "the resets before the domain, init last");
}

static void
refusals(void)
{
	const struct lga_pcie_port *p = &lga_pcie_ports[1];
	uint8_t ltssm = 0;
	fresh(1);
	m.refuse_power = "no";
	CHECK(is(lga_pcie_power_on(&hw, p), "no") && m.nev == 0, "the subsystem refused: nothing else asked");
	fresh(1);
	m.refuse_aux = "EL3 refused the clock";
	CHECK(is(lga_pcie_power_on(&hw, p), "EL3 refused the clock") && all_held(), "the clock refused: no domain, no reset");
	fresh(1);
	m.refuse_domain = "the CPM refused";
	CHECK(is(lga_pcie_power_on(&hw, p), "the CPM refused") && all_held(), "the domain refused: the clock off again");
	fresh(1);
	m.refuse_reset = p->rst_perst;
	CHECK(is(lga_pcie_power_on(&hw, p), "the CPM refused the reset") && all_held() && m.unpowered == 0, "the third reset refused: the two before held again, the domain off");
	fresh(1);
	m.refuse_pad = "the pad";
	m.refuse_pad_nr = p->perst_pad;
	CHECK(lga_pcie_power_on(&hw, p) == NULL && lga_pcie_phy_start(&hw, p, NULL) == NULL, "(up to the PHY)");
	CHECK(is(lga_pcie_link_start(&hw, p), "the pad") && !m.started && !m.enable_high && !m.perst_high, "PERST# refused: no link started, the endpoint's power off again");
	fresh(1);
	m.refuse_pad = "the pad";
	m.refuse_pad_nr = p->enable_pad;
	CHECK(lga_pcie_power_on(&hw, p) == NULL && lga_pcie_phy_start(&hw, p, NULL) == NULL, "(up to the PHY)");
	CHECK(is(lga_pcie_link_start(&hw, p), "the pad") && !m.started && !m.perst_high, "the endpoint's power refused: PERST# stays low");

	fresh(0);
	m.sram_after = ~0u;
	CHECK(lga_pcie_power_on(&hw, &lga_pcie_ports[0]) == NULL, "(power)");
	m.nev = 0;
	CHECK(is(lga_pcie_phy_start(&hw, &lga_pcie_ports[0], NULL), "the PHY never said its firmware was in its RAM") && m.nev == 0 && m.now == LGA_PCIE_SRAM_POLLS * LGA_PCIE_SRAM_POLL_US,
	    "a PHY whose ROM never finishes: nothing written, a millisecond waited");
	fresh(0);
	m.sram_after = LGA_PCIE_SRAM_POLLS;
	CHECK(lga_pcie_power_on(&hw, &lga_pcie_ports[0]) == NULL && lga_pcie_phy_start(&hw, &lga_pcie_ports[0], NULL) == NULL, "a PHY ready at the last poll");
	fresh(0);
	m.refuse_reset = lga_pcie_ports[0].rst_hold_phy;
	CHECK(lga_pcie_power_on(&hw, &lga_pcie_ports[0]) == NULL && is(lga_pcie_phy_start(&hw, &lga_pcie_ports[0], NULL), "the CPM refused the reset") && m.top[LGA_PCIE_AXI_QOS / 4] == 0,
	    "the PHY's reset refused: said, and no further");

	fresh(0);
	m.link_after = ~0u;
	CHECK(lga_pcie_power_on(&hw, &lga_pcie_ports[0]) == NULL && lga_pcie_phy_start(&hw, &lga_pcie_ports[0], NULL) == NULL && lga_pcie_link_start(&hw, &lga_pcie_ports[0]) == NULL, "(a link started)");
	uint64_t before = m.now;
	CHECK(is(lga_pcie_link_wait(&hw, &lga_pcie_ports[0], &core, &ltssm), "the link never came up") && ltssm == 0x11 && !m.started && !m.perst_high,
	    "a link that never trains: said with where it stuck, stopped, PERST# low");
	CHECK(m.now - before >= 48000 && m.now - before < 50000, "after Android's 48 ms");
	fresh(0);
	m.link_after = LGA_PCIE_LINK_POLLS;
	CHECK(lga_pcie_power_on(&hw, &lga_pcie_ports[0]) == NULL && lga_pcie_phy_start(&hw, &lga_pcie_ports[0], NULL) == NULL && lga_pcie_link_start(&hw, &lga_pcie_ports[0]) == NULL &&
	    lga_pcie_link_wait(&hw, &lga_pcie_ports[0], &core, &ltssm) == NULL, "a link up at the last poll");
}

/* the phone's corrections: a made-up file of the shape the real one has */
static void
corrections(void)
{
	static uint8_t file[122880 + 6];
	const struct lga_pcie_port *p = &lga_pcie_ports[1];
	for (unsigned i = 0; i < 20480; i++) {
		uint8_t *r = file + 6 * i;
		r[0] = (uint8_t)(2 * i);
		r[1] = (uint8_t)(2 * i >> 8);
		r[4] = (uint8_t)(i * 7 + 3);
		r[5] = (uint8_t)(i >> 5);
	}
	CHECK(lga_pcie_phy_table_ok(file, 122880), "a whole table");
	CHECK(!lga_pcie_phy_table_ok(NULL, 122880) && !lga_pcie_phy_table_ok(file, 122874) && !lga_pcie_phy_table_ok(file, 122886) && !lga_pcie_phy_table_ok(file, 0), "none, a short one, a long one, an empty one");
	file[6 * 20479 + 1] ^= 0x80;
	CHECK(!lga_pcie_phy_table_ok(file, 122880), "the last row for another offset");
	file[6 * 20479 + 1] ^= 0x80;
	file[6 * 9 + 2] = 1;
	CHECK(!lga_pcie_phy_table_ok(file, 122880), "a row past the RAM's end");
	file[6 * 9 + 2] = 0;

	fresh(1);
	CHECK(lga_pcie_power_on(&hw, p) == NULL && lga_pcie_phy_start(&hw, p, file) == NULL && m.phy_ok && m.ram_bad == 0 && m.ram_writes == 20480,
	    "every half-word written once, after the ROM's copy and before it is accepted");
	CHECK(m.ram[0] == 0x0003 && m.ram[1] == 0x000a && m.ram[300] == 0x0937 && m.ram[20479] == 0x7ffc, "each value in its place, low byte first");
	fresh(1);
	CHECK(lga_pcie_power_on(&hw, p) == NULL && lga_pcie_phy_start(&hw, p, NULL) == NULL && m.phy_ok && m.ram_writes == 0, "without a table the RAM is left as the ROM made it");
	fresh(1);
	m.sram_after = ~0u;
	CHECK(lga_pcie_power_on(&hw, p) == NULL && lga_pcie_phy_start(&hw, p, file) != NULL && m.ram_writes == 0 && m.ram_bad == 0, "a ROM that never finishes: no table written");
}

static void
facts(void)
{
	const struct lga_pcie_port *a = &lga_pcie_ports[0], *b = &lga_pcie_ports[1];
	CHECK(a->top_pa - a->sii_pa == 0x20000 && b->top_pa - b->sii_pa == 0x20000 && a->cfg_pa + 0x200000 == a->mem_pa && b->cfg_pa + 0x200000 == b->mem_pa,
	    "both ports laid out alike");
	CHECK(a->mem_pa + LGA_PCIE_MEM_SIZE == b->cfg_pa, "the modem's window ends where Wi-Fi's begins");
	CHECK(a->subsystem == 23 && b->subsystem == 24 && a->pd_group == 2 && b->pd_group == 1 && a->lpcm == 5 && b->lpcm == 6, "each in its own subsystem, by the CPM's three numberings");
	CHECK(a->enable_pad == LGA_PCIE_NO_PAD && a->aux_clock == LGA_PCIE_NO_CLOCK && b->enable_pad == 0x0d && b->aux_clock == 0x10, "only Wi-Fi has a power pad and an auxiliary clock");
	struct dwc_pcie c = { .rd32 = core_rd, .wr32 = core_wr, .cfg_base = b->cfg_pa, .cfg_size = LGA_PCIE_CFG_SIZE, .mem_base = b->mem_pa, .mem_size = LGA_PCIE_MEM_SIZE,
		              .lanes = b->lanes, .max_speed = b->max_speed };
	CHECK(dwc_params_ok(&c) && b->max_speed == 2 && a->max_speed == 4, "numbers the shared core takes");
	CHECK(a->rx_data_credits == 0x51 && b->rx_data_credits == 0x49, "frankel's Wi-Fi port has fewer receive credits");
	CHECK(b->enable_delay_us == 200000 && b->perst_delay_us == 18000 && a->perst_delay_us == 20000, "the waits Android gives each endpoint");
	CHECK(a->phy_pa == 0x0c550000 && b->phy_pa == 0x3c550000, "each PHY's program RAM");
	CHECK(lga_pcie_speed(a, 0) == 4 && lga_pcie_speed(a, 1) == 1 && lga_pcie_speed(a, 4) == 4 && lga_pcie_speed(b, 4) == 2 && lga_pcie_speed(b, 0) == 2,
	    "the generation asked for, never above the port's");
}

int
main(void)
{
	pads();
	pad_irqs();
	second_pages();
	facts();
	corrections();
	whole(0);
	whole(1);
	refusals();
	printf("lga-pcie-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
