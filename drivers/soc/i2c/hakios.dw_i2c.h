/*
 * Synopsys's DesignWare I2C master (DW_apb_i2c), polled, in plain C with no kernel headers, so that
 * tools/dw_i2c_test.c runs it against a model of the block on a computer (tools/dw-i2c-test.sh). It keeps no state
 * and says nothing. A SoC's driver (power, clocks, reset, the two pads) fills in struct dw_i2c and calls:
 *
 *   dw_i2c_probe()      whether the block is there, and its FIFOs' depths
 *   dw_i2c_transfer()   one message to one device: bytes written, then (after a repeated start) bytes read, a stop
 *
 * A message is queued whole before the block is watched: it has to fit the block's FIFOs, which is enough for chips
 * with registers (the address of a register out, a few bytes back). So the transmit FIFO never runs empty in the
 * middle of a message, which some builds of the block answer with a stop of their own. No interrupt is used.
 *
 * The clock: standard mode up to 100 kHz, fast mode up to 400 kHz, never faster than asked. The block makes the
 * clock's high time HCNT + the spike filter's length + 7 of its own clocks and the low time LCNT + 1; the split is
 * 46 % high in standard mode (the bus wants at least 4.0 us high and 4.7 us low) and 40 % in fast mode (0.6 and 1.3).
 *
 * Sources: hakios.dw_i2c_regs.h; the timing rules are the block's documentation and the I2C specification's table
 * of times. Written for Scion; no driver's code was taken. Not yet run on a phone.
 */
#ifndef _HAKIOS_DW_I2C_H_
#define _HAKIOS_DW_I2C_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.dw_i2c_regs.h"

#define DW_I2C_FAST_HZ          400000u
#define DW_I2C_STANDARD_HZ      100000u
#define DW_I2C_HOLD_NS          300u            /* data held after the clock falls: inside the bus's 0 to 900 ns */
#define DW_I2C_IDLE_POLLS       20000u          /* of poll_us: how long a message may take before it fails */

struct dw_i2c {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
	uint32_t clock_hz;                      /* the block's own clock */
	uint32_t tx_fifo, rx_fifo;              /* dw_i2c_probe()'s answers */
	uint32_t poll_us;
};

struct dw_i2c_clock {
	uint32_t hcnt, lcnt, hold;
	bool fast;
};

/* a device's address as this driver sends to it: seven bits, none of the reserved ones at either end */
static inline bool
dw_i2c_address_ok(uint32_t addr)
{
	return addr >= 0x08 && addr <= 0x77;
}

/* The counts for a clock no faster than hz; false if the block's clock cannot make one the registers hold. */
static inline bool
dw_i2c_clock(uint32_t clock_hz, uint32_t hz, uint32_t spike, struct dw_i2c_clock *c)
{
	if (clock_hz == 0 || hz == 0 || hz > DW_I2C_FAST_HZ) {
		return false;
	}
	c->fast = hz > DW_I2C_STANDARD_HZ;
	uint64_t period = ((uint64_t)clock_hz + hz - 1) / hz;           /* in the block's clocks, rounded up */
	uint64_t high = period * (c->fast ? 40 : 46) / 100;             /* rounded down: the low time gets the rest */
	uint64_t low = period - high;
	/* what the block adds by itself, and the least it accepts */
	if (high < (uint64_t)spike + 7 + spike + 5 || low < (uint64_t)spike + 7 + 1) {
		return false;
	}
	c->hcnt = (uint32_t)(high - spike - 7);
	c->lcnt = (uint32_t)(low - 1);
	if (c->hcnt > 0xffff || c->lcnt > 0xffff) {
		return false;
	}
	c->hold = (uint32_t)(((uint64_t)clock_hz * DW_I2C_HOLD_NS + 999999999u) / 1000000000u);
	if (c->hold == 0 || c->hold > 0xffff || c->hold >= c->lcnt) {
		return false;
	}
	return true;
}

/* The block switched off, and seen to be off. */
static inline bool
dw_i2c_off(const struct dw_i2c *s)
{
	s->wr32(s->ctx, DW_I2C_ENABLE, 0);
	for (uint32_t i = 0; i < 1000; i++) {
		if ((s->rd32(s->ctx, DW_I2C_ENABLE_STATUS) & 1u) == 0) {
			return true;
		}
		s->wait_us(s->ctx, s->poll_us);
	}
	return false;
}

/* NULL with the FIFOs' depths filled in, else why this is not the block. Nothing is written. */
static inline const char *
dw_i2c_probe(struct dw_i2c *s)
{
	if (s->rd32(s->ctx, DW_I2C_COMP_TYPE) != DW_I2C_COMP_TYPE_IS) {
		return "the I2C block does not give its type";
	}
	uint32_t param = s->rd32(s->ctx, DW_I2C_COMP_PARAM_1);
	s->rx_fifo = ((param >> 8) & 0xff) + 1;
	s->tx_fifo = ((param >> 16) & 0xff) + 1;
	if (s->rx_fifo < 2 || s->tx_fifo < 2) {
		s->rx_fifo = s->tx_fifo = 0;
		return "the I2C block gives no FIFO depths";
	}
	return NULL;
}

/* why the block gave a message up, from its own word for it */
static inline const char *
dw_i2c_abort(uint32_t source)
{
	if (source & DW_I2C_ABRT_NO_ADDR) {
		return "no device answered at the address";
	}
	if (source & DW_I2C_ABRT_NO_DATA) {
		return "the device refused a byte";
	}
	if (source & DW_I2C_ABRT_LOST) {
		return "the I2C bus was taken by another master";
	}
	return "the I2C block gave the message up";
}

/*
 * NULL when ntx bytes went to the device at addr and nrx came back, else why not. Either count may be 0, not both.
 * The block is off when it returns, whatever happened.
 */
static inline const char *
dw_i2c_transfer(const struct dw_i2c *s, uint32_t hz, uint32_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx,
    size_t nrx)
{
	struct dw_i2c_clock c;
	const char *why = NULL;
	size_t got = 0;
	bool stopped = false;

	if (!dw_i2c_address_ok(addr) || (ntx == 0 && nrx == 0) || (ntx != 0 && tx == NULL) || (nrx != 0 && rx == NULL)) {
		return "not a message this I2C driver sends";
	}
	if (s->tx_fifo < 2 || ntx + nrx > s->tx_fifo || nrx > s->rx_fifo) {
		return "the message does not fit the I2C block's FIFOs";
	}
	if (!dw_i2c_off(s)) {
		return "the I2C block did not switch off";
	}
	if (!dw_i2c_clock(s->clock_hz, hz, s->rd32(s->ctx, DW_I2C_FS_SPKLEN) & 0xff, &c)) {
		return "the I2C block's clock cannot make that speed";
	}
	s->wr32(s->ctx, DW_I2C_INTR_MASK, 0);
	s->wr32(s->ctx, DW_I2C_CON, DW_I2C_CON_MASTER | DW_I2C_CON_NO_SLAVE | DW_I2C_CON_RESTART |
	    (c.fast ? DW_I2C_CON_FAST : DW_I2C_CON_STANDARD));
	s->wr32(s->ctx, c.fast ? DW_I2C_FS_SCL_HCNT : DW_I2C_SS_SCL_HCNT, c.hcnt);
	s->wr32(s->ctx, c.fast ? DW_I2C_FS_SCL_LCNT : DW_I2C_SS_SCL_LCNT, c.lcnt);
	s->wr32(s->ctx, DW_I2C_SDA_HOLD, c.hold);
	s->wr32(s->ctx, DW_I2C_TAR, addr);
	s->wr32(s->ctx, DW_I2C_ENABLE, 1);
	(void)s->rd32(s->ctx, DW_I2C_CLR_INTR);

	/* the whole message, back to back: the last byte carries the stop, the first one read the repeated start */
	for (size_t i = 0; i < ntx; i++) {
		s->wr32(s->ctx, DW_I2C_DATA_CMD, tx[i] | (i + 1 == ntx && nrx == 0 ? DW_I2C_CMD_STOP : 0));
	}
	for (size_t i = 0; i < nrx; i++) {
		s->wr32(s->ctx, DW_I2C_DATA_CMD, DW_I2C_CMD_READ | (i == 0 && ntx != 0 ? DW_I2C_CMD_RESTART : 0) |
		    (i + 1 == nrx ? DW_I2C_CMD_STOP : 0));
	}

	for (uint32_t polls = 0; why == NULL && !(stopped && got == nrx); polls++) {
		uint32_t raw = s->rd32(s->ctx, DW_I2C_RAW_INTR_STAT);
		if (raw & DW_I2C_INTR_TX_ABRT) {
			why = dw_i2c_abort(s->rd32(s->ctx, DW_I2C_TX_ABRT_SOURCE));
			break;
		}
		if (raw & DW_I2C_INTR_RX_OVER) {
			why = "the I2C block lost a received byte";
			break;
		}
		for (uint32_t have = s->rd32(s->ctx, DW_I2C_RXFLR); have != 0 && got < nrx; have--, got++) {
			rx[got] = (uint8_t)s->rd32(s->ctx, DW_I2C_DATA_CMD);
		}
		stopped = stopped || (raw & DW_I2C_INTR_STOP_DET) != 0;
		if (stopped && got == nrx) {
			break;
		}
		if (stopped && s->rd32(s->ctx, DW_I2C_RXFLR) == 0) {
			why = "the I2C message ended with bytes missing";
		} else if (polls > DW_I2C_IDLE_POLLS) {
			why = "the I2C block did not finish the message";
		} else {
			s->wait_us(s->ctx, s->poll_us);
		}
	}
	for (uint32_t polls = 0; why == NULL && (s->rd32(s->ctx, DW_I2C_STATUS) & DW_I2C_STATUS_MASTER); polls++) {
		if (polls > DW_I2C_IDLE_POLLS) {
			why = "the I2C block stayed busy";
			break;
		}
		s->wait_us(s->ctx, s->poll_us);
	}
	(void)s->rd32(s->ctx, DW_I2C_CLR_INTR);
	if (!dw_i2c_off(s) && why == NULL) {
		why = "the I2C block did not switch off";
	}
	return why;
}

#endif /* _HAKIOS_DW_I2C_H_ */
