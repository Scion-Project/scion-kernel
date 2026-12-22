// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/uart/hakios.dw_uart.h on a computer (tools/dw-uart-test.sh, under the sanitizers), against the model of the
 * block in tools/dw_uart_model.h. The numbers checked are worked out here, not taken from the header.
 */
#include "hakios.dw_uart.h"
#include "dw_uart_model.h"

static struct dw_uart U;

static void m_wait(void *ctx, uint32_t us) { (void)ctx; M.waits++; passes(us); }

static void
fresh(uint32_t depth, uint32_t dlf_mask)
{
	M = (struct model){ .there = true, .has_afce = true, .depth = depth, .dlf_mask = dlf_mask, .clock_hz = 200000000, .cts = true,
	    .lcr = 0x03, .ier = 0x05, .mcr = 0x10 };
	U = (struct dw_uart){ m_rd, m_wr, m_wait, NULL, 200000000, 0, 0, 0 };
}

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

static void
divisors(void)
{
	static const uint32_t bauds[] = { 115200, 921600, 1000000, 1500000, 2000000, 3000000, 4000000, 9600 };

	CHECK(dw_uart_divisor(200000000, 4, 4000000) == (3u << 4 | 2), "4 Mbaud from 200 MHz: 3 and 2/16");
	CHECK(dw_uart_divisor(200000000, 4, 115200) == (108u << 4 | 8), "115200 from 200 MHz: 108 and 8/16");
	CHECK(dw_uart_divisor(192000000, 4, 1000000) == 12u << 4, "a whole divisor has no fraction");
	CHECK(dw_uart_divisor(63999999, 4, 1000000) == 4u << 4, "a fraction that rounds up carries into the whole part");
	for (unsigned i = 0; i < sizeof(bauds) / sizeof(bauds[0]); i++) {
		uint32_t d = dw_uart_divisor(200000000, 4, bauds[i]);
		double made = 200e6 / d;                /* 16 fractions of 16 samples each cancel out */

		CHECK(d != 0 && made > bauds[i] * 0.98 && made < bauds[i] * 1.02, "a rate within 2 %");
	}
	CHECK(dw_uart_divisor(200000000, 0, 4000000) == 0, "without a fraction 4 Mbaud is too far off");
	CHECK(dw_uart_divisor(200000000, 4, 0) == 0 && dw_uart_divisor(200000000, 4, 100000000) == 0, "no rate, and too fast");
	CHECK(dw_uart_divisor(200000000, 4, 100) == 0, "too slow for the divisor's 16 bits");
	CHECK(dw_uart_divisor(200000000, 9, 115200) == 0, "a finer fraction than any block has");
	CHECK(dw_uart_divisor(24000000, 4, 1451613) == 0, "three per cent off, a little over one in the divisor");
}

static void
probing(void)
{
	fresh(256, 15);
	CHECK(dw_uart_probe(&U) == NULL && U.fifo == 256 && U.fraction_bits == 4 && M.ier == 0 && M.dlf == 0, "found, its FIFOs and its fraction");
	fresh(32, 63);
	CHECK(dw_uart_probe(&U) == NULL && U.fifo == 32 && U.fraction_bits == 6, "another build of the block");
	fresh(64, 0);
	M.no_cpr = true;
	CHECK(dw_uart_probe(&U) == NULL && U.fifo == 16 && U.fraction_bits == 0, "one that does not say how it was built");
	fresh(64, 15);
	M.there = false;
	CHECK(is(dw_uart_probe(&U), "no serial port answers there") && U.fifo == 0, "nothing there");
	CHECK(is(dw_uart_setup(&U, 115200, false), "the serial port was not found"), "... and it is not used");
	fresh(64, 0x5);
	CHECK(is(dw_uart_probe(&U), "the serial port's divisor is not one this driver knows"), "a fraction with a hole");
	fresh(64, 15);
	M.lcr = 0;
	arrives(0x99);
	CHECK(dw_uart_probe(&U) == NULL && M.rx_n == 0 && M.lcr == 3, "an unread byte does not keep it busy");
	M.stuck = true;
	M.lcr = 0;
	CHECK(is(dw_uart_probe(&U), "the serial port stays busy") && M.waits < 5000, "a port that stays busy: said, in the end");
}

static void
settings(void)
{
	fresh(256, 15);
	CHECK(dw_uart_probe(&U) == NULL && dw_uart_setup(&U, 115200, false) == NULL, "115200");
	CHECK(M.dlh == 0 && M.dll == 108 && M.dlf == 8 && M.lcr == 3 && M.mcr == 2 && M.ier == 0, "8N1, RTS held, no interrupt");
	CHECK(dw_uart_setup(&U, 9600, false) == NULL && M.dlh == 5 && M.dll == 0x16, "9600: both bytes of the divisor");
	arrives(1);
	arrives(2);
	CHECK(dw_uart_setup(&U, 4000000, true) == NULL && M.dll == 3 && M.dlh == 0 && M.dlf == 2 && M.mcr == 0x22 && M.lcr == 3 && M.rx_n == 0,
	    "4 Mbaud with flow control, over unread bytes");
	CHECK(is(dw_uart_setup(&U, 100000000, true), "the serial port's clock cannot make that rate") && M.dll == 3 && M.lcr == 3,
	    "a rate it cannot make changes nothing");
	M.has_afce = false;
	CHECK(is(dw_uart_setup(&U, 4000000, true), "the serial port has no flow control of its own"), "asked for flow control it has not");
	CHECK(dw_uart_setup(&U, 115200, false) == NULL && M.mcr == 2, "... and without");
	M.stuck = true;
	CHECK(is(dw_uart_setup(&U, 115200, false), "the serial port stays busy"), "busy for good");
}

static void
traffic(void)
{
	uint8_t out[1000];

	for (unsigned i = 0; i < sizeof(out); i++) {
		out[i] = (uint8_t)(i * 7);
	}
	fresh(64, 15);
	CHECK(dw_uart_probe(&U) == NULL && dw_uart_setup(&U, 4000000, true) == NULL, "ready");
	CHECK(dw_uart_getc(&U) == -1 && dw_uart_clear_to_send(&U), "nothing has come; the other side is ready");
	CHECK(dw_uart_write(&U, out, sizeof(out), 1000) && dw_uart_sent(&U, 100000), "a thousand bytes");
	CHECK(M.wire_n == sizeof(out) && memcmp(M.wire, out, sizeof(out)) == 0 && M.tx_over == 0, "in order, none too many at once");
	M.cts = false;
	M.wire_n = 0;
	unsigned before = M.waits;
	CHECK(!dw_uart_clear_to_send(&U) && !dw_uart_write(&U, out, 200, 1000) && M.wire_n == 0 && M.waits - before < 300, "held: given up on");
	CHECK(!dw_uart_sent(&U, 1000), "... and not said to have gone");
	M.cts = true;
	CHECK(dw_uart_sent(&U, 100000) && M.wire_n == 64, "let go: what was in the FIFO goes");

	arrives(0x04);
	arrives(0xff);
	CHECK(dw_uart_getc(&U) == 0x04 && dw_uart_getc(&U) == 0xff && dw_uart_getc(&U) == -1 && U.errors == 0, "two bytes in");
	for (unsigned i = 0; i < 65; i++) {
		arrives((uint8_t)i);
	}
	CHECK(dw_uart_getc(&U) == 0 && U.errors == 1 && dw_uart_getc(&U) == 1 && U.errors == 1, "one too many: counted once");
	M.sticky = 8;
	CHECK(dw_uart_write(&U, out, 1, 1000) && U.errors == 2, "an error seen while sending is counted too");
	dw_uart_fifo_reset(&U);
	CHECK(dw_uart_getc(&U) == -1, "emptied");
}

static void
loop(void)
{
	fresh(64, 15);
	CHECK(dw_uart_probe(&U) == NULL && dw_uart_setup(&U, 115200, true) == NULL, "ready");
	M.cts = false;
	arrives(0x77);
	CHECK(dw_uart_loopback(&U) == NULL && M.wire_n == 0 && M.mcr == 0x22 && M.rx_n == 0, "it hears itself; nothing at the pads; as it was after");
	M.deaf = true;
	CHECK(is(dw_uart_loopback(&U), "the serial port does not hear what it sends itself") && M.mcr == 0x22, "deaf");
	M.deaf = false;
	M.dll = M.dlh = M.dlf = 0;
	CHECK(is(dw_uart_loopback(&U), "the serial port does not send, even to itself") && M.mcr == 0x22, "no clock");
}

int
main(void)
{
	divisors();
	probing();
	settings();
	traffic();
	loop();
	printf("dw-uart-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
