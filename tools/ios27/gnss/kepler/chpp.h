/*
 * SPDX-License-Identifier: MIT-0
 * chpp: the transport the Pixel 10's GNSS chip speaks over its SPI pipe, CHPP (Android's Context Hub peripheral
 * protocol): packets with a preamble, a header and a CRC-32, one at a time each way, acknowledged, sent again when they
 * are not, and a reset that starts both sides afresh. Plain C with no clock and no device of its own: the host test runs
 * it against a made-up chip (kepler-test.sh).
 *
 * Written from the protocol's public description and AOSP's implementation of it (system/chre, chpp/, Apache-2.0): the
 * numbers and the order of things; no code of it is here (NOTICE).
 */
#ifndef KEPLER_CHPP_H
#define KEPLER_CHPP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CHPP_TX_MAX = 256,              /* the longest datagram this side sends: never cut into packets */
	CHPP_RX_MAX = 8192,             /* the longest datagram taken, over all its packets */
	CHPP_QUEUE = 8,
	CHPP_OVERHEAD = 2 + 8 + 4,      /* preamble, header, checksum */
	CHPP_ACK_MS = 500, CHPP_RETRIES = 4,
	CHPP_RESET_MS = 2500, CHPP_RESETS = 3,
	CHPP_GAP_MS = 1000,             /* a packet that stops half-way for this long is forgotten */
};
/* a packet's error nibble, and its attribute nibble */
enum { CHPP_OK, CHPP_BAD_SUM, CHPP_NO_ROOM, CHPP_BUSY, CHPP_BAD_HEADER, CHPP_BAD_ORDER, CHPP_TIMEOUT, CHPP_GAVE_UP };
enum { CHPP_PLAIN, CHPP_RESET, CHPP_RESET_ACK };

enum chpp_state { CHPP_OFF, CHPP_RESETTING, CHPP_UP, CHPP_DEAD };

struct chpp_ops {
	void (*wire)(void *ctx, const uint8_t *packet, size_t n);       /* a packet for the chip */
	void (*datagram)(void *ctx, const uint8_t *b, size_t n);        /* a whole one from it; chpp_send() is allowed here */
	void (*up)(void *ctx);                                          /* both sides fresh: whatever was agreed is forgotten */
	uint64_t (*now_ms)(void *ctx);
};

struct chpp {
	const struct chpp_ops *ops;
	void *ctx;
	enum chpp_state state;
	/* to the chip: the front of the queue is on its way once attempts > 0 */
	struct { uint8_t attr, error; uint16_t n; uint8_t b[CHPP_TX_MAX]; } queue[CHPP_QUEUE];
	unsigned front, count, attempts;
	uint64_t sent_ms;
	uint8_t acked;                  /* the number the chip expects next, which is the front's */
	/* from the chip */
	uint8_t expected;
	enum { RX_P0, RX_P1, RX_HEADER, RX_PAYLOAD, RX_SUM } phase;
	uint8_t header[8], sum[4];
	size_t in_phase;                /* bytes of the phase that are there */
	uint8_t rx[CHPP_RX_MAX];
	size_t have;                    /* whole packets of the datagram that is coming */
	uint64_t heard_ms;
	/* what is due */
	bool ack_due, again;
	uint8_t complain;
	unsigned resets;                /* in a row without an answer */
	uint64_t reset_ms;
	struct { unsigned packets, bad_sum, out_of_order, too_long, resent, resets_asked, resets_seen; } seen;
};

void chpp_init(struct chpp *c, const struct chpp_ops *ops, void *ctx);
void chpp_begin(struct chpp *c);        /* ask for a reset; ops->up follows, or CHPP_DEAD */
bool chpp_send(struct chpp *c, const uint8_t *b, size_t n);     /* false: not up, too long, or the queue is full */
void chpp_bytes(struct chpp *c, const uint8_t *b, size_t n);
void chpp_tick(struct chpp *c);         /* what time does: at least every 100 ms or so */
uint32_t chpp_crc32(uint32_t crc, const uint8_t *b, size_t n);  /* IEEE 802.3; crc 0 to start, else the last one's */

#endif
