// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/i2c/hakios.dw_i2c.h on a computer (tools/dw-i2c-test.sh, under the sanitizers), against the model of
 * the block and a device in tools/dw_i2c_model.h. The checks restate the numbers they hold the driver to (the bus's
 * least high and low times, its speeds) instead of taking them from the header under test.
 */
#include "dw_i2c_model.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

static struct i2c_model M;
static struct dw_i2c S;

static void
fresh(uint32_t clock_hz, uint32_t depth, uint32_t dev_addr)
{
	m_new(&M, clock_hz, depth, dev_addr);
	S = (struct dw_i2c){ m_rd, m_wr, m_wait, &M, clock_hz, 0, 0, 10 };
	CHECK(dw_i2c_probe(&S) == NULL, "the block is found");
}

/* the block is left off, and nothing was done that a real one would not forgive */
static void
clean(const char *what)
{
	CHECK(!M.enabled, what);
	CHECK(m_violations(&M) == 0, what);
}

static void
clocks(void)
{
	static const uint32_t rates[] = { 24000000, 100000000, 133333333, 200000000, 38400000 };
	static const uint32_t speeds[] = { 400000, 399999, 250000, 100001, 100000, 50000, 10000 };
	struct dw_i2c_clock c;
	for (unsigned r = 0; r < sizeof(rates) / sizeof(rates[0]); r++) {
		for (unsigned s = 0; s < sizeof(speeds) / sizeof(speeds[0]); s++) {
			for (uint32_t spike = 1; spike <= 9; spike += 4) {
				bool ok = dw_i2c_clock(rates[r], speeds[s], spike, &c);
				if (!ok) {
					/* only a count too big for the register, or a high time shorter than the block's own
					 * part of it (twice the spike filter and twelve clocks), excuses it at these rates */
					uint64_t period = ((uint64_t)rates[r] + speeds[s] - 1) / speeds[s];
					uint64_t share = period * (speeds[s] > 100000 ? 40 : 46) / 100;
					CHECK(period > 0x10000 || share < 2 * spike + 12, "a speed these clocks can make is made");
					continue;
				}
				uint64_t high = (uint64_t)c.hcnt + spike + 7, low = (uint64_t)c.lcnt + 1;
				double hz = (double)rates[r] / (double)(high + low);
				double high_ns = (double)high * 1e9 / rates[r], low_ns = (double)low * 1e9 / rates[r];
				CHECK(hz <= speeds[s], "never faster than asked");
				CHECK(hz >= speeds[s] * 0.97, "and not much slower");
				CHECK(c.fast == (speeds[s] > 100000), "fast mode above 100 kHz only");
				CHECK(high_ns >= (c.fast ? 600 : 4000), "the clock is high for as long as the bus wants");
				CHECK(low_ns >= (c.fast ? 1300 : 4700), "the clock is low for as long as the bus wants");
				CHECK(c.hcnt >= spike + 5 && c.lcnt >= spike + 7, "counts the block accepts");
				CHECK(c.hcnt <= 0xffff && c.lcnt <= 0xffff, "counts the registers hold");
				double hold_ns = (double)c.hold * 1e9 / rates[r];
				CHECK(c.hold >= 1 && hold_ns >= 300 && hold_ns <= 900, "data held within the bus's limits");
			}
		}
	}
	CHECK(!dw_i2c_clock(200000000, 400001, 5, &c), "faster than fast mode is refused");
	CHECK(!dw_i2c_clock(200000000, 1000000, 5, &c), "fast mode plus is refused");
	CHECK(!dw_i2c_clock(200000000, 0, 5, &c), "no speed is refused");
	CHECK(!dw_i2c_clock(0, 400000, 5, &c), "no clock is refused");
	CHECK(!dw_i2c_clock(1000000, 400000, 5, &c), "a clock too slow for the speed is refused");
	CHECK(!dw_i2c_clock(200000000, 1000, 5, &c), "a count the register does not hold is refused");
	CHECK(dw_i2c_address_ok(0x08) && dw_i2c_address_ok(0x63) && dw_i2c_address_ok(0x77), "device addresses");
	CHECK(!dw_i2c_address_ok(0x07) && !dw_i2c_address_ok(0x78) && !dw_i2c_address_ok(0x163), "reserved addresses");
}

static void
probing(void)
{
	fresh(200000000, 32, 0x63);
	CHECK(S.tx_fifo == 32 && S.rx_fifo == 32, "the FIFOs' depths");
	M.tx_depth = 16; M.rx_depth = 8;
	CHECK(dw_i2c_probe(&S) == NULL && S.tx_fifo == 16 && S.rx_fifo == 8, "each FIFO's own depth");
	CHECK(M.writes == 0, "probing writes nothing");
	M.there = false;
	CHECK(is(dw_i2c_probe(&S), "the I2C block does not give its type"), "nothing there");
	M.there = true; M.tx_depth = 1; M.rx_depth = 1;
	CHECK(is(dw_i2c_probe(&S), "the I2C block gives no FIFO depths") && S.tx_fifo == 0, "a block without FIFOs");
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, (const uint8_t *)"a", 1, NULL, 0),
	    "the message does not fit the I2C block's FIFOs"), "and no message through it");
}

static void
messages(void)
{
	static const uint32_t depths[] = { 8, 16, 32, 64 };
	uint8_t rx[8];
	for (unsigned d = 0; d < sizeof(depths) / sizeof(depths[0]); d++) {
		for (unsigned pace = 1; pace <= 5; pace += 2) {
			/* a register written */
			fresh(200000000, depths[d], 0x63);
			M.pace = pace;
			const uint8_t wr[] = { 0x05, 0x08 };
			CHECK(dw_i2c_transfer(&S, 400000, 0x63, wr, 2, NULL, 0) == NULL, "a register is written");
			CHECK(strcmp(M.wire, "S 63W 05 08 P") == 0, "start, address, register, value, stop");
			CHECK(M.reg[5] == 0x08 && M.device_writes == 1, "the device has the value, and one write");
			CHECK(M.hz_seen <= 400000 && M.hz_seen >= 388000, "at the speed asked");
			CHECK(M.high_ns >= 600 && M.low_ns >= 1300 && M.hold_ns >= 300 && M.hold_ns <= 900, "with the bus's times");
			CHECK((M.con & 0x67) == 0x65, "master, fast, restarts allowed, no slave");
			clean("after a write");

			/* a register read: the number out, a repeated start, the value back */
			fresh(200000000, depths[d], 0x63);
			M.pace = pace;
			M.reg[0x0c] = 0x02;
			const uint8_t at[] = { 0x0c };
			rx[0] = 0xee;
			CHECK(dw_i2c_transfer(&S, 400000, 0x63, at, 1, rx, 1) == NULL, "a register is read");
			CHECK(strcmp(M.wire, "S 63W 0c Sr 63R =02 P") == 0, "write the number, repeated start, read, stop");
			CHECK(rx[0] == 0x02 && M.device_writes == 0, "its value, and nothing written to the device");
			clean("after a read");

			/* several bytes back */
			fresh(100000000, depths[d], 0x1a);
			M.pace = pace;
			const uint8_t at2[] = { 0x10 };
			CHECK(dw_i2c_transfer(&S, 100000, 0x1a, at2, 1, rx, 4) == NULL, "four registers are read");
			CHECK(strcmp(M.wire, "S 1aW 10 Sr 1aR =31 =34 =37 =3a P") == 0, "one message, one stop at the end");
			CHECK(rx[0] == 0x31 && rx[1] == 0x34 && rx[2] == 0x37 && rx[3] == 0x3a, "in order");
			CHECK(M.hz_seen <= 100000 && M.hz_seen >= 97000 && M.high_ns >= 4000 && M.low_ns >= 4700, "standard mode's times");
			CHECK((M.con & 0x67) == 0x63 && M.ss_h != 0 && M.fs_h == 0, "standard mode, in its own registers");
			clean("after a longer read");

			/* a read with nothing written first */
			fresh(200000000, depths[d], 0x63);
			M.pace = pace;
			CHECK(dw_i2c_transfer(&S, 400000, 0x63, NULL, 0, rx, 2) == NULL, "a read alone");
			CHECK(strcmp(M.wire, "S 63R =01 =04 P") == 0, "no write, no repeated start");
			clean("after a read alone");
		}
	}
	/* a message as long as the FIFO, and one byte longer */
	fresh(200000000, 8, 0x63);
	const uint8_t eight[] = { 0x20, 1, 2, 3, 4, 5, 6, 7, 8 };
	CHECK(dw_i2c_transfer(&S, 400000, 0x63, eight, 8, NULL, 0) == NULL, "a message that fills the FIFO");
	CHECK(M.reg[0x20] == 1 && M.reg[0x26] == 7 && M.device_writes == 7, "all of it");
	clean("after a full FIFO");
	fresh(200000000, 8, 0x63);
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, eight, 9, NULL, 0), "the message does not fit the I2C block's FIFOs"),
	    "one byte more than the FIFO is refused");
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, eight, 4, rx, 5), "the message does not fit the I2C block's FIFOs"),
	    "written and read together count");
	M.rx_depth = 4;
	CHECK(dw_i2c_probe(&S) == NULL, "probed again");
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, eight, 1, rx, 5), "the message does not fit the I2C block's FIFOs"),
	    "more to read than the receive FIFO holds is refused");
	CHECK(M.writes == 0 && M.wire[0] == 0, "and nothing of those was written anywhere");
}

static void
refusals(void)
{
	uint8_t rx[4] = { 0 };
	const uint8_t b[] = { 0x01, 0x80 };
	fresh(200000000, 32, 0x63);
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x07, b, 2, NULL, 0), "not a message this I2C driver sends"), "a reserved address");
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x78, b, 2, NULL, 0), "not a message this I2C driver sends"), "a ten-bit prefix");
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, NULL, 0, NULL, 0), "not a message this I2C driver sends"), "an empty message");
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, NULL, 2, NULL, 0), "not a message this I2C driver sends"), "bytes from nowhere");
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, b, 1, NULL, 2), "not a message this I2C driver sends"), "bytes to nowhere");
	CHECK(M.writes == 0, "none of them touched the block");
	CHECK(is(dw_i2c_transfer(&S, 400001, 0x63, b, 2, NULL, 0), "the I2C block's clock cannot make that speed"), "too fast");
	CHECK(M.wire[0] == 0 && !M.enabled, "nothing on the wire");

	/* nobody at the address */
	fresh(200000000, 32, 0x63);
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x64, b, 2, rx, 1), "no device answered at the address"), "no device");
	CHECK(strcmp(M.wire, "S 64W P") == 0 && M.device_writes == 0, "the address, a stop, no byte");
	clean("after no answer");
	CHECK(dw_i2c_transfer(&S, 400000, 0x63, b, 2, NULL, 0) == NULL && M.reg[1] == 0x80, "and the next message goes through");

	/* the device refuses a byte */
	fresh(200000000, 32, 0x63);
	M.refuse_after = 1;
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, b, 2, NULL, 0), "the device refused a byte"), "a refused byte");
	CHECK(M.device_writes == 0, "nothing reached a register");
	clean("after a refused byte");

	fresh(200000000, 32, 0x63);
	M.lose_bus = true;
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, b, 2, NULL, 0), "the I2C bus was taken by another master"), "the bus lost");
	clean("after the bus was lost");
	CHECK(is(dw_i2c_abort(0x100), "the I2C block gave the message up"), "an abort of another kind");

	/* the bus stops early */
	fresh(200000000, 32, 0x63);
	M.short_read = 1;
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, b, 1, rx, 3), "the I2C message ended with bytes missing"), "a short read");
	clean("after a short read");

	/* nothing ever moves */
	fresh(200000000, 32, 0x63);
	M.pace = 0;
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, b, 2, NULL, 0), "the I2C block did not finish the message"), "a dead bus");
	CHECK(M.waited >= 150000 && M.waited <= 250000, "waited for about a fifth of a second, no more");
	clean("after a dead bus");

	fresh(200000000, 32, 0x63);
	M.stuck_busy = true;
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, b, 2, NULL, 0), "the I2C block stayed busy"), "a block that stays busy");
	CHECK(M.waited <= 450000, "bounded");
	clean("after a busy block");

	fresh(200000000, 32, 0x63);
	M.stuck_on = true;
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, b, 2, NULL, 0), "the I2C block did not switch off"), "a block that stays on");
	CHECK(M.wire[0] == 0 && M.late_config == 0 && M.writes == 1, "nothing set up and nothing sent");

	/* the block loses a byte (a receive FIFO shallower than it said) */
	fresh(200000000, 32, 0x63);
	M.rx_depth = 2;
	M.pace = 8;
	CHECK(is(dw_i2c_transfer(&S, 400000, 0x63, b, 1, rx, 4), "the I2C block lost a received byte"), "a lost byte");
	CHECK(!M.enabled, "off after a lost byte");
}

int
main(void)
{
	clocks();
	probing();
	messages();
	refusals();
	printf("dw-i2c-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
