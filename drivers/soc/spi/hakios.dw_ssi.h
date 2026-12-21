/*
 * Synopsys's DesignWare SPI master (DW_apb_ssi), polled, in plain C with no kernel headers, so that
 * tools/dw_ssi_test.c runs it against a model of the block on a computer (tools/dw-ssi-test.sh). It keeps no state
 * and says nothing. A SoC's driver (clocks, reset, the device's chip select on a pad) fills in struct dw_ssi and
 * calls:
 *
 *   dw_ssi_fifo()      how many frames the block's FIFOs hold, found by asking; 0 if nothing answers
 *   dw_ssi_transfer()  one message: n bytes out and, at the same time, n bytes in, the chip select held throughout
 *
 * A message is 8-bit frames, most significant bit first. Every byte shifted out shifts one in, so the receive FIFO
 * fills as fast as the transmit FIFO empties: never more frames are on their way than the receive FIFO has room for,
 * and a lost frame, should the block report one anyway, fails the message. No interrupt is used.
 *
 * Sources: hakios.dw_ssi_regs.h. Written for Scion; no driver's code was taken. Not yet run on a phone.
 */
#ifndef _HAKIOS_DW_SSI_H_
#define _HAKIOS_DW_SSI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.dw_ssi_regs.h"

#define DW_SSI_FIFO_MAX         256u
#define DW_SSI_IDLE_POLLS       20000u          /* of poll_us: how long nothing may move before the message fails */

struct dw_ssi {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);
	void (*cs)(void *ctx, bool selected);           /* the device's chip select */
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
	uint32_t clock_hz;                              /* the block's serial clock */
	uint32_t fifo;                                  /* dw_ssi_fifo()'s answer */
	uint32_t poll_us;
};

struct dw_ssi_mode {
	uint32_t hz;                                    /* no faster than this */
	bool cpol, cpha;
	bool loopback;                                  /* the block's output fed to its own input: a self-test */
};

/* the even divider that gives the fastest clock not above hz; 0 if there is none */
static inline uint32_t
dw_ssi_divider(uint32_t clock_hz, uint32_t hz)
{
	if (hz == 0 || clock_hz == 0) {
		return 0;
	}
	uint32_t div = (clock_hz + hz - 1) / hz;
	div = (div + 1) & ~1u;
	if (div < 2) {
		div = 2;
	}
	return div <= 0xfffe ? div : 0;
}

/* The transmit threshold register keeps only as many bits as the FIFO's depth needs. The block is left disabled. */
static inline uint32_t
dw_ssi_fifo(const struct dw_ssi *s)
{
	uint32_t depth;
	s->wr32(s->ctx, DW_SSI_SSIENR, 0);
	for (depth = 1; depth < DW_SSI_FIFO_MAX; depth++) {
		s->wr32(s->ctx, DW_SSI_TXFTLR, depth);
		if (s->rd32(s->ctx, DW_SSI_TXFTLR) != depth) {
			break;
		}
	}
	s->wr32(s->ctx, DW_SSI_TXFTLR, 0);
	return depth == 1 || depth == DW_SSI_FIFO_MAX ? 0 : depth;
}

/*
 * NULL when all n bytes went out and n came in, else why not. tx NULL: zeroes are sent; rx NULL: what comes in is
 * dropped. The block is disabled and the chip select released when it returns, whatever happened.
 */
static inline const char *
dw_ssi_transfer(const struct dw_ssi *s, const struct dw_ssi_mode *m, const uint8_t *tx, uint8_t *rx, size_t n)
{
	uint32_t div = dw_ssi_divider(s->clock_hz, m->hz);
	const char *why = NULL;
	size_t sent = 0, got = 0;
	uint32_t idle = 0;

	if (s->fifo < 2 || s->fifo > DW_SSI_FIFO_MAX || div == 0) {
		return "the SPI block's FIFO or clock is not known";
	}
	s->wr32(s->ctx, DW_SSI_SSIENR, 0);
	s->wr32(s->ctx, DW_SSI_IMR, 0);
	s->wr32(s->ctx, DW_SSI_SER, 0);
	s->wr32(s->ctx, DW_SSI_CTRLR0, DW_SSI_DFS32(8) | (m->cpol ? DW_SSI_SCPOL : 0) | (m->cpha ? DW_SSI_SCPH : 0) |
	    (m->loopback ? DW_SSI_SRL : 0));
	s->wr32(s->ctx, DW_SSI_BAUDR, div);
	s->wr32(s->ctx, DW_SSI_SSIENR, 1);
	(void)s->rd32(s->ctx, DW_SSI_ICR);
	s->cs(s->ctx, true);
	s->wr32(s->ctx, DW_SSI_SER, 1);

	while (got < n) {
		/* in: everything that has arrived */
		uint32_t have = s->rd32(s->ctx, DW_SSI_RXFLR);
		bool moved = have != 0;
		for (; have != 0 && got < n; have--, got++) {
			uint8_t b = (uint8_t)s->rd32(s->ctx, DW_SSI_DR);
			if (rx != NULL) {
				rx[got] = b;
			}
		}
		/*
		 * out: no more on their way than the receive FIFO can hold. What is still in the transmit FIFO is on
		 * its way too, so this also keeps that FIFO from being written when full.
		 */
		uint32_t room = s->fifo - (uint32_t)(sent - got);
		for (; room != 0 && sent < n; room--, sent++) {
			s->wr32(s->ctx, DW_SSI_DR, tx != NULL ? tx[sent] : 0);
			moved = true;
		}
		if (s->rd32(s->ctx, DW_SSI_RISR) & DW_SSI_RISR_RXO) {
			why = "the SPI block lost a received byte";
			break;
		}
		if (moved) {
			idle = 0;
		} else if (++idle > DW_SSI_IDLE_POLLS) {
			why = "the SPI block stopped shifting";
			break;
		} else {
			s->wait_us(s->ctx, s->poll_us);
		}
	}
	for (idle = 0; why == NULL && (s->rd32(s->ctx, DW_SSI_SR) & DW_SSI_SR_BUSY); idle++) {
		if (idle > DW_SSI_IDLE_POLLS) {
			why = "the SPI block stayed busy";
			break;
		}
		s->wait_us(s->ctx, s->poll_us);
	}
	s->wr32(s->ctx, DW_SSI_SER, 0);
	s->cs(s->ctx, false);
	s->wr32(s->ctx, DW_SSI_SSIENR, 0);
	return why;
}

#endif /* _HAKIOS_DW_SSI_H_ */
