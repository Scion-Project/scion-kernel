// SPDX-License-Identifier: MIT-0
/*
 * Synopsys's DesignWare serial port, as far as its driver has to do with it (tools/dw_uart_test.c, tools/lga_bt_test.c): two
 * FIFOs, a divisor behind DLAB, line settings not taken while it is busy, RTS and CTS, a loop inside. Time is what the driver
 * waits; a byte takes as long as the divisor says. What goes out is kept in `wire` and given to `goes`, if a test has set it.
 * Written from the block's public documentation; no block was measured.
 */
#ifndef DW_UART_MODEL_H
#define DW_UART_MODEL_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

struct model {
	bool there, has_afce, no_cpr, stuck, deaf;
	uint32_t depth, dlf_mask;
	uint32_t clock_hz;
	/* registers */
	uint32_t ier, lcr, mcr, scratch, dll, dlh, dlf, sticky;
	uint8_t tx[256], rx[256];
	uint32_t tx_n, rx_n;
	double shifting;                        /* us until the byte at the head has gone */
	bool cts;
	/* what it saw */
	uint8_t wire[4096];
	uint32_t wire_n;
	void (*goes)(uint8_t b);
	unsigned lost, tx_over, busy_writes, waits;
};

static struct model M;

static double
rate(void)
{
	double div = (double)(M.dlh << 8 | M.dll) + (M.dlf_mask ? (double)M.dlf / (M.dlf_mask + 1) : 0);
	return div > 0 ? (double)M.clock_hz / 16 / div : 0;
}

static void
arrives(uint8_t b)
{
	if (M.rx_n >= M.depth) {
		M.lost++;
		M.sticky |= 2;
		return;
	}
	M.rx[M.rx_n++] = b;
}

static bool busy(void) { return M.stuck || M.tx_n != 0 || M.rx_n != 0; }

static void
passes(double us)
{
	while (M.tx_n != 0 && rate() > 0 && !((M.mcr & 0x20) && !(M.mcr & 0x10) && !M.cts)) {
		if (M.shifting > us) {
			M.shifting -= us;
			return;
		}
		us -= M.shifting;
		if (M.mcr & 0x10) {
			if (!M.deaf) {
				arrives(M.tx[0]);
			}
		} else {
			M.wire[M.wire_n++ % sizeof(M.wire)] = M.tx[0];
			if (M.goes != NULL) {
				M.goes(M.tx[0]);
			}
		}
		memmove(M.tx, M.tx + 1, --M.tx_n);
		M.shifting = 1e7 / rate();
	}
}

static uint32_t
m_rd(void *ctx, uint32_t off)
{
	uint32_t v;
	(void)ctx;
	if (!M.there) {
		return ~0u;
	}
	switch (off) {
	case 0x00:
		if (M.lcr & 0x80) {
			return M.dll;
		}
		v = M.rx[0];
		if (M.rx_n != 0) {
			memmove(M.rx, M.rx + 1, --M.rx_n);
		}
		return v;
	case 0x04: return M.lcr & 0x80 ? M.dlh : M.ier;
	case 0x0c: return M.lcr;
	case 0x10: return M.mcr;
	case 0x14:
		v = (M.rx_n != 0) | M.sticky | (M.tx_n == 0 ? 0x60 : 0);
		M.sticky = 0;
		return v;
	case 0x18: return M.cts ? 0x10 : 0;
	case 0x1c: return M.scratch;
	case 0xc0: return M.dlf;
	case 0xf4: return M.no_cpr ? 0 : (M.depth / 16) << 16 | (M.has_afce ? 0x10 : 0);
	default: CHECK(false, "a register it has no business with is read"); return 0;
	}
}

static void
m_wr(void *ctx, uint32_t off, uint32_t v)
{
	(void)ctx;
	switch (off) {
	case 0x00:
		if (M.lcr & 0x80) {
			M.dll = v & 0xff;
		} else if (M.tx_n >= M.depth) {
			M.tx_over++;
		} else {
			if (M.tx_n == 0) {
				M.shifting = rate() > 0 ? 1e7 / rate() : 1e9;
			}
			M.tx[M.tx_n++] = (uint8_t)v;
		}
		return;
	case 0x04:
		if (M.lcr & 0x80) {
			M.dlh = v & 0xff;
		} else {
			M.ier = v & 0xff;
		}
		return;
	case 0x08:
		CHECK(v & 1, "the FIFOs are never switched off");
		CHECK(v >> 6 == 2, "RTS at half a FIFO");
		if (v & 2) { M.rx_n = 0; }
		if (v & 4) { M.tx_n = 0; }
		return;
	case 0x0c:
		if (busy()) {
			M.busy_writes++;
			return;
		}
		M.lcr = v & 0xff;
		return;
	case 0x10: M.mcr = v & (M.has_afce ? 0x7f : 0x5f); return;
	case 0x1c: M.scratch = v & 0xff; return;
	case 0xc0: M.dlf = v & M.dlf_mask; return;
	default: CHECK(false, "a register it has no business with is written"); return;
	}
}

#endif /* DW_UART_MODEL_H */
