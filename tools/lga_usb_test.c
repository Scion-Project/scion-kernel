/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/lga_usb_test.c: the Tensor G5's USB port from switched off to a running USB 2.0 PHY and back (drivers/usb/
 * hakios.lga_usb_seq.h, the numbers of hakios.lga_usb_port.h) against a model of the port that counts what a real one
 * would not forgive: a register read or written before its power, clock or reset; the PHY's settings changed while it
 * runs; the outer power domain on after the inner one; and anything written that is not this driver's (host mode, the
 * wake-up interrupts, SuperSpeed's clock and reset). The CPM can be made to refuse any one of its requests. The CPM's
 * numbers are written out here again from the stock device tree, so a wrong one in the table fails.
 * Built and run by tools/lga-usb-test.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.lga_usb_seq.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "lga_usb_test: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

/* the port's block 5 as the stock device tree numbers it */
enum { CLK_NON_STICKY = 0x07, CLK_STICKY = 0x08, CLK_PHY_APB = 0x0e, CLK_PHY2 = 0x11, CLK_PHY3 = 0x12 };
enum { RST_TOP_CSR = 0x06, RST_PHY_APB = 0x09, RST_NON_STICKY = 0x0a, RST_STICKY = 0x0b, RST_BUS = 0x0c, RST_PHY2 = 0x0d, RST_PHY3 = 0x0e };

struct model {
	uint32_t cfg[LGA_USB_CFG_SIZE / 4], dp[LGA_USB_DP_SIZE / 4];
	bool power, top, core, clk[32], out[32];
	int asked, refuse_at;           /* the n-th request to the CPM is refused, from 1; 0: none */
	int writes, early, unsafe, foreign;
};

static bool
port_up(const struct model *m)
{
	return m->clk[CLK_NON_STICKY] && m->clk[CLK_STICKY] && m->clk[CLK_PHY_APB] && m->out[RST_NON_STICKY] && m->out[RST_STICKY] &&
	       m->out[RST_BUS] && m->out[RST_PHY_APB];
}

static bool
reachable(const struct model *m, enum lga_usb_space space, uint32_t off)
{
	if (!m->power || !m->top || !m->core || !m->out[RST_TOP_CSR]) {
		return false;
	}
	/* the choice of USB 2.0 alone is made before the controller's clocks; the rest needs the PHYs' bus */
	return (space == LGA_USB_CFG && off == LGA_USB_TOP_CTRL) || (m->clk[CLK_PHY_APB] && m->out[RST_PHY_APB]);
}

static uint32_t *
at(struct model *m, enum lga_usb_space space, uint32_t off)
{
	CHECK(off % 4 == 0 && off < (space == LGA_USB_DP ? LGA_USB_DP_SIZE : LGA_USB_CFG_SIZE));
	return space == LGA_USB_DP ? &m->dp[off / 4] : &m->cfg[off / 4];
}

static uint32_t
rd(void *ctx, enum lga_usb_space space, uint32_t off)
{
	struct model *m = ctx;

	m->early += !reachable(m, space, off);
	return *at(m, space, off);
}

static void
wr(void *ctx, enum lga_usb_space space, uint32_t off, uint32_t v)
{
	struct model *m = ctx;
	uint32_t *r = at(m, space, off), changed = *r ^ v, may;

	m->writes++;
	m->early += !reachable(m, space, off);
	if (space == LGA_USB_DP) {
		may = off == 0x28 ? 1u << 17 : 0;
	} else {
		may = off == 0x14 ? 0xfffu << 8 : off == 0x1c ? 1u << 12 | 7u << 13 | 1u << 19 : off == 0x2c ? 1u << 5 : 0;
	}
	m->foreign += may == 0 || (changed & ~may) != 0;
	if (space == LGA_USB_CFG && off == 0x2c) {
		m->unsafe += changed != 0 && port_up(m);        /* the controller's clock source changed under it */
	} else if (space == LGA_USB_CFG && off == 0x1c && (changed & 1u << 12)) {
		/* enabled only once clocked and out of reset, and in no write that changes something else as well */
		m->unsafe += (v & 1u << 12) && (!m->clk[CLK_PHY2] || !m->out[RST_PHY2] || changed != 1u << 12);
	} else if (space == LGA_USB_DP) {
		m->unsafe += (v & 1u << 17) && (!m->clk[CLK_PHY2] || !m->out[RST_PHY2]);        /* VBUS: told to a PHY that is there */
	} else {
		m->unsafe += changed != 0 && (m->out[RST_PHY2] || !m->clk[CLK_PHY2]);   /* a setting of a running PHY, or without its clock */
	}
	*r = v;
}

static const char *
answer(struct model *m)
{
	return ++m->asked == m->refuse_at ? "refused" : NULL;
}

static const char *
power(void *ctx, uint8_t subsystem)
{
	struct model *m = ctx;
	const char *why = answer(m);

	CHECK(subsystem == 23);
	m->power |= why == NULL;
	return why;
}

static const char *
domain(void *ctx, uint8_t group, uint8_t id)
{
	struct model *m = ctx;
	const char *why = answer(m);

	CHECK(group == 2 && (id == 0 || id == 5));
	m->unsafe += !m->power || (id == 5 && !m->top);
	if (why == NULL) {
		*(id == 0 ? &m->top : &m->core) = true;
	}
	return why;
}

static const char *
clock(void *ctx, uint8_t lpcm, uint8_t id, bool running)
{
	struct model *m = ctx;
	const char *why = answer(m);

	CHECK(lpcm == 5);
	m->foreign += id != CLK_NON_STICKY && id != CLK_STICKY && id != CLK_PHY_APB && id != CLK_PHY2;
	m->unsafe += !m->core;
	if (running && id != CLK_PHY2) {
		m->unsafe += !(m->cfg[LGA_USB_TOP_CTRL / 4] & 1u << 5);         /* started waiting for SuperSpeed's clock */
	}
	if (!running) {
		/* a clock taken from a block that is out of reset, or from a PHY still enabled */
		m->unsafe += id == CLK_PHY2 ? m->out[RST_PHY2] || (m->cfg[LGA_USB_CFG21 / 4] & 1u << 12) :
		             m->out[RST_NON_STICKY] || m->out[RST_STICKY] || m->out[RST_BUS];
	}
	if (why == NULL) {
		m->clk[id & 31] = running;
	}
	return why;
}

static const char *
reset(void *ctx, uint8_t lpcm, uint8_t id, bool released)
{
	struct model *m = ctx;
	const char *why = answer(m);

	CHECK(lpcm == 5);
	m->foreign += id != RST_TOP_CSR && id != RST_NON_STICKY && id != RST_STICKY && id != RST_BUS && id != RST_PHY_APB && id != RST_PHY2;
	m->unsafe += !m->core;
	if (released && id == RST_PHY2) {
		m->unsafe += !m->clk[CLK_PHY2];
	} else if (released && id != RST_TOP_CSR) {
		m->unsafe += !m->clk[CLK_NON_STICKY] || !m->clk[CLK_STICKY] || !m->clk[CLK_PHY_APB];
		m->unsafe += id == RST_BUS && !m->out[RST_STICKY];              /* the bus last: the core's own state first */
	}
	if (why == NULL) {
		m->out[id & 31] = released;
	}
	return why;
}

static struct lga_usb_hw
on(struct model *m)
{
	return (struct lga_usb_hw){ rd, wr, power, domain, clock, reset, m };
}

/* as a boot loader may leave it: everything off (cold), or its own USB session still up; every register full of bits */
static void
start(struct model *m, bool warm)
{
	memset(m, 0, sizeof(*m));
	for (unsigned i = 0; i < LGA_USB_CFG_SIZE / 4; i++) {
		m->cfg[i] = 0xa5a5a5a5u;
	}
	for (unsigned i = 0; i < LGA_USB_DP_SIZE / 4; i++) {
		m->dp[i] = 0x5a585a5au;
	}
	m->cfg[LGA_USB_CFG21 / 4] = 0xffffffffu & ~(warm ? 0u : 1u << 12);
	m->cfg[LGA_USB_TOP_CTRL / 4] = 0xffffffdfu;
	if (warm) {
		m->power = m->top = m->core = true;
		m->cfg[LGA_USB_TOP_CTRL / 4] = 0xffffffffu;
		for (unsigned i = 0; i < 32; i++) {
			m->clk[i] = m->out[i] = true;
		}
	}
}

static void
clean(const struct model *m)
{
	CHECK(m->early == 0);
	CHECK(m->unsafe == 0);
	CHECK(m->foreign == 0);
}

static void
brought_up(bool warm)
{
	struct model m;
	struct lga_usb_hw hw = on(&m);
	struct lga_usb_state s;

	start(&m, warm);
	CHECK(lga_usb_power_on(&hw, &lga_usb_port) == NULL);
	clean(&m);
	CHECK(port_up(&m) && m.out[RST_TOP_CSR]);
	CHECK(m.cfg[0x2c / 4] == 0xffffffffu);
	for (int again = 0; again < 3; again++) {               /* every restart of the link does it once more */
		CHECK(lga_usb_phy_on(&hw, &lga_usb_port) == NULL);
		clean(&m);
		CHECK(m.clk[CLK_PHY2] && m.out[RST_PHY2] && port_up(&m));
		CHECK(m.cfg[0x1c / 4] == (0xffffffffu & ~(7u << 13 | 1u << 19)));       /* on, its reference the first */
		CHECK(m.cfg[0x14 / 4] == ((0xa5a5a5a5u & ~(0xfffu << 8)) | 368u << 8)); /* the PLL; the tuning as it was */
		CHECK(m.dp[0x28 / 4] == (0x5a585a5au | 1u << 17));
		s = lga_usb_state(&hw);
		CHECK(s.enabled && s.vbus && s.usb2_only && s.fb_div == 368);
	}
	/* the way back to the loader: one register, and the CPM is not asked */
	int asked = m.asked, writes = m.writes;
	lga_usb_phy_stop(&hw);
	clean(&m);
	CHECK(m.asked == asked && m.writes == writes + 1);
	s = lga_usb_state(&hw);
	CHECK(!s.enabled && s.fb_div == 368 && m.writes == writes + 1);
	CHECK(warm == m.clk[CLK_PHY3] && warm == m.out[RST_PHY3]);      /* SuperSpeed's as they were found */
}

/* each request to the CPM refused in turn: said, nothing half done left running, nothing unsafe on the way back */
static void
refused(bool warm)
{
	struct model m;
	struct lga_usb_hw hw = on(&m);
	int power_requests, phy_requests;

	start(&m, warm);
	CHECK(lga_usb_power_on(&hw, &lga_usb_port) == NULL);
	power_requests = m.asked;
	CHECK(lga_usb_phy_on(&hw, &lga_usb_port) == NULL);
	phy_requests = m.asked - power_requests;
	CHECK(power_requests == 4 + 3 + 4 && phy_requests == 3);
	for (int n = 1; n <= power_requests; n++) {
		start(&m, warm);
		m.refuse_at = n;
		CHECK(lga_usb_power_on(&hw, &lga_usb_port) != NULL);
		CHECK(m.early == 0 && m.foreign == 0);
		CHECK(m.writes == (n > 4 ? 1 : 0));
		/* (a port the loader left up is not judged here: which of its clocks ran before is not known) */
		if (!warm) {
			CHECK(m.unsafe == 0);
			CHECK(!m.clk[CLK_NON_STICKY] && !m.clk[CLK_STICKY] && !m.clk[CLK_PHY_APB]);
			CHECK(!m.out[RST_NON_STICKY] && !m.out[RST_STICKY] && !m.out[RST_BUS] && !m.out[RST_PHY_APB]);
		}
	}
	for (int n = 1; n <= phy_requests; n++) {
		start(&m, warm);
		CHECK(lga_usb_power_on(&hw, &lga_usb_port) == NULL);
		m.refuse_at = m.asked + n;
		CHECK(lga_usb_phy_on(&hw, &lga_usb_port) != NULL);
		clean(&m);
		CHECK(!(m.cfg[LGA_USB_CFG21 / 4] & 1u << 12));
		if (n == phy_requests) {
			CHECK(!m.clk[CLK_PHY2] && !m.out[RST_PHY2]);
		}
		m.refuse_at = 0;
		CHECK(lga_usb_phy_on(&hw, &lga_usb_port) == NULL);      /* and the next try is not spoiled by it */
		clean(&m);
	}
}

static void
memory(void)
{
	const uint64_t page = 0x4000, mb = 0x100000;

	CHECK(lga_usb_window_ok(LGA_USB_DMA_PA, LGA_USB_DMA_SIZE, page));
	CHECK(lga_usb_window_ok(0xbe000000ULL, 16 * mb, page));
	CHECK(!lga_usb_window_ok(0xbe000000ULL, 16 * mb + page, page));         /* past the end */
	CHECK(!lga_usb_window_ok(0xbf000000ULL - page, 2 * page, page));
	CHECK(!lga_usb_window_ok(0xbe000000ULL - page, 2 * page, page));        /* before the start */
	CHECK(!lga_usb_window_ok(0xbf000000ULL, page, page));
	CHECK(!lga_usb_window_ok(0xbef00800ULL, page, page) && !lga_usb_window_ok(0xbef00000ULL, 0x800, page));
	CHECK(!lga_usb_window_ok(0xbef00000ULL, 0, page) && !lga_usb_window_ok(0xbef00000ULL, page, 0));
	CHECK(!lga_usb_window_ok(0xbef00000ULL, ~0ULL - page + 1, page));       /* a size that wraps */
	CHECK(LGA_USB_DMA_PA >= 0xbedfd000ULL);         /* above what the boot loader's picture takes of it */

	CHECK(lga_usb_smmu_does(0, 0, 0) == LGA_USB_SMMU_BYPASS);
	CHECK(lga_usb_smmu_does(0xe, 0xe, 0x100000) == LGA_USB_SMMU_REFUSES);
	CHECK(lga_usb_smmu_does(0xe, 0xe, 0xffefffff) == LGA_USB_SMMU_BYPASS);
	CHECK(lga_usb_smmu_does(0xd, 0xd, 0) == LGA_USB_SMMU_TRANSLATES && lga_usb_smmu_does(1, 1, 0x100000) == LGA_USB_SMMU_TRANSLATES);
	CHECK(lga_usb_smmu_does(1, 0, 0) == LGA_USB_SMMU_CHANGING && lga_usb_smmu_does(0, 1, 0x100000) == LGA_USB_SMMU_CHANGING);
}

int
main(void)
{
	brought_up(false);
	brought_up(true);
	refused(false);
	refused(true);
	memory();
	printf("lga_usb_test: ok\n");
	return 0;
}
