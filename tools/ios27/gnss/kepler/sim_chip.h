/*
 * SPDX-License-Identifier: MIT-0
 * sim_chip.h: a made-up GNSS chip for the host tests: the other end of CHPP, the service, and a receiver that says what a
 * test tells it to. It is written from the same description as the code under test but shares nothing with it, so a
 * number that is wrong on one side only shows. What both sides have wrong, no test here can show.
 */
#ifndef SIM_CHIP_H
#define SIM_CHIP_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

struct sim_chip {
	void (*to_host)(const uint8_t *b, size_t n);
	/* what goes wrong */
	bool dead, no_service, refuse_open, mute;       /* mute: acknowledges, answers no question */
	unsigned lose_in, lose_out, spoil_out;          /* the next so many packets, */
	unsigned after_in, after_out;                   /* once this many have gone through */
	bool lose_ack;                                  /* the next packet is taken, its acknowledgement lost */
	/* the transport */
	uint8_t expected, seq;
	uint8_t kept[2048], kept_seq;                   /* the last datagram, until it is acknowledged */
	size_t kept_n;
	/* what it has been asked */
	unsigned resets, reset_acks, discoveries, opens, nacks, acks, qos, pos, closes, repeats, host_answers;
	uint8_t last_host_error;
	uint32_t period_ms;
	uint8_t pos_req[32], qos_req[32], order[8];
	size_t pos_n, qos_n, order_n;
};

static uint32_t
sim_crc(const uint8_t *b, size_t n)
{
	static uint32_t t[256];
	uint32_t c = 0xffffffff;

	if (t[1] == 0)
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t v = i;
			for (int k = 0; k < 8; k++) v = v & 1 ? 0xedb88320u ^ v >> 1 : v >> 1;
			t[i] = v;
		}
	while (n--) c = t[(c ^ *b++) & 255] ^ c >> 8;
	return c ^ 0xffffffff;
}

static void
sim_packet(struct sim_chip *s, uint8_t flags, uint8_t code, uint8_t seq, const uint8_t *b, size_t n)
{
	static uint8_t p[9000];
	uint32_t crc;

	assert(n + 14 <= sizeof(p));
	memcpy(p, (uint8_t[]){ 0x68, 0x43, flags, code, s->expected, seq, n & 255, n >> 8, 0, 0 }, 10);
	if (n) memcpy(p + 10, b, n);
	crc = sim_crc(p + 2, 8 + n);
	for (int i = 0; i < 4; i++) p[10 + n + i] = crc >> 8 * i;
	if (s->after_out) { s->after_out--; s->to_host(p, n + 14); return; }
	if (s->lose_out) { s->lose_out--; return; }
	if (s->spoil_out) { s->spoil_out--; p[9 + n] ^= 4; }
	s->to_host(p, n + 14);
}

static void
sim_say(struct sim_chip *s, const uint8_t *b, size_t n)
{
	assert(n <= sizeof(s->kept));
	memmove(s->kept, b, s->kept_n = n);
	s->kept_seq = s->seq;
	sim_packet(s, 0, 0, s->seq++, b, n);
}

/* what the chip does when half a second has passed */
static inline void
sim_again(struct sim_chip *s)
{
	if (s->kept_n) sim_packet(s, 0, 0, s->kept_seq, s->kept, s->kept_n);
}

/* the chip starts over: all it knew is gone */
static inline void
sim_reset(struct sim_chip *s)
{
	s->expected = 0;
	s->seq = 0;
	s->kept_n = 0;
	s->period_ms = 0;
	sim_packet(s, 0, 0x10, s->seq++, (uint8_t[10]){ 1 }, 10);
}

static void
sim_request(struct sim_chip *s, const uint8_t *b, size_t n)
{
	static const uint8_t betp[16] = { 0xb4,0x34,0xc1,0x4d,0x9c,0x66,0x46,0xc7,0x8f,0xf9,0xf5,0xd9,0x10,0xa4,0xd2,0xbd };
	uint8_t r[6 + 72] = { b[0], 1, b[2], 0, b[4], b[5] };

	assert(n == 6 && b[3] == 0);
	if (b[0] == 0x0f && b[4] == 0) {
		s->discoveries++;
		memcpy(r + 6, "another service.", 16);
		r[6 + 32] = 1;
		memcpy(r + 6 + 36, betp, 16);
		r[6 + 36 + 32] = 1;
		if (!s->mute) sim_say(s, r, s->no_service ? 6 + 36 : sizeof(r));
	} else if (b[0] == 0x11 && b[4] == 0) {
		s->opens++;
		r[3] = s->refuse_open ? 1 : 0;
		if (!s->mute) sim_say(s, r, 6);
	} else if (b[0] == 0x11 && b[4] == 1) {
		s->closes++;
	} else {
		assert(!"a question the chip does not know");
	}
}

static void
sim_osp(struct sim_chip *s, const uint8_t *b, size_t n)
{
	size_t len;

	assert(n >= 20 && b[0] == 101 && b[2] == 2 && b[3] == 0);
	len = b[18] | b[19] << 8;
	assert(b[16] == 20 && b[17] == 0 && n == 20 + len && b[4] == len && !b[5] && !b[6] && !b[7]);
	assert(!b[12] && !b[13] && !b[14] && !b[15]);
	if (s->order_n < sizeof(s->order)) s->order[s->order_n++] = b[1];
	if (b[1] == 4) {
		assert(len == 13);
		s->pos++;
		memcpy(s->pos_req, b + 20, s->pos_n = len);
		s->period_ms = b[20] | b[21] << 8 | b[22] << 16 | (uint32_t)b[23] << 24;
	} else {
		assert(b[1] == 3 && len == 11);
		s->qos++;
		memcpy(s->qos_req, b + 20, s->qos_n = len);
	}
}

static void
sim_one(struct sim_chip *s, const uint8_t *h, size_t n)
{
	const uint8_t *b = h + 8;
	uint8_t attr = h[1] >> 4;

	if ((h[1] & 15) != 0) s->nacks++;
	if (h[2] == (uint8_t)(s->kept_seq + 1)) s->kept_n = 0;
	if (attr == 1 || attr == 2) {
		assert(n == 10 && b[0] == 1 && b[1] == 0);
		s->expected = h[3] + 1;
		if (attr == 1) {
			s->resets++;
			s->seq = 0;
			s->kept_n = 0;
			sim_packet(s, 0, 0x20, s->seq++, (uint8_t[10]){ 1 }, 10);
		} else {
			s->reset_acks++;
			sim_packet(s, 0, 0, s->seq, NULL, 0);
		}
		return;
	}
	assert(attr == 0);
	if (n == 0) { s->acks++; return; }
	if (h[3] != s->expected) {
		s->repeats++;
		sim_packet(s, 0, h[3] == (uint8_t)(s->expected - 1) ? 0 : 5, s->seq, NULL, 0);
		return;
	}
	s->expected++;
	if (s->lose_ack && s->after_in == 0) { s->lose_ack = false; s->lose_out++; }
	sim_packet(s, 0, 0, s->seq, NULL, 0);
	assert(n >= 6);
	switch (b[1]) {
	case 0: sim_request(s, b, n); break;
	case 1: s->host_answers++; s->last_host_error = b[3]; break;
	case 2: assert(b[0] == 0x11 && b[4] == 2 && b[5] == 0); sim_osp(s, b + 6, n - 6); break;
	default: assert(!"a type only the chip may send");
	}
}

static void
sim_take(struct sim_chip *s, const uint8_t *b, size_t n)
{
	size_t len;

	if (s->dead) return;
	/* one packet a call, which is how the code under test writes */
	assert(n >= 14 && b[0] == 0x68 && b[1] == 0x43);
	len = b[6] | b[7] << 8;
	assert(n == len + 14 && !b[8] && !b[9] && !b[2]);
	assert(sim_crc(b + 2, 8 + len) == (b[10 + len] | b[11 + len] << 8 | b[12 + len] << 16 | (uint32_t)b[13 + len] << 24));
	if (s->after_in) s->after_in--;
	else if (s->lose_in) { s->lose_in--; return; }
	sim_one(s, b + 2, len);
}

/* ---- what the receiver in it says --------------------------------------------------------------------------------- */

struct sim_nav {
	uint32_t validity, info, tow_ms, sub_ns;
	uint16_t year; uint8_t month, day, hour, minute; uint16_t ms; uint8_t leap;
	int32_t lat, lon, alt_ellipsoid, alt_sea;
	uint16_t speed, course, ehve;
	uint32_t ehpe, evpe;
	uint8_t hdop, sats;
};

/* 22 December 2026 12:34:56.500 UTC, a Tuesday; open sea in the Gulf of Guinea, nowhere a phone is */
static const struct sim_nav sim_good = {
	.info = 4, .tow_ms = (2 * 86400 + 12 * 3600 + 34 * 60 + 56 + 18) * 1000 + 500,
	.year = 2026, .month = 12, .day = 22, .hour = 12, .minute = 34, .ms = 56500, .leap = 18,
	.lat = 5000000, .lon = -12500000, .alt_ellipsoid = 2050, .alt_sea = 250,
	.speed = 1000, .course = 9000, .ehve = 100, .ehpe = 420, .evpe = 730, .hdop = 6, .sats = 9,
};

static uint8_t *sim_put(uint8_t *p, uint64_t v, int n) { for (int i = 0; i < n; i++) p[i] = v >> 8 * i; return p + n; }

static size_t
sim_nav_bytes(const struct sim_nav *v, uint8_t *b)
{
	uint8_t *p = b;

	p = sim_put(p, v->validity, 4); p = sim_put(p, v->info, 4);
	p = sim_put(p, 2450, 2); p = sim_put(p, v->tow_ms, 4); p = sim_put(p, v->sub_ns, 4); p = sim_put(p, 0, 4);
	p = sim_put(p, v->year, 2); p = sim_put(p, v->month, 1); p = sim_put(p, v->day, 1); p = sim_put(p, v->hour, 1);
	p = sim_put(p, v->minute, 1); p = sim_put(p, v->ms, 2); p = sim_put(p, v->leap, 1); p = sim_put(p, 21, 1);
	p = sim_put(p, 0, 8); p = sim_put(p, 0, 4); p = sim_put(p, 0, 4); p = sim_put(p, 0, 4);
	p = sim_put(p, (uint32_t)v->lat, 4); p = sim_put(p, (uint32_t)v->lon, 4);
	p = sim_put(p, (uint32_t)v->alt_ellipsoid, 4); p = sim_put(p, (uint32_t)v->alt_sea, 4);
	p = sim_put(p, v->speed, 2); p = sim_put(p, v->course, 2); p = sim_put(p, 0, 2); p = sim_put(p, 0, 2);
	p = sim_put(p, 0, 4); p = sim_put(p, 0, 2); p = sim_put(p, 0, 2);
	p = sim_put(p, v->ehpe, 4); p = sim_put(p, v->evpe, 4); p = sim_put(p, v->ehve, 2);
	p = sim_put(p, 11, 1); p = sim_put(p, 9, 1); p = sim_put(p, v->hdop, 1); p = sim_put(p, 7, 1); p = sim_put(p, 5, 1);
	p = sim_put(p, v->sats, 1);
	for (int i = 0; i < 24; i++) *p++ = 0;
	return p - b;
}

/* one 67,16 page with `n` satellites, the strongest at best tenths of a dB-Hz */
static inline size_t
sim_sats_bytes(unsigned page, unsigned n, unsigned best, uint8_t *b)
{
	uint8_t *p = b + 16;

	memset(b, 0, 16 + 15 * 12);
	b[14] = page | 2 << 4;
	b[15] = 20;
	for (unsigned i = 0; i < n; i++, p += 12) {
		sim_put(p, i + 1, 2);
		sim_put(p + 6, i == 1 ? best : 200, 2);
	}
	return 16 + 15 * 12;
}

/* a datagram from the service: messages of 67 one after the other */
struct sim_part { uint8_t sid; const uint8_t *b; size_t n; };

static size_t
sim_notice(uint8_t *d, const struct sim_part *part, unsigned parts)
{
	uint8_t *p = sim_put(d, 0x11 | 3 << 8, 4);

	p = sim_put(p, 3, 2);
	for (unsigned i = 0; i < parts; i++) {
		p = sim_put(p, 67, 1); p = sim_put(p, part[i].sid, 1); p = sim_put(p, 2, 2); p = sim_put(p, 7, 4);
		p = sim_put(p, i + 1 < parts ? 16 + part[i].n : 0, 2); p = sim_put(p, i + 1 < parts ? 16 + part[i + 1].n : 0, 2);
		p = sim_put(p, 16, 2); p = sim_put(p, part[i].n, 2);
		memcpy(p, part[i].b, part[i].n);
		p += part[i].n;
	}
	return p - d;
}

static void
sim_navigate(struct sim_chip *s, const struct sim_nav *v)
{
	uint8_t b[200], d[300];

	sim_say(s, d, sim_notice(d, &(struct sim_part){ 1, b, sim_nav_bytes(v, b) }, 1));
}

#endif
