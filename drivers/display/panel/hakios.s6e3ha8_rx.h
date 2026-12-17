/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9 panel's reads (bsd/dev/hakios.s6e3ha8.c): one DCS read's answer taken from the DSIM's RX FIFO a word at
 * a time, and the tries around it. Plain C, no kernel: the driver gives the bus (struct ha8_rx_bus, its registers),
 * tools/s6e3ha8_rx_test.c a made-up DSIM and panel.
 *
 * A word's low byte is a packet's type (include/video/mipi_display.h; the DSIM's RX FIFO, dsim_drv.c dsim_read_data):
 * 0x02 an acknowledge and error report (the errors in bits 23-8; 0x3F3F of them real ones), 0x08 end of transmission,
 * 0x11/0x12 and 0x21/0x22 a short answer of 1 or 2 bytes in bits 15-8 and 23-16, 0x1A and 0x1C a long one, its length
 * in bits 23-8 and its bytes in the words after it, four a word, the first lowest.
 *
 * Why this is more than a loop (phone 2, F3, every boot): the first read after the keys (C8, the MTP) was answered with
 * an error report (04840002: a checksum error and a protocol violation the panel saw in what it was sent before) and the
 * answer itself came later than the read waited. The driver gave up at the report; the answer then sat in the FIFO,
 * the next try read out what of it had come (its header among it) and took the rest -- words of data, no header -- for
 * its own answer ("a packet of unknown type", 3e3f5a54, then CA's 80808080): every read of the start failed so, and the
 * gamma (CA) was never sent. So here:
 *   - an error report is noted, not the end: the answer that follows it is taken (each answer is checked by the caller:
 *     the MTP is read twice and the two must agree);
 *   - after the first word, the next ones are waited for (HA8_RX_NEXT_US) while the answer is not all in;
 *   - after a try that failed, whatever is still coming is read out until the FIFO stays empty (HA8_RX_QUIET_US), and
 *     the DSIM's function is reset (Samsung's mipi_read, panels/common_mipi_lcd.c: dsim_function_reset after a failed
 *     read, five tries; SWRST bit 8, its FIFOs and state, not its setup);
 *   - a read from an offset sends B0 <offset> before every try (it holds for the next read alone).
 */
#ifndef HAKIOS_S6E3HA8_RX_H
#define HAKIOS_S6E3HA8_RX_H

#include <stdbool.h>
#include <stdint.h>

/* the host test's broken variants (tools/s6e3ha8_rx_test.c); 0 in the kernel */
#ifndef HA8_RX_MUTATION
#define HA8_RX_MUTATION(n) 0
#endif

#define HA8_RX_ACK_ERROR 0x02
#define HA8_RX_EOT       0x08
#define HA8_RX_GEN_1     0x11
#define HA8_RX_GEN_2     0x12
#define HA8_RX_GEN_LONG  0x1A
#define HA8_RX_DCS_LONG  0x1C
#define HA8_RX_DCS_1     0x21
#define HA8_RX_DCS_2     0x22
#define HA8_RX_ERRORS    0x3F3Fu        /* MIPI_DSI_ERR_BIT_MASK */

#define HA8_RX_WORDS     64             /* Samsung's DSIM_RX_FIFO_MAX_DEPTH: at most this many words a try */
#define HA8_RX_FIRST_US  1000           /* the first word, after the DSIM said the bus came back */
#define HA8_RX_NEXT_US   1000           /* each next one while the answer is not all in */
#define HA8_RX_QUIET_US  2000           /* after a failed try: the FIFO empty this long, then reset */
#define HA8_RX_DRAIN_MAX 256            /* words read out at most before a try */
#define HA8_RX_TRIES     5              /* Samsung's mipi_read */

/* one try's answer, as it comes */
struct ha8_rx {
	uint8_t *buf;
	uint32_t len;                   /* the bytes asked */
	uint32_t got;                   /* the answer's length, once its header came */
	uint32_t at;                    /* the next byte of a long answer */
	uint32_t words;
	uint32_t first;                 /* the first word (for the log) */
	uint32_t report;                /* the last error report seen with real errors (0: none) */
	bool answered;                  /* an answer's header came */
	const char *why;                /* the try failed, for this */
};

static inline void
ha8_rx_begin(struct ha8_rx *rx, uint8_t *buf, uint32_t len)
{
	rx->buf = buf;
	rx->len = len;
	rx->got = rx->at = rx->words = rx->first = rx->report = 0;
	rx->answered = false;
	rx->why = 0;
}

/* true while the try wants another word: no failure, and the answer not all in */
static inline bool
ha8_rx_wants(const struct ha8_rx *rx)
{
	return rx->why == 0 && rx->words < HA8_RX_WORDS && (!rx->answered || rx->at < rx->got);
}

/* one word of the FIFO */
static inline void
ha8_rx_word(struct ha8_rx *rx, uint32_t word)
{
	const uint32_t type = word & 0xff;

	if (rx->words++ == 0) {
		rx->first = word;
	}
	if (rx->answered && rx->at < rx->got) {         /* a long answer's bytes */
		for (uint32_t j = 0; j < 4 && rx->at < rx->got; j++, rx->at++) {
			if (rx->at < rx->len) {
				rx->buf[rx->at] = (uint8_t)(word >> (8 * j));
			}
		}
		return;
	}
	switch (type) {
	case HA8_RX_ACK_ERROR:
		if ((word >> 8) & HA8_RX_ERRORS) {
			rx->report = word;
			if (HA8_RX_MUTATION(1)) {
				rx->why = "the panel reported an error";
			}
		}
		break;
	case HA8_RX_EOT:
		break;
	case HA8_RX_DCS_1:
	case HA8_RX_GEN_1:
	case HA8_RX_DCS_2:
	case HA8_RX_GEN_2:
		if (rx->answered) {
			rx->why = "a second answer";
			break;
		}
		rx->answered = true;
		rx->got = (type == HA8_RX_DCS_1 || type == HA8_RX_GEN_1) ? 1 : 2;
		for (uint32_t i = 0; i < rx->got && i < rx->len; i++) {
			rx->buf[i] = (uint8_t)(word >> (8 + 8 * i));
		}
		rx->at = rx->got;
		break;
	case HA8_RX_DCS_LONG:
	case HA8_RX_GEN_LONG:
		if (rx->answered) {
			rx->why = "a second answer";
			break;
		}
		rx->answered = true;
		rx->got = (word >> 8) & 0xffff;
		rx->at = 0;
		break;
	default:
		rx->why = "a packet of unknown type";
		break;
	}
}

/* the try's outcome: 0 when exactly the bytes asked came, else why not */
static inline const char *
ha8_rx_end(const struct ha8_rx *rx)
{
	if (rx->why != 0) {
		return rx->why;
	}
	if (!rx->answered) {
		return rx->words == 0 ? "no answer" : rx->report ? "an error report and no answer" : "no answer, other packets";
	}
	if (rx->at < rx->got) {
		return "a long answer cut short";
	}
	if (rx->got != rx->len && !HA8_RX_MUTATION(5)) {
		return "an answer of another length";
	}
	return 0;
}

/* the DSIM, as the driver gives it */
struct ha8_rx_bus {
	void *ctx;
	/* the next RX word within `us' microseconds (0: only one already there) */
	bool (*pop)(void *ctx, uint32_t *word, uint32_t us);
	/* B0 <offset> (DCS short write with a parameter) */
	bool (*offset)(void *ctx, uint8_t offset);
	/* "set maximum return packet size" `len', the DCS read of `reg' with the bus turned round, and the wait for the
	 * DSIM to say the bus came back (RX data done or a timeout; bounded) */
	bool (*request)(void *ctx, uint8_t reg, uint32_t len);
	/* the DSIM's function reset (SWRST bit 8) */
	void (*reset)(void *ctx);
};

/* what the tries came to, for the log */
struct ha8_rx_said {
	uint32_t tries;                 /* tries made */
	uint32_t drained;               /* stale words read out before tries */
	uint32_t resets;
	uint32_t report;                /* the last error report seen (0 none) */
	struct ha8_rx last;             /* the last try (when it failed: why) */
};

/* every word already in the FIFO, or (quiet) every word until none comes for HA8_RX_QUIET_US; how many */
static inline uint32_t
ha8_rx_drain(const struct ha8_rx_bus *bus, bool quiet)
{
	uint32_t word, n = 0;

	while (n < HA8_RX_DRAIN_MAX && bus->pop(bus->ctx, &word, quiet ? HA8_RX_QUIET_US : 0)) {
		n++;
	}
	return n;
}

/* a read of `len' bytes (1-40) of `reg' from `offset': true when exactly that many came */
static inline bool
ha8_rx_read(const struct ha8_rx_bus *bus, uint8_t reg, uint8_t offset, uint8_t *buf, uint32_t len,
    struct ha8_rx_said *said)
{
	struct ha8_rx rx;
	uint32_t word;

	said->tries = said->drained = said->resets = said->report = 0;
	ha8_rx_begin(&said->last, buf, len);
	for (uint32_t attempt = 0; attempt < HA8_RX_TRIES; attempt++) {
		if (attempt > 0 && !HA8_RX_MUTATION(2)) {
			said->drained += ha8_rx_drain(bus, true);
			bus->reset(bus->ctx);
			said->resets++;
		}
		said->drained += ha8_rx_drain(bus, false);
		said->tries++;
		ha8_rx_begin(&rx, buf, len);
		if ((offset != 0 && (attempt == 0 || !HA8_RX_MUTATION(4)) && !bus->offset(bus->ctx, offset)) ||
		    !bus->request(bus->ctx, reg, len)) {
			rx.why = "the request was not sent";
		}
		while (ha8_rx_wants(&rx) &&
		    bus->pop(bus->ctx, &word, rx.words == 0 ? HA8_RX_FIRST_US : HA8_RX_MUTATION(3) ? 0 : HA8_RX_NEXT_US)) {
			ha8_rx_word(&rx, word);
		}
		said->report = rx.report ? rx.report : said->report;
		rx.why = ha8_rx_end(&rx);
		said->last = rx;
		if (rx.why == 0) {
			return true;
		}
	}
	return false;
}

#endif /* HAKIOS_S6E3HA8_RX_H */
