// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/spi/hakios.dw_ssi.h on a computer (tools/dw-ssi-test.sh, under the sanitizers): a model of the
 * DesignWare SPI master with FIFOs of a given depth that shifts a few frames, or none, every time a register is
 * touched, in front of a device that answers each byte with the byte before it plus one. The model counts what a
 * real bus would not forgive: a frame shifted with no device selected, a received frame lost, a register written
 * while the block was enabled that only takes a write when disabled.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.dw_ssi.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

struct model {
	uint32_t depth;                 /* 0: nothing there (every register reads as zero) */
	uint32_t ctrlr0, baudr, ser, imr, txftlr;
	bool enabled, selected, busy;
	uint8_t txq[DW_SSI_FIFO_MAX], rxq[DW_SSI_FIFO_MAX];
	uint32_t ntx, nrx;
	uint8_t prev;                   /* the device: answers a byte with the byte before it, plus one */
	uint32_t seed;
	unsigned pace;                  /* frames shifted per access: 0 to pace, by chance; 0: never shifts */
	bool stuck_busy;
	/* seen */
	uint8_t wire[4096];
	uint32_t nwire;
	unsigned unselected, lost, late_config, selects, deselects;
	uint64_t waited;
	bool rxo;
};

static uint32_t
rnd(struct model *m)
{
	m->seed = m->seed * 1664525u + 1013904223u;
	return m->seed >> 8;
}

static void
shift(struct model *m)
{
	unsigned k = m->pace ? rnd(m) % (m->pace + 1) : 0;
	while (k-- && m->enabled && m->ser && m->ntx) {
		uint8_t out = m->txq[0];
		memmove(m->txq, m->txq + 1, --m->ntx);
		if (!m->selected) {
			m->unselected++;
		}
		if (m->nwire < sizeof(m->wire)) {
			m->wire[m->nwire++] = out;
		}
		uint8_t in = (m->ctrlr0 & DW_SSI_SRL) ? out : (uint8_t)(m->prev + 1);
		m->prev = out;
		if (m->nrx == m->depth) {
			m->lost++;
			m->rxo = true;
		} else {
			m->rxq[m->nrx++] = in;
		}
	}
	m->busy = m->stuck_busy || (m->enabled && m->ntx != 0);
}

static uint32_t
m_rd(void *ctx, uint32_t off)
{
	struct model *m = ctx;
	if (m->depth == 0) {
		return 0;
	}
	shift(m);
	switch (off) {
	case DW_SSI_TXFTLR: return m->txftlr;
	case DW_SSI_RXFLR: return m->nrx;
	case DW_SSI_SR: return m->busy ? DW_SSI_SR_BUSY : 0;
	case DW_SSI_RISR: return m->rxo ? DW_SSI_RISR_RXO : 0;
	case DW_SSI_ICR: m->rxo = false; return 0;
	case DW_SSI_DR:
		if (m->nrx) {
			uint8_t b = m->rxq[0];
			memmove(m->rxq, m->rxq + 1, --m->nrx);
			return b;
		}
		return 0;
	}
	return 0;
}

static void
m_wr(void *ctx, uint32_t off, uint32_t v)
{
	struct model *m = ctx;
	if (m->depth == 0) {
		return;
	}
	shift(m);
	switch (off) {
	case DW_SSI_SSIENR:
		m->enabled = v & 1;
		if (!m->enabled) {
			m->ntx = m->nrx = 0;            /* disabling empties both FIFOs */
		}
		break;
	case DW_SSI_CTRLR0: if (m->enabled) { m->late_config++; } else { m->ctrlr0 = v; } break;
	case DW_SSI_BAUDR: if (m->enabled) { m->late_config++; } else { m->baudr = v; } break;
	case DW_SSI_SER: m->ser = v; break;
	case DW_SSI_IMR: m->imr = v; break;
	case DW_SSI_TXFTLR: m->txftlr = v < m->depth ? v : 0; break;
	case DW_SSI_DR:
		if (m->enabled && m->ntx < m->depth) {
			m->txq[m->ntx++] = (uint8_t)v;
		}
		break;
	}
}

static void
m_cs(void *ctx, bool selected)
{
	struct model *m = ctx;
	m->selected = selected;
	if (selected) {
		m->selects++;
	} else {
		m->deselects++;
	}
}

static void
m_wait(void *ctx, uint32_t us)
{
	((struct model *)ctx)->waited += us;
}

static struct model m;
static struct dw_ssi s;

static void
fresh(uint32_t depth, unsigned pace)
{
	memset(&m, 0, sizeof(m));
	m.depth = depth;
	m.pace = pace;
	m.seed = depth * 77 + pace;
	m.imr = 0x3f;
	s = (struct dw_ssi){ m_rd, m_wr, m_cs, m_wait, &m, 200000000u, 0, 10 };
	s.fifo = dw_ssi_fifo(&s);
}

static void
dividers(void)
{
	CHECK(dw_ssi_divider(200000000u, 10000000u) == 20 && dw_ssi_divider(200000000u, 200000000u) == 2 && dw_ssi_divider(200000000u, 400000000u) == 2, "the divider: exact, the fastest, never below two");
	CHECK(dw_ssi_divider(200000000u, 30000000u) == 8, "never faster than asked: 200 MHz for 30 MHz is 25 MHz, not 33");
	CHECK(dw_ssi_divider(200000000u, 66666667u) == 4, "an odd quotient is made even upwards");
	CHECK(dw_ssi_divider(200000000u, 3052u) == 0xfffc && dw_ssi_divider(200000000u, 3051u) == 0, "the slowest the register holds, and slower refused");
	CHECK(dw_ssi_divider(200000000u, 0) == 0 && dw_ssi_divider(0, 1000) == 0, "no clock, no divider");
}

static void
transfers(void)
{
	const struct dw_ssi_mode mode0 = { 10000000u, false, false, false }, mode3 = { 25000000u, true, true, false }, loop = { 1000000u, false, false, true };
	uint8_t tx[1000], rx[1000];
	for (unsigned i = 0; i < sizeof(tx); i++) {
		tx[i] = (uint8_t)(i * 7 + 3);
	}
	const uint32_t depths[] = { 2, 8, 16, 32, 64 };
	for (unsigned d = 0; d < sizeof(depths) / sizeof(depths[0]); d++) {
		for (unsigned pace = 1; pace <= 5; pace += 2) {
			fresh(depths[d], pace);
			CHECK(s.fifo == depths[d] && !m.enabled, "the FIFO's depth found, the block left disabled");
			memset(rx, 0xee, sizeof(rx));
			CHECK(dw_ssi_transfer(&s, &mode0, tx, rx, sizeof(tx)) == NULL, "a thousand bytes");
			bool same = m.nwire == sizeof(tx) && memcmp(m.wire, tx, sizeof(tx)) == 0 && rx[0] == 1;
			for (unsigned i = 1; same && i < sizeof(tx); i++) {
				same = rx[i] == (uint8_t)(tx[i - 1] + 1);
			}
			CHECK(same, "every byte on the wire in order, and each answer in its place");
			CHECK(m.lost == 0 && m.unselected == 0 && m.late_config == 0, "no byte lost, none shifted unselected, nothing configured while enabled");
			CHECK(m.selects == 1 && m.deselects == 1 && !m.selected && !m.enabled && m.ser == 0, "one select for the whole message; released and disabled after");
			CHECK(m.imr == 0, "no interrupt left unmasked");
		}
	}
	fresh(16, 3);
	CHECK(dw_ssi_transfer(&s, &mode0, tx, rx, 3) == NULL && (m.ctrlr0 & (DW_SSI_SCPOL | DW_SSI_SCPH | DW_SSI_SRL | DW_SSI_TMOD_MASK | DW_SSI_FRF_MASK)) == 0 &&
	    (m.ctrlr0 & DW_SSI_DFS32_MASK) == (7u << 16) && m.baudr == 20, "mode 0: 8-bit frames, both ways, 10 MHz of 200");
	CHECK(dw_ssi_transfer(&s, &mode3, tx, rx, 3) == NULL && (m.ctrlr0 & DW_SSI_SCPOL) && (m.ctrlr0 & DW_SSI_SCPH) && m.baudr == 8, "mode 3 at 25 MHz");
	const struct dw_ssi_mode mode1 = { 10000000u, false, true, false }, mode2 = { 10000000u, true, false, false };
	CHECK(dw_ssi_transfer(&s, &mode1, tx, rx, 3) == NULL && !(m.ctrlr0 & DW_SSI_SCPOL) && (m.ctrlr0 & DW_SSI_SCPH), "mode 1: the phase alone");
	CHECK(dw_ssi_transfer(&s, &mode2, tx, rx, 3) == NULL && (m.ctrlr0 & DW_SSI_SCPOL) && !(m.ctrlr0 & DW_SSI_SCPH), "mode 2: the polarity alone");
	m.prev = 0;
	CHECK(dw_ssi_transfer(&s, &loop, tx, rx, 100) == NULL && (m.ctrlr0 & DW_SSI_SRL) && memcmp(tx, rx, 100) == 0, "loopback: what went out came in");
	fresh(16, 3);
	m.nwire = 0;
	CHECK(dw_ssi_transfer(&s, &mode0, NULL, rx, 5) == NULL && m.nwire == 5 && m.wire[0] == 0 && m.wire[4] == 0 && rx[1] == 1, "nothing to send: zeroes go out");
	CHECK(dw_ssi_transfer(&s, &mode0, tx, NULL, 50) == NULL && m.lost == 0, "nothing wanted back: read and dropped, none lost");
	CHECK(dw_ssi_transfer(&s, &mode0, tx, rx, 0) == NULL && m.selects == 3, "a message of no bytes: selected and released");

	fresh(16, 3);
	m.enabled = true;               /* as a boot loader may leave it */
	CHECK(dw_ssi_transfer(&s, &mode3, tx, rx, 9) == NULL && m.late_config == 0 && m.baudr == 8, "a block found enabled is disabled before it is configured");

	/* what goes wrong */
	fresh(16, 0);
	CHECK(is(dw_ssi_transfer(&s, &mode0, tx, rx, 40), "the SPI block stopped shifting") && !m.selected && !m.enabled && m.waited >= DW_SSI_IDLE_POLLS * 10u && m.waited <= (DW_SSI_IDLE_POLLS + 2) * 10u,
	    "a block that never shifts: said after the wait, released and disabled");
	fresh(16, 3);
	m.stuck_busy = true;
	CHECK(is(dw_ssi_transfer(&s, &mode0, tx, rx, 4), "the SPI block stayed busy") && !m.selected && !m.enabled, "a block that stays busy");
	fresh(0, 3);
	CHECK(s.fifo == 0 && is(dw_ssi_transfer(&s, &mode0, tx, rx, 4), "the SPI block's FIFO or clock is not known") && m.selects == 0, "nothing there: no depth, no transfer, no select");
	fresh(16, 3);
	const struct dw_ssi_mode slow = { 100u, false, false, false };
	CHECK(is(dw_ssi_transfer(&s, &slow, tx, rx, 4), "the SPI block's FIFO or clock is not known") && m.selects == 0, "a speed the divider cannot give");
	fresh(16, 3);
	s.fifo = 32;                    /* a depth believed larger than it is: frames get lost, and it is said */
	const char *why = dw_ssi_transfer(&s, &mode0, tx, rx, 1000);
	CHECK(is(why, "the SPI block lost a received byte") && m.lost != 0 && !m.selected && !m.enabled, "a lost byte fails the message, at once and by name");
}

int
main(void)
{
	dividers();
	transfers();
	printf("dw-ssi-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
