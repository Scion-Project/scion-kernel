/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/gnss_meif_test.c: drivers/input/ssp/sensors/hakios.gnss_meif.h (shub_gnss_probe=1, the one question the kernel asks the
 * Galaxy S9's GNSS engine, and its answer) on a computer, under the address and undefined-behaviour sanitizers
 * (tools/gnss-meif-test.sh). What the chip sends is taken as hostile.
 *
 * What is checked:
 *   - the question is exactly the 16 bytes docs/gnss.md gives for CONTROL(report your state), serial 1: the RPC's length
 *     field equals the bytes after it (the malformed RPC that once hung the hub had 16 bytes behind a length of 14);
 *   - the frame of CONTROL(RESET) as the document quotes Android's (the bytes between its length and its end), so the
 *     framing is checked against a second known message; the header itself has no function that sends it;
 *   - framing: every A5 of a message doubled, also in the length and in the sum; an odd payload and a message or a
 *     buffer too small refused with 0, nothing written past the room given;
 *   - deframing: a message fed whole, a byte at a time and split over two RPCs gives the same; a doubled A5 is one
 *     byte; noise before the start is skipped; a new start inside a message drops the old one and is counted; a message
 *     longer than the room is dropped at its end and the next one still comes through;
 *   - parsing: short, wrong length, odd length and wrong sum each have their own code; one flipped bit anywhere in a
 *     good message is never taken as good with the same content;
 *   - the probe: the documented answer (STATE_REPORT, 20 bytes before the sum, SETUP -> SETUP) is "alive" with both
 *     states; an ACK before it does not end the wait; NACK and ERROR alone are "refused"; an ACK alone is "no report";
 *     a bad sum alone is "garbled"; nothing is "silent"; an assert RPC ends it as "assert"; RPCs of other numbers are
 *     ignored; an RPC whose length field is larger than its data reads only its data; once final, nothing changes it;
 *   - the sysctl's word and a text for every result;
 *   - 400000 mutated RPC streams: nothing read or written out of bounds (the sanitizers), the result always one of the
 *     defined ones, "alive" only with states that came in a message with a good sum.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.gnss_meif.h"

static int failures, checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 0x6e551212u;

static uint32_t
mut(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}

/* an independent framer, written from the document's sentence and not from the header, to check the header against */
static size_t
ref_frame(uint8_t *out, uint16_t id, uint8_t s1, uint8_t s2, const uint8_t *p, size_t plen)
{
	uint8_t m[600];
	size_t n = 0, k = 0;
	unsigned sum = 0;

	m[n++] = id & 0xff;
	m[n++] = id >> 8;
	m[n++] = (6 + plen) & 0xff;
	m[n++] = (6 + plen) >> 8;
	m[n++] = s1;
	m[n++] = s2;
	memcpy(m + n, p, plen);
	n += plen;
	for (size_t i = 0; i < n; i++) sum += m[i];
	m[n++] = sum & 0xff;
	m[n++] = (sum >> 8) & 0xff;
	out[k++] = 0xA5;
	out[k++] = 0x93;
	for (size_t i = 0; i < n; i++) {
		out[k++] = m[i];
		if (m[i] == 0xA5) out[k++] = 0xA5;
	}
	out[k++] = 0xA5;
	out[k++] = 0x68;
	return k;
}

/* [u16 n][bytes] as RPC 0x1F carries them */
static size_t
rx_rpc(uint8_t *out, const uint8_t *b, size_t n)
{
	out[0] = (uint8_t)n;
	out[1] = (uint8_t)(n >> 8);
	memcpy(out + 2, b, n);
	return n + 2;
}

/* the answer docs/gnss.md records: STATE_REPORT, 20 bytes before the sum, old state at byte 6, new at byte 8 */
static size_t
state_report(uint8_t *out, uint16_t old, uint16_t new, uint8_t s1, uint8_t s2)
{
	uint8_t p[14] = { (uint8_t)old, (uint8_t)(old >> 8), (uint8_t)new, (uint8_t)(new >> 8) };

	return ref_frame(out, GNSS_MEIF_STATE_REPORT, s1, s2, p, sizeof(p));
}

static void
test_question(void)
{
	static const uint8_t want[16] = { 0x0e, 0x00, 0xa5, 0x93, 0x03, 0x00, 0x08, 0x00, 0x01, 0x00, 0x0b, 0x00, 0x17, 0x00,
		                          0xa5, 0x68 };
	/* Android's first message as the document quotes it, without the two stray bytes of the hand-typed one */
	static const uint8_t reset[14] = { 0xa5, 0x93, 0x03, 0x00, 0x08, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0c, 0x00, 0xa5, 0x68 };
	static const uint8_t st_reset[2] = { GNSS_STATE_RESET, 0 };
	uint8_t q[64], f[64];
	size_t n = gnss_probe_query(q, sizeof(q));

	CHECK(n == sizeof(want), "the question is %zu bytes, not 16", n);
	CHECK(n == sizeof(want) && memcmp(q, want, sizeof(want)) == 0, "the question's bytes differ from the document's");
	CHECK(n >= 2 && gnss_le16(q) == n - 2, "the RPC's length field %u is not the %zu bytes after it", gnss_le16(q), n - 2);
	CHECK(gnss_probe_query(q, 15) == 0, "a 15-byte room took the 16-byte question");
	n = gnss_meif_frame(f, sizeof(f), GNSS_MEIF_CONTROL, 1, st_reset, 2);
	CHECK(n == sizeof(reset) && memcmp(f, reset, sizeof(reset)) == 0, "CONTROL(RESET) frames differently from the document's bytes");
}

static void
test_frame(void)
{
	uint8_t p[GNSS_MEIF_MAX], f[2 * GNSS_MEIF_MAX + 16], r[2 * GNSS_MEIF_MAX + 16], guard[40];
	size_t n, rn;

	/* A5 in the id, the serial, the payload; a length of 0xA5 is odd and cannot be; a sum whose low byte is A5 */
	for (unsigned t = 0; t < 3000; t++) {
		size_t plen = (mut() % 120) & ~1u;
		uint16_t id = (mut() & 1) ? 0xA5A5 : (uint16_t)mut();
		uint8_t serial = (mut() & 3) == 0 ? 0xA5 : (uint8_t)mut();

		for (size_t i = 0; i < plen; i++) p[i] = (mut() & 3) == 0 ? 0xA5 : (uint8_t)mut();
		n = gnss_meif_frame(f, sizeof(f), id, serial, p, plen);
		rn = ref_frame(r, id, serial, 0, p, plen);
		CHECK(n == rn && memcmp(f, r, rn) == 0, "frame %u (id %x, %zu payload bytes) differs from the reference", t, id, plen);
	}
	{       /* the sum's low byte A5: id 3, len 8, serial 1, state 0x0099 -> 3 + 8 + 1 + 0x99 = 0xA5 */
		static const uint8_t st[2] = { 0x99, 0 };

		n = gnss_meif_frame(f, sizeof(f), 3, 1, st, 2);
		CHECK(n == 15 && f[10] == 0xA5 && f[11] == 0xA5 && f[12] == 0x00 && f[13] == 0xA5 && f[14] == 0x68,
		    "a sum of A5 is not doubled (%zu bytes)", n);
	}
	CHECK(gnss_meif_frame(f, sizeof(f), 3, 1, p, 3) == 0, "an odd payload was framed");
	CHECK(gnss_meif_frame(f, sizeof(f), 3, 1, p, GNSS_MEIF_MAX - 6) == 0, "a message longer than GNSS_MEIF_MAX was framed");
	CHECK(gnss_meif_frame(f, sizeof(f), 3, 1, p, GNSS_MEIF_MAX - 8) != 0, "the longest message was refused");
	memset(p, 0xA5, sizeof(p));
	memset(guard, 0x77, sizeof(guard));
	for (size_t cap = 0; cap <= 30; cap++) {        /* 8 A5 payload bytes: 2 + 6 + 16 + 2 + 2 = 28 */
		n = gnss_meif_frame(guard, cap, 0x10, 2, p, 8);
		CHECK(n == (cap >= 28 ? 28u : 0u), "a room of %zu gave %zu", cap, n);
		for (size_t i = cap; i < sizeof(guard); i++) {
			if (guard[i] != 0x77) {
				CHECK(false, "a room of %zu was written past, at %zu", cap, i);
				break;
			}
		}
	}
	CHECK(gnss_nav_tx(f, sizeof(f), p, 0) == 0 && gnss_nav_tx(f, sizeof(f), p, 1001) == 0 && gnss_nav_tx(f, 9, p, 8) == 0,
	    "RPC 0x1E's data made from nothing, from too much, or into too small a room");
}

static unsigned
feed(struct gnss_meif_rx *rx, const uint8_t *b, size_t n, uint8_t (*got)[GNSS_MEIF_MAX], uint16_t *len, unsigned max)
{
	unsigned k = 0;

	for (size_t i = 0; i < n; i++) {
		if (gnss_meif_rx_add(rx, b[i]) && k < max) {
			memcpy(got[k], rx->msg, rx->len);
			len[k++] = rx->len;
		}
	}
	return k;
}

static void
test_deframe(void)
{
	static uint8_t got[4][GNSS_MEIF_MAX];
	uint16_t len[4];
	uint8_t p[300], f[800], s[1700];
	struct gnss_meif_rx rx;
	struct gnss_meif_msg m;
	size_t n, k;

	for (size_t i = 0; i < sizeof(p); i++) p[i] = (i % 5) == 0 ? 0xA5 : (uint8_t)(i * 7);
	n = ref_frame(f, 0x8103, 0x21, 0xA5, p, 40);
	memset(&rx, 0, sizeof(rx));
	CHECK(feed(&rx, f, n, got, len, 4) == 1 && len[0] == 48, "a framed message did not come back as one of 48 bytes");
	CHECK(gnss_meif_parse(got[0], len[0], &m) == GNSS_MEIF_OK && m.id == 0x8103 && m.serial == 0x21 && m.serial2 == 0xA5 &&
	    m.plen == 40 && memcmp(m.payload, p, 40) == 0, "the message that came back is not the one framed");
	/* noise, a lone A5, then two messages back to back */
	k = 0;
	s[k++] = 0x00; s[k++] = 0x93; s[k++] = 0xA5; s[k++] = 0x12; s[k++] = 0x68; s[k++] = 0xA5;
	memcpy(s + k, f, n); k += n;
	memcpy(s + k, f, n); k += n;
	memset(&rx, 0, sizeof(rx));
	CHECK(feed(&rx, s, k, got, len, 4) == 2 && len[0] == 48 && len[1] == 48 && memcmp(got[0], got[1], 48) == 0,
	    "noise before two messages: they did not both come");
	/* a start inside a message: the first is lost and counted, the second comes */
	k = 0;
	memcpy(s, f, 20); k = 20;
	memcpy(s + k, f, n); k += n;
	memset(&rx, 0, sizeof(rx));
	CHECK(feed(&rx, s, k, got, len, 4) == 1 && len[0] == 48 && rx.dropped == 1, "a start inside a message: %u dropped", rx.dropped);
	/* too long for the room: dropped at its end, the next still comes */
	k = ref_frame(s, 5, 1, 0, p, 298);
	memcpy(s + k, f, n); k += n;
	memset(&rx, 0, sizeof(rx));
	CHECK(feed(&rx, s, k, got, len, 4) == 1 && len[0] == 48 && rx.dropped == 1, "a message too long: %u dropped", rx.dropped);
	/* exactly the room */
	k = ref_frame(s, 5, 1, 0, p, GNSS_MEIF_MAX - 8);
	memset(&rx, 0, sizeof(rx));
	CHECK(feed(&rx, s, k, got, len, 4) == 1 && len[0] == GNSS_MEIF_MAX && gnss_meif_parse(got[0], len[0], &m) == GNSS_MEIF_OK,
	    "a message of exactly GNSS_MEIF_MAX bytes did not come whole");
}

static void
test_parse(void)
{
	uint8_t f[64], msg[64], bad[64];
	struct gnss_meif_rx rx;
	struct gnss_meif_msg m, m2;
	size_t n = state_report(f, 1, 1, 1, 1);
	unsigned taken = 0;

	memset(&rx, 0, sizeof(rx));
	for (size_t i = 0; i < n; i++) (void)gnss_meif_rx_add(&rx, f[i]);
	CHECK(rx.len == 22, "the documented answer is %u bytes, not 20 and a sum", rx.len);
	memcpy(msg, rx.msg, rx.len);
	CHECK(gnss_meif_parse(msg, 22, &m) == GNSS_MEIF_OK && m.id == GNSS_MEIF_STATE_REPORT && m.plen == 14, "the answer does not parse");
	CHECK(gnss_meif_parse(msg, 7, &m2) == GNSS_MEIF_SHORT, "7 bytes are not short");
	CHECK(gnss_meif_parse(msg, 21, &m2) == GNSS_MEIF_LENGTH && gnss_meif_parse(msg, 20, &m2) == GNSS_MEIF_LENGTH,
	    "a cut message is not a wrong length");
	memcpy(bad, msg, 22);
	bad[21] ^= 1;
	CHECK(gnss_meif_parse(bad, 22, &m2) == GNSS_MEIF_SUM, "a wrong sum passed");
	memcpy(bad, msg, 22);
	bad[2] = 19;                    /* an odd length, with the bytes to match it */
	CHECK(gnss_meif_parse(bad, 21, &m2) == GNSS_MEIF_ODD, "an odd length passed");
	for (unsigned bit = 0; bit < 22 * 8; bit++) {
		memcpy(bad, msg, 22);
		bad[bit / 8] ^= (uint8_t)(1u << (bit % 8));
		taken += gnss_meif_parse(bad, 22, &m2) == GNSS_MEIF_OK;
	}
	CHECK(taken == 0, "%u single-bit errors passed the sum", taken);
}

static uint8_t
run_probe(struct gnss_probe *p, const uint8_t *stream, size_t n, size_t piece)
{
	uint8_t rpc[1100];

	gnss_probe_begin(p);
	for (size_t at = 0; at < n; at += piece) {
		size_t c = n - at < piece ? n - at : piece;

		(void)gnss_probe_rpc(p, GNSS_RPC_NAV_RX, rpc, rx_rpc(rpc, stream + at, c));
	}
	gnss_probe_end(p);
	return p->result;
}

static void
test_probe(void)
{
	static const uint8_t none[1] = { 0 };
	uint8_t s[400], rpc[64], text[40] = "x";
	struct gnss_probe p, q;
	size_t n, k;

	n = state_report(s, GNSS_STATE_SETUP, GNSS_STATE_SETUP, 1, 1);
	for (size_t piece = 1; piece <= n; piece++) {
		CHECK(run_probe(&p, s, n, piece) == GNSS_PROBE_ALIVE && p.old_state == 1 && p.new_state == 1 && p.serial == 1 &&
		    p.serial2 == 1 && p.good == 1 && p.bad == 0, "the documented answer in pieces of %zu: result %u", piece, p.result);
	}
	CHECK(gnss_probe_word(&p) == (1u | 1u << 8 | 1u << 16), "the sysctl's word is %x", gnss_probe_word(&p));
	n = state_report(s, GNSS_STATE_IDLE, GNSS_STATE_ON, 7, 9);
	CHECK(run_probe(&p, s, n, n) == GNSS_PROBE_ALIVE && p.old_state == 4 && p.new_state == 5, "IDLE -> ON read as %u -> %u",
	    p.old_state, p.new_state);
	/* an ACK, then the report */
	k = ref_frame(s, GNSS_MEIF_ACK, 1, 0, none, 0);
	k += state_report(s + k, 1, 1, 1, 1);
	CHECK(run_probe(&p, s, k, k) == GNSS_PROBE_ALIVE && p.good == 2, "an ACK before the report: result %u, %u good", p.result, p.good);
	/* an ACK alone, a NACK alone, an ERROR with text, a bad sum, nothing */
	k = ref_frame(s, GNSS_MEIF_ACK, 1, 0, none, 0);
	CHECK(run_probe(&p, s, k, k) == GNSS_PROBE_NO_REPORT, "an ACK alone: result %u", p.result);
	k = ref_frame(s, GNSS_MEIF_NACK, 1, 0, none, 0);
	CHECK(run_probe(&p, s, k, k) == GNSS_PROBE_REFUSED, "a NACK alone: result %u", p.result);
	k = ref_frame(s, GNSS_MEIF_ERROR, 1, 0, text, sizeof(text));
	CHECK(run_probe(&p, s, k, k) == GNSS_PROBE_REFUSED, "an ERROR alone: result %u", p.result);
	k = state_report(s, 1, 1, 1, 1);
	s[8] ^= 0x40;
	CHECK(run_probe(&p, s, k, k) == GNSS_PROBE_GARBLED && p.bad == 1 && p.old_state == GNSS_STATE_NONE,
	    "a report with a wrong sum: result %u", p.result);
	CHECK(run_probe(&p, s, 0, 1) == GNSS_PROBE_SILENT, "nothing: result %u", p.result);
	CHECK(gnss_probe_word(&p) == (GNSS_PROBE_SILENT | 0xffu << 8 | 0xffu << 16), "the sysctl's word with no answer is %x",
	    gnss_probe_word(&p));
	/* a report too short to hold two states is not an answer */
	k = ref_frame(s, GNSS_MEIF_STATE_REPORT, 1, 1, none, 0);
	CHECK(run_probe(&p, s, k, k) == GNSS_PROBE_NO_REPORT, "a STATE_REPORT with no states: result %u", p.result);
	/* an assert ends it; other RPCs do not touch it */
	gnss_probe_begin(&p);
	CHECK(!gnss_probe_rpc(&p, 0x21, s, 30) && !gnss_probe_rpc(&p, 0x38, s, 30) && !gnss_probe_rpc(&p, 0x19, s, 30) &&
	    p.result == GNSS_PROBE_WAITING && p.bytes == 0, "an RPC that is not the stream's was read");
	CHECK(gnss_probe_rpc(&p, GNSS_RPC_ASSERT, s, 30) && p.result == GNSS_PROBE_ASSERT && p.asserts == 1, "an assert did not end the probe");
	q = p;
	n = state_report(s, 1, 1, 1, 1);
	(void)gnss_probe_rpc(&p, GNSS_RPC_NAV_RX, rpc, rx_rpc(rpc, s, n));
	gnss_probe_end(&p);
	CHECK(memcmp(&p, &q, sizeof(p)) == 0, "a final result changed");
	/* a length field larger than the data: only the data is read (the room after it is poisoned by the sanitizer) */
	{
		uint8_t *heap = malloc(2 + 10);

		n = state_report(s, 1, 1, 1, 1);
		heap[0] = 0xff;
		heap[1] = 0xff;
		memcpy(heap + 2, s, 10);
		gnss_probe_begin(&p);
		CHECK(!gnss_probe_rpc(&p, GNSS_RPC_NAV_RX, heap, 12) && p.bytes == 10, "a lying length: %u bytes read", p.bytes);
		CHECK(!gnss_probe_rpc(&p, GNSS_RPC_NAV_RX, heap, 1) && !gnss_probe_rpc(&p, GNSS_RPC_NAV_RX, heap, 0), "an RPC of under 2 bytes was read");
		free(heap);
	}
	for (unsigned r = 0; r <= 10; r++) {
		CHECK(strcmp(gnss_probe_text((uint8_t)r), "waiting") != 0, "result %u has no text", r);
	}
	CHECK(strcmp(gnss_probe_text(GNSS_PROBE_WAITING), "waiting") == 0, "the text of a probe that waits");
}

static void
test_fuzz(void)
{
	uint8_t s[200], rpc[260];
	unsigned alive = 0, results[256] = { 0 };

	for (unsigned t = 0; t < 400000; t++) {
		struct gnss_probe p;
		uint16_t want_old = (uint16_t)(mut() % 12), want_new = (uint16_t)(mut() % 12);
		size_t n = state_report(s, want_old, want_new, (uint8_t)mut(), (uint8_t)mut());
		unsigned flips = mut() % 4;
		bool touched = false;

		for (unsigned f = 0; f < flips; f++) {
			s[mut() % n] ^= (uint8_t)(1u << (mut() % 8));
			touched = true;
		}
		if ((mut() & 7) == 0) {
			n = mut() % (n + 1);
			touched = true;
		}
		gnss_probe_begin(&p);
		for (size_t at = 0; at < n;) {
			size_t c = 1 + mut() % 40, k;
			uint16_t id = (mut() & 15) != 0 ? GNSS_RPC_NAV_RX : (mut() & 3) == 0 ? GNSS_RPC_ASSERT : (uint16_t)mut();

			c = c > n - at ? n - at : c;
			k = rx_rpc(rpc, s + at, c);
			if ((mut() & 31) == 0) {
				rpc[0] = (uint8_t)mut();        /* a lying length */
				rpc[1] = (uint8_t)mut();
				touched = true;
			}
			if (id != GNSS_RPC_NAV_RX) {
				touched = true;
			}
			(void)gnss_probe_rpc(&p, id, rpc, k);
			at += c;
		}
		gnss_probe_end(&p);
		results[p.result]++;
		CHECK(p.result >= GNSS_PROBE_ALIVE && p.result <= GNSS_PROBE_NO_REPORT && p.result != GNSS_PROBE_NO_HUB &&
		    p.result != GNSS_PROBE_BUSY && p.result != GNSS_PROBE_START_LOST && p.result != GNSS_PROBE_QUERY_LOST,
		    "stream %u: result %u", t, p.result);
		if (!touched) {
			CHECK(p.result == GNSS_PROBE_ALIVE && p.old_state == want_old && p.new_state == want_new,
			    "stream %u, untouched: result %u, %u -> %u", t, p.result, p.old_state, p.new_state);
		}
		if (p.result == GNSS_PROBE_ALIVE) {
			alive++;
			CHECK(p.good >= 1, "stream %u: alive with no good message", t);
		} else {
			CHECK(p.old_state == GNSS_STATE_NONE && p.new_state == GNSS_STATE_NONE, "stream %u: states without an answer", t);
		}
	}
	CHECK(alive > 50000 && results[GNSS_PROBE_GARBLED] > 50000 && results[GNSS_PROBE_ASSERT] > 100,
	    "the mutated streams did not reach every outcome (%u alive, %u garbled, %u assert)", alive, results[GNSS_PROBE_GARBLED],
	    results[GNSS_PROBE_ASSERT]);
}

int
main(void)
{
	test_question();
	test_frame();
	test_deframe();
	test_parse();
	test_probe();
	test_fuzz();
	printf("gnss_meif_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
