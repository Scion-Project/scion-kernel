/*
 * The GNSS side of the Galaxy S9's BCM4775 (the same chip as the sensor hub, drivers/input/ssp/hub/hakios.ssp.c): the byte
 * formats of the one question this port's kernel may ask it, "is the measurement engine there, and in which state", and
 * of its answer. Plain C with no kernel in it, so that tools/gnss_meif_test.c can check it on a computer.
 *
 * What travels (docs/gnss.md has how each fact was found; facts only, nobody's code):
 *
 *   RPC 0x1C, to the chip      [u8 on]: the navigation stream on or off (what Android's hub daemon sends when its GNSS
 *                              daemon opens the chip, and when it closes it)
 *   RPC 0x1E, to the chip      [u16 n][n bytes] of the stream
 *   RPC 0x1F, from the chip    [u16 n][n bytes] of the stream
 *   RPC 0x18, from the chip    the chip's firmware asserted
 *
 *   the stream is MEIF messages, framed: A5 93, the message with every A5 in it doubled, A5 68
 *   a message is [u16 id][u16 len][u8 serial][u8 serial2][payload][u16 sum], little-endian: len counts everything before
 *   the sum and is even, the sum adds those bytes
 *   CONTROL (id 3) has one u16, the state asked for; state 11 asks only "report your state"
 *   STATE_REPORT (id 4) has the state left at byte 6 and the state entered at byte 8 of the message
 *
 * The probe (GNSS_PROBE_*, gnss_probe_*): the stream on, one CONTROL(report your state), the answer awaited, the stream
 * off again. It asks for no state change, loads nothing, sets no configuration, and hands the chip no time, position or
 * orbit data. A CONTROL of any other state, and RPC 0x1D (which the chip's firmware answers with an assert), are not in
 * this file on purpose: a malformed RPC 0x1E once left the hub dead until its power was cycled (docs/gnss.md), which is
 * what tools/gnss_meif_test.c is for.
 *
 * SPDX-License-Identifier: MIT-0
 */
#ifndef HAKIOS_GNSS_MEIF_H
#define HAKIOS_GNSS_MEIF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GNSS_RPC_ASSERT         0x18    /* from the chip */
#define GNSS_RPC_NAV_START      0x1C    /* to the chip: [u8 on] */
#define GNSS_RPC_NAV_TX         0x1E    /* to the chip: [u16 n][n bytes] */
#define GNSS_RPC_NAV_RX         0x1F    /* from the chip: [u16 n][n bytes] */

#define GNSS_MEIF_ACK           0
#define GNSS_MEIF_NACK          1
#define GNSS_MEIF_ERROR         2
#define GNSS_MEIF_CONTROL       3
#define GNSS_MEIF_STATE_REPORT  4

#define GNSS_STATE_RESET        0
#define GNSS_STATE_SETUP        1
#define GNSS_STATE_OFF          2
#define GNSS_STATE_SLEEP        3
#define GNSS_STATE_IDLE         4
#define GNSS_STATE_ON           5
#define GNSS_STATE_REQ_CURRENT  11      /* in a CONTROL only: report the state, change nothing */
#define GNSS_STATE_NONE         0xffff

#define GNSS_MEIF_HEAD          6       /* id, len, the two serial bytes */
#define GNSS_MEIF_MAX           256     /* the longest message this file takes, sum included (the answers are 22) */

static inline uint16_t
gnss_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

/*
 * One message, framed, into out: its length, or 0 when it does not fit (or the payload is odd: the chip's peer refuses
 * an odd length, and padding would change what the payload says).
 */
static inline size_t
gnss_meif_frame(uint8_t *out, size_t cap, uint16_t id, uint8_t serial, const uint8_t *payload, size_t plen)
{
	uint8_t msg[GNSS_MEIF_MAX];
	size_t n = GNSS_MEIF_HEAD + plen, k = 0;
	uint16_t sum = 0;

	if ((plen & 1) != 0 || n + 2 > sizeof(msg)) {
		return 0;
	}
	msg[0] = (uint8_t)id;
	msg[1] = (uint8_t)(id >> 8);
	msg[2] = (uint8_t)n;
	msg[3] = (uint8_t)(n >> 8);
	msg[4] = serial;
	msg[5] = 0;
	for (size_t i = 0; i < plen; i++) {
		msg[GNSS_MEIF_HEAD + i] = payload[i];
	}
	for (size_t i = 0; i < n; i++) {
		sum = (uint16_t)(sum + msg[i]);
	}
	msg[n] = (uint8_t)sum;
	msg[n + 1] = (uint8_t)(sum >> 8);
	n += 2;
	for (size_t i = 0; i < n; i++) {
		k += msg[i] == 0xA5 ? 2 : 1;
	}
	if (k + 4 > cap) {
		return 0;
	}
	k = 0;
	out[k++] = 0xA5;
	out[k++] = 0x93;
	for (size_t i = 0; i < n; i++) {
		out[k++] = msg[i];
		if (msg[i] == 0xA5) {
			out[k++] = 0xA5;
		}
	}
	out[k++] = 0xA5;
	out[k++] = 0x68;
	return k;
}

/* The data of RPC 0x1E for one framed message: [u16 n][n bytes]. Its length, or 0 when it does not fit. */
static inline size_t
gnss_nav_tx(uint8_t *out, size_t cap, const uint8_t *frame, size_t n)
{
	if (n == 0 || n > 1000 || n + 2 > cap) {
		return 0;
	}
	out[0] = (uint8_t)n;
	out[1] = (uint8_t)(n >> 8);
	for (size_t i = 0; i < n; i++) {
		out[2 + i] = frame[i];
	}
	return n + 2;
}

/* The data of RPC 0x1E that asks the engine for its state: CONTROL(report your state), serial 1. 16 bytes. */
static inline size_t
gnss_probe_query(uint8_t *out, size_t cap)
{
	static const uint8_t ask[2] = { GNSS_STATE_REQ_CURRENT, 0 };
	uint8_t frame[32];
	size_t n = gnss_meif_frame(frame, sizeof(frame), GNSS_MEIF_CONTROL, 1, ask, sizeof(ask));

	return gnss_nav_tx(out, cap, frame, n);
}

/* ---- the chip's stream back into messages ---- */

struct gnss_meif_rx {
	uint8_t msg[GNSS_MEIF_MAX];
	uint16_t len;
	uint8_t st;             /* 0 outside, 1 outside after A5, 2 inside, 3 inside after A5 */
	bool over;              /* the message in hand is longer than msg[]: dropped at its end */
	uint32_t dropped;       /* messages too long, or cut by a new start */
};

/* One byte of the stream. true when msg[0..len) is a whole message, unescaped, its sum not yet checked. */
static inline bool
gnss_meif_rx_add(struct gnss_meif_rx *rx, uint8_t c)
{
	switch (rx->st) {
	case 0:
		rx->st = c == 0xA5 ? 1 : 0;
		break;
	case 1:
		if (c == 0x93) {
			rx->st = 2;
			rx->len = 0;
			rx->over = false;
		} else {
			rx->st = c == 0xA5 ? 1 : 0;
		}
		break;
	case 2:
		if (c == 0xA5) {
			rx->st = 3;
		} else if (rx->len < sizeof(rx->msg)) {
			rx->msg[rx->len++] = c;
		} else {
			rx->over = true;
		}
		break;
	default:
		if (c == 0xA5) {                /* a doubled A5: one A5 of the message */
			rx->st = 2;
			if (rx->len < sizeof(rx->msg)) {
				rx->msg[rx->len++] = c;
			} else {
				rx->over = true;
			}
		} else if (c == 0x68) {         /* the end */
			rx->st = 0;
			if (rx->over) {
				rx->dropped++;
				return false;
			}
			return true;
		} else {                        /* a new start inside a message, or noise: what was in hand is lost */
			rx->dropped++;
			rx->st = c == 0x93 ? 2 : 0;
			rx->len = 0;
			rx->over = false;
		}
		break;
	}
	return false;
}

#define GNSS_MEIF_OK            0
#define GNSS_MEIF_SHORT         1       /* fewer bytes than a head and a sum */
#define GNSS_MEIF_LENGTH        2       /* the length field is not the message's length less the sum */
#define GNSS_MEIF_ODD           3       /* an odd length */
#define GNSS_MEIF_SUM           4

struct gnss_meif_msg {
	uint16_t id;
	uint8_t serial, serial2;
	const uint8_t *payload;
	uint16_t plen;
};

/* A deframed message checked and taken apart. */
static inline int
gnss_meif_parse(const uint8_t *m, size_t n, struct gnss_meif_msg *out)
{
	uint16_t sum = 0;
	size_t len;

	if (n < GNSS_MEIF_HEAD + 2) {
		return GNSS_MEIF_SHORT;
	}
	len = gnss_le16(m + 2);
	if (len != n - 2) {
		return GNSS_MEIF_LENGTH;
	}
	if ((len & 1) != 0) {
		return GNSS_MEIF_ODD;
	}
	for (size_t i = 0; i < len; i++) {
		sum = (uint16_t)(sum + m[i]);
	}
	if (sum != gnss_le16(m + len)) {
		return GNSS_MEIF_SUM;
	}
	out->id = gnss_le16(m);
	out->serial = m[4];
	out->serial2 = m[5];
	out->payload = m + GNSS_MEIF_HEAD;
	out->plen = (uint16_t)(len - GNSS_MEIF_HEAD);
	return GNSS_MEIF_OK;
}

/* ---- the probe: what the driver feeds it, and what it concludes ---- */

#define GNSS_PROBE_NOT_RUN      0
#define GNSS_PROBE_ALIVE        1       /* a STATE_REPORT with a good sum came: old_state, new_state hold it */
#define GNSS_PROBE_NO_HUB       2       /* the hub is not running (no firmware, or the driver's steps stopped) */
#define GNSS_PROBE_BUSY         3       /* a program has /dev/hakios-gnss open: the stream is its own, nothing sent */
#define GNSS_PROBE_START_LOST   4       /* RPC 0x1C not acknowledged */
#define GNSS_PROBE_QUERY_LOST   5       /* RPC 0x1E not acknowledged */
#define GNSS_PROBE_SILENT       6       /* both acknowledged, and no message came in the time given */
#define GNSS_PROBE_GARBLED      7       /* bytes came, and no message among them had a good sum */
#define GNSS_PROBE_REFUSED      8       /* the engine answered NACK or ERROR, and no STATE_REPORT */
#define GNSS_PROBE_ASSERT       9       /* the chip's firmware asserted during the probe */
#define GNSS_PROBE_NO_REPORT    10      /* good messages came, and no STATE_REPORT among them */
#define GNSS_PROBE_WAITING      255     /* between gnss_probe_begin() and gnss_probe_end() */

struct gnss_probe {
	uint8_t result;
	uint16_t old_state, new_state;
	uint8_t serial, serial2;        /* the STATE_REPORT's */
	uint32_t bytes, good, bad, refused, asserts;
	struct gnss_meif_rx rx;
};

static inline void
gnss_probe_begin(struct gnss_probe *p)
{
	*p = (struct gnss_probe){ .result = GNSS_PROBE_WAITING, .old_state = GNSS_STATE_NONE, .new_state = GNSS_STATE_NONE };
}

/* One RPC from the chip while the probe waits. true when the probe has its answer (result is then final). */
static inline bool
gnss_probe_rpc(struct gnss_probe *p, uint16_t id, const uint8_t *d, size_t len)
{
	size_t n;

	if (p->result != GNSS_PROBE_WAITING) {
		return true;
	}
	if (id == GNSS_RPC_ASSERT) {
		p->asserts++;
		p->result = GNSS_PROBE_ASSERT;
		return true;
	}
	if (id != GNSS_RPC_NAV_RX || len < 2) {
		return false;
	}
	n = gnss_le16(d);
	if (n > len - 2) {
		n = len - 2;
	}
	p->bytes += (uint32_t)n;
	for (size_t i = 0; i < n; i++) {
		struct gnss_meif_msg m;

		if (!gnss_meif_rx_add(&p->rx, d[2 + i])) {
			continue;
		}
		if (gnss_meif_parse(p->rx.msg, p->rx.len, &m) != GNSS_MEIF_OK) {
			p->bad++;
			continue;
		}
		p->good++;
		if (m.id == GNSS_MEIF_NACK || m.id == GNSS_MEIF_ERROR) {
			p->refused++;
		} else if (m.id == GNSS_MEIF_STATE_REPORT && m.plen >= 4) {
			p->old_state = gnss_le16(m.payload);
			p->new_state = gnss_le16(m.payload + 2);
			p->serial = m.serial;
			p->serial2 = m.serial2;
			p->result = GNSS_PROBE_ALIVE;
			return true;
		}
	}
	return false;
}

/* The wait is over: what a probe still waiting comes to. */
static inline void
gnss_probe_end(struct gnss_probe *p)
{
	if (p->result != GNSS_PROBE_WAITING) {
		return;
	}
	if (p->refused != 0) {
		p->result = GNSS_PROBE_REFUSED;
	} else if (p->good != 0) {
		p->result = GNSS_PROBE_NO_REPORT;
	} else if (p->bytes != 0 || p->rx.dropped != 0) {
		p->result = GNSS_PROBE_GARBLED;
	} else {
		p->result = GNSS_PROBE_SILENT;
	}
}

static inline const char *
gnss_probe_text(uint8_t result)
{
	switch (result) {
	case GNSS_PROBE_NOT_RUN: return "not run";
	case GNSS_PROBE_ALIVE: return "the engine answered";
	case GNSS_PROBE_NO_HUB: return "the hub is not running";
	case GNSS_PROBE_BUSY: return "a program holds /dev/hakios-gnss: nothing sent";
	case GNSS_PROBE_START_LOST: return "RPC 0x1C not acknowledged";
	case GNSS_PROBE_QUERY_LOST: return "RPC 0x1E not acknowledged";
	case GNSS_PROBE_SILENT: return "no answer";
	case GNSS_PROBE_GARBLED: return "bytes came, no message with a good sum";
	case GNSS_PROBE_REFUSED: return "the engine refused (NACK or ERROR)";
	case GNSS_PROBE_ASSERT: return "the chip's firmware asserted";
	case GNSS_PROBE_NO_REPORT: return "messages came, no state report";
	default: return "waiting";
	}
}

/* For the sysctl: the result, and the two states of an answer (0xff where there is none). */
static inline uint32_t
gnss_probe_word(const struct gnss_probe *p)
{
	return (uint32_t)p->result | (uint32_t)(p->old_state & 0xff) << 8 | (uint32_t)(p->new_state & 0xff) << 16;
}

#endif
