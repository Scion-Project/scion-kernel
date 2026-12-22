/* SPDX-License-Identifier: MIT-0 */
/* chpp.c: chpp.h says what this is. */
#include "chpp.h"
#include "le.h"

#include <string.h>

#define UNFINISHED 0x01                 /* header byte 0: more packets of this datagram follow */

static const uint8_t preamble[2] = { 0x68, 0x43 };
/* what a reset carries: the protocol's version 1.0.0 and three words that are reserved */
static const uint8_t reset_config[10] = { 1, 0 };

uint32_t
chpp_crc32(uint32_t crc, const uint8_t *b, size_t n)
{
	crc = ~crc;
	for (size_t i = 0; i < n; i++) {
		crc ^= b[i];
		for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
	}
	return ~crc;
}

void
chpp_init(struct chpp *c, const struct chpp_ops *ops, void *ctx)
{
	memset(c, 0, sizeof(*c));
	c->ops = ops;
	c->ctx = ctx;
}

static void
queue_put(struct chpp *c, uint8_t attr, uint8_t error, const uint8_t *b, size_t n)
{
	unsigned i = (c->front + c->count++) % CHPP_QUEUE;

	c->queue[i].attr = attr;
	c->queue[i].error = error;
	c->queue[i].n = (uint16_t)n;
	memcpy(c->queue[i].b, b, n);
}

/* everything agreed so far forgotten, and a reset (or the answer to one) the first thing to go out */
static void
start_afresh(struct chpp *c, uint8_t attr, uint8_t error)
{
	c->front = c->count = c->attempts = 0;
	c->acked = 0;
	c->have = 0;
	c->ack_due = c->again = false;
	c->complain = CHPP_OK;
	queue_put(c, attr, error, reset_config, sizeof(reset_config));
}

/* one packet: the front of the queue if it is its turn, an acknowledgement of what came, a complaint, or all three */
static void
packet_out(struct chpp *c, bool with_front)
{
	uint8_t p[CHPP_TX_MAX + CHPP_OVERHEAD] = { preamble[0], preamble[1] };
	uint8_t *h = p + 2, code = c->complain;
	size_t n = 0;

	if (with_front) {
		n = c->queue[c->front].n;
		code = (uint8_t)(c->queue[c->front].attr << 4 | (c->queue[c->front].attr != CHPP_PLAIN ? c->queue[c->front].error : code));
		memcpy(h + 8, c->queue[c->front].b, n);
		c->seen.resent += c->attempts > 0;
		c->attempts++;
		c->sent_ms = c->ops->now_ms(c->ctx);
	}
	h[1] = code;
	h[2] = c->expected;
	h[3] = c->acked;
	put16(h + 4, (uint16_t)n);
	put32(h + 8 + n, chpp_crc32(0, h, 8 + n));
	c->ack_due = c->again = false;
	c->complain = CHPP_OK;
	c->ops->wire(c->ctx, p, n + CHPP_OVERHEAD);
}

static void
pump(struct chpp *c)
{
	bool front = c->count > 0 && (c->attempts == 0 || c->again);

	if (c->state != CHPP_RESETTING && c->state != CHPP_UP) return;
	if (front || c->ack_due || c->complain != CHPP_OK) packet_out(c, front);
}

static void
ask_reset(struct chpp *c, uint8_t error)
{
	c->state = CHPP_RESETTING;
	c->reset_ms = c->ops->now_ms(c->ctx);
	c->expected = 0;
	c->seen.resets_asked++;
	start_afresh(c, CHPP_RESET, error);
	pump(c);
}

void
chpp_begin(struct chpp *c)
{
	c->resets = 0;
	c->phase = RX_P0;
	ask_reset(c, CHPP_OK);
}

bool
chpp_send(struct chpp *c, const uint8_t *b, size_t n)
{
	if (c->state != CHPP_UP || n == 0 || n > CHPP_TX_MAX || c->count == CHPP_QUEUE) return false;
	queue_put(c, CHPP_PLAIN, CHPP_OK, b, n);
	if (c->phase != RX_SUM) pump(c);        /* in the middle of a packet's end: it goes with the acknowledgement */
	return true;
}

/* ---- from the chip ------------------------------------------------------------------------------------------------ */

/* the chip expects the number after the front's: the front has arrived */
static void
take_ack(struct chpp *c, uint8_t ack)
{
	if (ack != (uint8_t)(c->acked + 1) || c->count == 0 || c->attempts == 0) return;
	c->acked = ack;
	c->front = (c->front + 1) % CHPP_QUEUE;
	c->count--;
	c->attempts = 0;
	c->again = false;
}

static void
take_payload(struct chpp *c, uint8_t flags, uint8_t seq, size_t n)
{
	if (seq != c->expected) {
		c->seen.out_of_order++;
		if (seq == (uint8_t)(c->expected - 1)) c->ack_due = true;       /* it did not hear that we have it */
		else c->complain = CHPP_BAD_ORDER;
		return;
	}
	c->expected++;
	c->ack_due = true;
	c->have += n;
	if (flags & UNFINISHED) return;
	n = c->have;
	c->have = 0;
	c->ops->datagram(c->ctx, c->rx, n);
}

/* a whole packet with a good checksum; its payload is at rx + have */
static void
take_packet(struct chpp *c)
{
	uint8_t attr = c->header[1] >> 4, error = c->header[1] & 15, ack = c->header[2], seq = c->header[3];

	c->seen.packets++;
	if (attr == CHPP_RESET) {
		c->seen.resets_seen++;
		start_afresh(c, CHPP_RESET_ACK, CHPP_OK);
		c->expected = (uint8_t)(seq + 1);
		c->state = CHPP_UP;
		c->resets = 0;
		c->ops->up(c->ctx);
		return;
	}
	if (c->state == CHPP_DEAD) return;
	if (attr == CHPP_RESET_ACK) {
		bool asked = c->state == CHPP_RESETTING;

		take_ack(c, ack);
		if (!asked) return;             /* both sides asked at once, and its reset has been taken already */
		c->expected = (uint8_t)(seq + 1);
		c->state = CHPP_UP;
		c->resets = 0;
		c->ack_due = true;
		c->ops->up(c->ctx);
		return;
	}
	if (c->state != CHPP_UP || attr != CHPP_PLAIN) return;
	take_ack(c, ack);
	if (error != CHPP_OK && c->attempts > 0) c->again = true;
	if (le16(c->header + 4) != 0) take_payload(c, c->header[0], seq, le16(c->header + 4));
}

static void
header_done(struct chpp *c)
{
	size_t n = le16(c->header + 4);

	c->phase = n != 0 ? RX_PAYLOAD : RX_SUM;
	if (c->have + n > sizeof(c->rx)) {      /* a datagram longer than any we know, or a header that is noise */
		c->seen.too_long++;
		c->have = 0;
		c->complain = CHPP_BAD_HEADER;
		c->phase = RX_P0;
		pump(c);
	}
}

static void
sum_done(struct chpp *c)
{
	size_t n = le16(c->header + 4);
	uint32_t crc = chpp_crc32(chpp_crc32(0, c->header, sizeof(c->header)), c->rx + c->have, n);

	if (crc == le32(c->sum)) {
		take_packet(c);
	} else {
		c->seen.bad_sum++;
		c->complain = CHPP_BAD_SUM;
	}
	c->phase = RX_P0;
	pump(c);
}

void
chpp_bytes(struct chpp *c, const uint8_t *b, size_t n)
{
	uint64_t now = c->ops->now_ms(c->ctx);

	if (c->state == CHPP_OFF) return;
	if (now - c->heard_ms > CHPP_GAP_MS) c->phase = RX_P0;
	c->heard_ms = now;
	for (size_t i = 0; i < n; i++) {
		switch (c->phase) {
		case RX_P0:
			if (b[i] == preamble[0]) c->phase = RX_P1;
			break;
		case RX_P1:
			c->in_phase = 0;
			c->phase = b[i] == preamble[1] ? RX_HEADER : b[i] == preamble[0] ? RX_P1 : RX_P0;
			break;
		case RX_HEADER:
			c->header[c->in_phase++] = b[i];
			if (c->in_phase == sizeof(c->header)) { c->in_phase = 0; header_done(c); }
			break;
		case RX_PAYLOAD:
			c->rx[c->have + c->in_phase++] = b[i];
			if (c->in_phase == le16(c->header + 4)) { c->in_phase = 0; c->phase = RX_SUM; }
			break;
		case RX_SUM:
			c->sum[c->in_phase++] = b[i];
			if (c->in_phase == sizeof(c->sum)) sum_done(c);
			break;
		}
	}
}

void
chpp_tick(struct chpp *c)
{
	uint64_t now = c->ops->now_ms(c->ctx);

	if (c->state == CHPP_RESETTING && now - c->reset_ms >= CHPP_RESET_MS) {
		if (++c->resets < CHPP_RESETS) {
			ask_reset(c, CHPP_TIMEOUT);
		} else {
			c->state = CHPP_DEAD;   /* only a reset from the chip brings it back */
			c->count = 0;
		}
		return;
	}
	if ((c->state != CHPP_UP && c->state != CHPP_RESETTING) || c->count == 0 || c->attempts == 0 ||
	    now - c->sent_ms < CHPP_ACK_MS) return;
	if (c->state == CHPP_UP && c->attempts > CHPP_RETRIES) { ask_reset(c, CHPP_GAVE_UP); return; }
	c->again = true;
	pump(c);
}
