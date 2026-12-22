/* SPDX-License-Identifier: MIT-0 */
/*
 * Synopsys's DesignWare serial port, polled, in plain C with no kernel headers, so that tools/dw_uart_test.c runs it against a
 * model of the block on a computer (tools/dw-uart-test.sh). It says nothing. A SoC's driver (clocks, reset, pads) fills in
 * struct dw_uart's first half and calls:
 *
 *   dw_uart_probe()     is the block there, how large its FIFOs are and how fine its divisor
 *   dw_uart_setup()     8 bits, no parity, one stop bit at a rate; with flow, RTS and CTS by the block itself
 *   dw_uart_loopback()  bytes through the block's own loop, nothing at the pads
 *   dw_uart_getc()      a byte that has come, or -1; what the line did wrong is counted
 *   dw_uart_write()     bytes out
 *
 * The divisor is a whole part and a fraction (4 Mbaud from 200 MHz is 3 and 2/16). The block takes no new line settings while
 * it is busy, and an unread byte keeps it busy: its FIFOs are emptied until the settings are read back.
 *
 * Sources: hakios.dw_uart_regs.h. Written for Scion; no driver's code was taken. Not yet run on a phone.
 */
#ifndef _HAKIOS_DW_UART_H_
#define _HAKIOS_DW_UART_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.dw_uart_regs.h"

#define DW_UART_FIFO_LEAST      16u             /* a 16550's, when the block does not say */
#define DW_UART_BUSY_POLLS      2000u           /* of DW_UART_POLL_US */
#define DW_UART_POLL_US         5u

struct dw_uart {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
	uint32_t clock_hz;
	/* dw_uart_probe()'s */
	uint32_t fifo;
	uint32_t fraction_bits;
	uint32_t errors;                        /* bytes the line spoiled or the FIFO had no room for, so far */
};

/* the block's divisor for a rate, its fraction in the low fraction_bits; 0 if no rate within 2 % of it can be made */
static inline uint32_t
dw_uart_divisor(uint32_t clock_hz, uint32_t fraction_bits, uint32_t baud)
{
	uint64_t scaled = (uint64_t)clock_hz << fraction_bits, bit = (uint64_t)baud * 16, divisor, made, off;

	if (baud == 0 || fraction_bits > 8) {
		return 0;
	}
	divisor = (scaled + bit / 2) / bit;
	if (divisor >> fraction_bits == 0 || divisor >> fraction_bits > 0xffff) {
		return 0;
	}
	made = scaled / divisor;                /* sixteen times the rate it makes */
	off = made > bit ? made - bit : bit - made;
	return off * 50 <= bit ? (uint32_t)divisor : 0;
}

static inline void
dw_uart_fifo_reset(struct dw_uart *u)
{
	u->wr32(u->ctx, DW_UART_FCR, DW_UART_FCR_ON | DW_UART_FCR_CLEAR | DW_UART_FCR_RX_HALF);
}

/* the line settings written until the block has them: it takes none while it is busy */
static inline bool
dw_uart_line(struct dw_uart *u, uint32_t lcr)
{
	for (uint32_t n = 0; n < DW_UART_BUSY_POLLS; n++) {
		u->wr32(u->ctx, DW_UART_LCR, lcr);
		if ((u->rd32(u->ctx, DW_UART_LCR) & 0xff) == lcr) {
			return true;
		}
		dw_uart_fifo_reset(u);
		(void)u->rd32(u->ctx, DW_UART_DATA);
		u->wait_us(u->ctx, DW_UART_POLL_US);
	}
	return false;
}

static inline const char *
dw_uart_probe(struct dw_uart *u)
{
	uint32_t cpr, fraction;

	u->fifo = u->fraction_bits = u->errors = 0;
	for (uint32_t v = 0x5a; v != 0; v = v == 0x5a ? 0xa5 : 0) {
		u->wr32(u->ctx, DW_UART_SCRATCH, v);
		if (u->rd32(u->ctx, DW_UART_SCRATCH) != v) {
			return "no serial port answers there";
		}
	}
	u->wr32(u->ctx, DW_UART_IER, 0);
	if (!dw_uart_line(u, DW_UART_LCR_8N1)) {
		return "the serial port stays busy";
	}
	/* as many bits of the fraction as stay */
	u->wr32(u->ctx, DW_UART_DLF, ~0u);
	fraction = u->rd32(u->ctx, DW_UART_DLF);
	u->wr32(u->ctx, DW_UART_DLF, 0);
	while (fraction & 1u) {
		u->fraction_bits++;
		fraction >>= 1;
	}
	if (fraction != 0 || u->fraction_bits > 8) {
		return "the serial port's divisor is not one this driver knows";
	}
	cpr = u->rd32(u->ctx, DW_UART_CPR);
	u->fifo = DW_UART_CPR_FIFO(cpr) != 0 ? DW_UART_CPR_FIFO(cpr) : DW_UART_FIFO_LEAST;
	return NULL;
}

/* everything written has left the pad */
static inline bool
dw_uart_sent(struct dw_uart *u, uint32_t timeout_us)
{
	while (!(u->rd32(u->ctx, DW_UART_LSR) & DW_UART_LSR_IDLE)) {
		if (timeout_us < DW_UART_POLL_US) {
			return false;
		}
		timeout_us -= DW_UART_POLL_US;
		u->wait_us(u->ctx, DW_UART_POLL_US);
	}
	return true;
}

/* 8N1 at a rate, the FIFOs on and empty, the other side let send (RTS). flow: RTS and CTS by the block itself */
static inline const char *
dw_uart_setup(struct dw_uart *u, uint32_t baud, bool flow)
{
	uint32_t divisor = dw_uart_divisor(u->clock_hz, u->fraction_bits, baud);
	uint32_t whole = divisor >> u->fraction_bits, mcr = DW_UART_MCR_RTS | (flow ? DW_UART_MCR_AFCE : 0);

	if (u->fifo == 0) {
		return "the serial port was not found";
	}
	if (divisor == 0) {
		return "the serial port's clock cannot make that rate";
	}
	u->wr32(u->ctx, DW_UART_IER, 0);
	if (!dw_uart_line(u, DW_UART_LCR_8N1 | DW_UART_LCR_DLAB)) {
		return "the serial port stays busy";
	}
	u->wr32(u->ctx, DW_UART_DATA, whole & 0xff);
	u->wr32(u->ctx, DW_UART_IER, whole >> 8);
	u->wr32(u->ctx, DW_UART_DLF, divisor & ((1u << u->fraction_bits) - 1));
	if (!dw_uart_line(u, DW_UART_LCR_8N1)) {
		return "the serial port stays on its divisor";
	}
	dw_uart_fifo_reset(u);
	u->wr32(u->ctx, DW_UART_MCR, mcr);
	if ((u->rd32(u->ctx, DW_UART_MCR) & (DW_UART_MCR_RTS | DW_UART_MCR_AFCE | DW_UART_MCR_LOOP)) != mcr) {
		return "the serial port has no flow control of its own";
	}
	return NULL;
}

static inline int
dw_uart_getc(struct dw_uart *u)
{
	uint32_t lsr = u->rd32(u->ctx, DW_UART_LSR);

	if (lsr & DW_UART_LSR_ERRORS) {
		u->errors++;
	}
	return lsr & DW_UART_LSR_DATA ? (int)(u->rd32(u->ctx, DW_UART_DATA) & 0xff) : -1;
}

/* false: nothing went for timeout_us (the other side holds CTS), and what was not sent is dropped */
static inline bool
dw_uart_write(struct dw_uart *u, const uint8_t *b, size_t n, uint32_t timeout_us)
{
	uint32_t waited = 0;

	while (n != 0) {
		uint32_t lsr = u->rd32(u->ctx, DW_UART_LSR);

		if (lsr & DW_UART_LSR_ERRORS) {
			u->errors++;                    /* (this read has cleared them) */
		}
		if (lsr & DW_UART_LSR_ROOM) {
			for (uint32_t room = u->fifo; room != 0 && n != 0; room--, n--) {
				u->wr32(u->ctx, DW_UART_DATA, *b++);
			}
			waited = 0;
			continue;
		}
		if (waited >= timeout_us) {
			return false;
		}
		waited += DW_UART_POLL_US;
		u->wait_us(u->ctx, DW_UART_POLL_US);
	}
	return true;
}

static inline bool
dw_uart_clear_to_send(struct dw_uart *u)
{
	return (u->rd32(u->ctx, DW_UART_MSR) & DW_UART_MSR_CTS) != 0;
}

/* a pattern through the block's own loop, one byte at a time; the pads are idle meanwhile. The settings stay as they were */
static inline const char *
dw_uart_loopback(struct dw_uart *u)
{
	static const uint8_t pattern[] = { 0x55, 0xaa, 0x00, 0xff, 0x01, 0x80, 0x0c, 0x03 };
	uint32_t mcr = u->rd32(u->ctx, DW_UART_MCR), before = u->errors;
	const char *why = NULL;

	u->wr32(u->ctx, DW_UART_MCR, DW_UART_MCR_LOOP | DW_UART_MCR_RTS);
	dw_uart_fifo_reset(u);
	for (size_t i = 0; i < sizeof(pattern) && why == NULL; i++) {
		int c = -1;

		if (!dw_uart_write(u, &pattern[i], 1, 1000) || !dw_uart_sent(u, 10000)) {
			why = "the serial port does not send, even to itself";
			break;
		}
		for (uint32_t n = 0; n < 200 && (c = dw_uart_getc(u)) < 0; n++) {
			u->wait_us(u->ctx, DW_UART_POLL_US);
		}
		if (c != pattern[i] || u->errors != before) {
			why = "the serial port does not hear what it sends itself";
		}
	}
	dw_uart_fifo_reset(u);
	u->wr32(u->ctx, DW_UART_MCR, mcr);
	return why;
}

#endif /* _HAKIOS_DW_UART_H_ */
