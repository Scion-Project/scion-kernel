/* SPDX-License-Identifier: MIT-0 */
/*
 * An I2C master made of two wires this kernel moves itself, for chips whose pads no I2C block of the main CPU's reaches (the
 * Pixel 10's sensors). Plain C with no kernel headers: tools/soft-i2c-test.sh runs it against chips that watch the two wires.
 * The machine's driver fills in struct soft_i2c; both wires are open drain: driven low, or let go and brought up by their pull.
 *
 *   soft_i2c_transfer()   one message to one device: bytes written, then (after a repeated start) bytes read, a stop
 *
 * What it takes care of:
 *   - a chip may hold the clock low while it thinks: each rise of the clock is waited for, a bounded time
 *   - a chip left in the middle of a byte (a restart of the kernel does that) may hold the data wire low. It is clocked until
 *     it lets go, at most nine times, before the first start
 *   - whatever happens, the message ends with a stop and both wires let go
 *   - the reserved addresses are refused. 0x7e, the call to every I3C chip on the wires, is one of them
 *
 * The times are those of fast mode (400 kHz): the clock low at least 1.3 us, high at least 0.6 us, 0.6 us around a start and a
 * stop, 1.3 us between a stop and a start. wait_us() counts whole microseconds, so a bit takes 3 us and what the wires' registers
 * take: about 250 kHz, and never faster than fast mode allows.
 *
 * Source: NXP's I2C-bus specification, UM10204. Written for Scion.
 */
#ifndef _HAKIOS_SOFT_I2C_H_
#define _HAKIOS_SOFT_I2C_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SOFT_I2C_LOW_US         2
#define SOFT_I2C_HIGH_US        1
#define SOFT_I2C_STRETCH_US     1000            /* a chip that holds the clock longer than this is given up */
#define SOFT_I2C_CLEAR_CLOCKS   9

enum soft_i2c_wire { SOFT_I2C_CLOCK, SOFT_I2C_DATA };

struct soft_i2c {
	void (*set)(void *ctx, enum soft_i2c_wire wire, bool high);     /* high: let go */
	bool (*get)(void *ctx, enum soft_i2c_wire wire);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
};

/* the clock let go, and seen high. Then its high time */
static inline bool
soft_i2c_clock_high(const struct soft_i2c *b)
{
	b->set(b->ctx, SOFT_I2C_CLOCK, true);
	for (uint32_t us = 0; !b->get(b->ctx, SOFT_I2C_CLOCK); us++) {
		if (us >= SOFT_I2C_STRETCH_US) {
			return false;
		}
		b->wait_us(b->ctx, 1);
	}
	b->wait_us(b->ctx, SOFT_I2C_HIGH_US);
	return true;
}

static inline void
soft_i2c_clock_low(const struct soft_i2c *b)
{
	b->set(b->ctx, SOFT_I2C_CLOCK, false);
}

/* one bit out, or a one while the chip answers; the wire's level as the clock was high. The clock is low before and after */
static inline bool
soft_i2c_bit(const struct soft_i2c *b, bool out, bool *in)
{
	b->set(b->ctx, SOFT_I2C_DATA, out);
	b->wait_us(b->ctx, SOFT_I2C_LOW_US);
	if (!soft_i2c_clock_high(b)) {
		return false;
	}
	*in = b->get(b->ctx, SOFT_I2C_DATA);
	soft_i2c_clock_low(b);
	return true;
}

/* eight bits and the ninth, which is the other side's: true in *acked if it took the byte */
static inline bool
soft_i2c_put(const struct soft_i2c *b, uint8_t byte, bool *acked)
{
	bool level;
	for (int i = 7; i >= 0; i--) {
		if (!soft_i2c_bit(b, byte >> i & 1, &level)) {
			return false;
		}
	}
	if (!soft_i2c_bit(b, true, &level)) {
		return false;
	}
	*acked = !level;
	return true;
}

/* eight bits in, then "more" (a zero) or "that was the last" */
static inline bool
soft_i2c_take(const struct soft_i2c *b, uint8_t *byte, bool last)
{
	bool level;
	*byte = 0;
	for (int i = 0; i < 8; i++) {
		if (!soft_i2c_bit(b, true, &level)) {
			return false;
		}
		*byte = (uint8_t)(*byte << 1 | level);
	}
	return soft_i2c_bit(b, last, &level);
}

/* a start, or a start again: the data wire falls while the clock is high */
static inline bool
soft_i2c_start(const struct soft_i2c *b)
{
	b->set(b->ctx, SOFT_I2C_DATA, true);
	b->wait_us(b->ctx, SOFT_I2C_LOW_US);
	if (!soft_i2c_clock_high(b)) {
		return false;
	}
	b->set(b->ctx, SOFT_I2C_DATA, false);
	b->wait_us(b->ctx, SOFT_I2C_HIGH_US);
	soft_i2c_clock_low(b);
	return true;
}

/* a stop: the data wire rises while the clock is high. Both wires are let go, whatever the clock does */
static inline void
soft_i2c_stop(const struct soft_i2c *b)
{
	b->set(b->ctx, SOFT_I2C_DATA, false);
	b->wait_us(b->ctx, SOFT_I2C_LOW_US);
	(void)soft_i2c_clock_high(b);
	b->set(b->ctx, SOFT_I2C_DATA, true);
	b->wait_us(b->ctx, SOFT_I2C_LOW_US);
}

/* both wires up, clearing a chip that is in the middle of a byte. NULL, or why there is no bus */
static inline const char *
soft_i2c_clear(const struct soft_i2c *b)
{
	b->set(b->ctx, SOFT_I2C_DATA, true);
	if (!soft_i2c_clock_high(b)) {
		return "the clock wire does not rise: no pull, no power, or a chip holds it";
	}
	if (b->get(b->ctx, SOFT_I2C_DATA)) {
		return NULL;
	}
	for (int i = 0; i < SOFT_I2C_CLEAR_CLOCKS; i++) {
		soft_i2c_clock_low(b);
		b->wait_us(b->ctx, SOFT_I2C_LOW_US);
		if (!soft_i2c_clock_high(b)) {
			return "the clock wire no longer rises";
		}
		if (b->get(b->ctx, SOFT_I2C_DATA)) {
			soft_i2c_clock_low(b);
			soft_i2c_stop(b);
			return NULL;
		}
	}
	return "the data wire stays low: a chip holds it, or it has no pull";
}

static inline const char *
soft_i2c_message(const struct soft_i2c *b, uint8_t addr, const uint8_t *tx, size_t tx_n, uint8_t *rx, size_t rx_n)
{
	static const char *const held = "a chip held the clock too long";
	bool acked = false;
	if (tx_n > 0 || rx_n == 0) {
		if (!soft_i2c_start(b) || !soft_i2c_put(b, (uint8_t)(addr << 1), &acked)) {
			return held;
		}
		if (!acked) {
			return "no chip answers at this address";
		}
		for (size_t i = 0; i < tx_n; i++) {
			if (!soft_i2c_put(b, tx[i], &acked)) {
				return held;
			}
			if (!acked) {
				return "the chip did not take a byte";
			}
		}
	}
	if (rx_n > 0) {
		if (!soft_i2c_start(b) || !soft_i2c_put(b, (uint8_t)(addr << 1 | 1), &acked)) {
			return held;
		}
		if (!acked) {
			return "no chip answers a read at this address";
		}
		for (size_t i = 0; i < rx_n; i++) {
			if (!soft_i2c_take(b, &rx[i], i + 1 == rx_n)) {
				return held;
			}
		}
	}
	return NULL;
}

/* tx_n 0 and rx_n 0: only whether a chip answers there. NULL: every byte went out and came in */
static inline const char *
soft_i2c_transfer(const struct soft_i2c *b, uint8_t addr, const uint8_t *tx, size_t tx_n, uint8_t *rx, size_t rx_n)
{
	if (addr < 0x08 || addr > 0x77) {
		return "a reserved address: nothing sent";
	}
	const char *why = soft_i2c_clear(b);
	if (why == NULL) {
		why = soft_i2c_message(b, addr, tx, tx_n, rx, rx_n);
		soft_i2c_stop(b);
	}
	return why;
}

#endif /* _HAKIOS_SOFT_I2C_H_ */
