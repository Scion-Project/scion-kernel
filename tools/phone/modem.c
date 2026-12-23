/* SPDX-License-Identifier: MIT-0 */
/* modem.c: the made-up modem. See modem.h. Numbers are written out as the sources give them, not taken from sit_wire.h */
#include <stdio.h>
#include <string.h>
#include "modem.h"

static void
le16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void
le32(uint8_t *p, uint32_t v)
{
	le16(p, v & 0xffff);
	le16(p + 2, v >> 16);
}

static uint32_t
rd16(const uint8_t *p)
{
	return p[0] + 256u * p[1];
}

static uint32_t
rd32(const uint8_t *p)
{
	return rd16(p) + 65536u * rd16(p + 2);
}

static void
wrong(struct modem *m, uint32_t what, const char *how)
{
	if (m->wrong[0] == 0) {
		snprintf(m->wrong, sizeof(m->wrong), "%04x: %s", what, how);
	}
}

static void
queue(struct modem *m, const uint8_t *b, uint32_t n, uint32_t after)
{
	for (unsigned i = 0; i < 128; i++) {
		if (m->out[i].at == 0) {
			m->out[i].at = m->now + after + 1;
			m->out[i].n = n;
			m->out[i].order = m->order++;
			memcpy(m->out[i].b, b, n);
			return;
		}
	}
	wrong(m, 0, "it has more to say than fits: something goes round in circles");
}

void
modem_say(struct modem *m, uint16_t what, const void *body, uint32_t n, uint32_t after)
{
	uint8_t b[1400] = { 2, 0 };

	if (what != 0 && what == m->keeps_quiet) {
		return;
	}
	le16(b + 2, what);
	le16(b + 4, 8 + n);
	if (n != 0) {
		memcpy(b + 8, body, n);
	}
	queue(m, b, 8 + n, after);
}

static struct fault *
fault(struct modem *m, uint32_t what)
{
	for (unsigned i = 0; i < 4; i++) {
		if (m->faults[i].kind != FAULT_NONE && m->faults[i].what == what && m->faults[i].times != 0) {
			m->faults[i].times--;
			return &m->faults[i];
		}
	}
	return NULL;
}

static void
reply(struct modem *m, const uint8_t *q, const struct fault *f, uint8_t error, const void *body, uint32_t n, uint32_t after)
{
	uint8_t b[1400] = { 1, 0 };
	uint32_t all = 12 + n;

	memcpy(b + 2, q + 2, 2);
	memcpy(b + 6, q + 6, 4);
	b[10] = error;
	if (n != 0) {
		memcpy(b + 12, body, n);
	}
	if (f != NULL && f->kind == LOSE) {
		return;
	}
	if (f != NULL && f->kind == LATE) {
		after = f->value;
	}
	if (f != NULL && f->kind == SHORT && f->value < all) {
		all = f->value;
	}
	le16(b + 4, f != NULL && f->kind == LIE ? all + 40 : all);
	queue(m, b, all, after);
}

uint32_t
modem_next(struct modem *m, uint8_t *b, uint64_t now)
{
	int first = -1;

	m->now = now;
	for (int i = 0; i < 128; i++) {
		if (m->out[i].at != 0 && m->out[i].at <= now && (first < 0 || m->out[i].order < m->out[first].order)) {
			first = i;
		}
	}
	if (first < 0) {
		return 0;
	}
	memcpy(b, m->out[first].b, m->out[first].n);
	m->out[first].at = 0;
	return m->out[first].n;
}

/* ---- the network ---- */

static void
packet_body(const struct modem *m, uint8_t b[42])
{
	memset(b, 0, 42);
	b[0] = m->reg;
	b[3] = m->reg == 1 || m->reg == 5 ? m->tech : 0;
}

void
modem_network(struct modem *m, uint8_t reg)
{
	uint8_t none[4] = { 0 };

	m->reg = reg;
	modem_say(m, 0x070e, none, 4, 20);
}

/* 292 bytes; the addresses are those set aside for documents (RFC 5737, RFC 3849) */
static void
item_body(const struct modem *m, uint8_t cid, uint8_t *b)
{
	static const uint8_t six[16] = { 0x20, 1, 0x0d, 0xb8, [15] = 7 }, dns6[16] = { 0x20, 1, 0x0d, 0xb8, [15] = 0x53 };

	memset(b, 0, 292);
	b[2] = cid;
	b[3] = 2;
	b[4] = cid == 1 ? 1 : 3;
	memcpy(b + 5, cid == 1 ? "\xc0\x00\x02\x0a" : "\xc0\x00\x02\x0b", 4);
	if (cid == 2) {
		memcpy(b + 9, six, 16);
	}
	memcpy(b + 26, "\xc6\x33\x64\x01", 4);
	memcpy(b + 30, dns6, 16);
	memcpy(b + 46, "\xc6\x33\x64\x02", 4);
	if (cid == 2 && m->servers) {
		b[0x42] = 3;
		memcpy(b + 0x43, "\xcb\x00\x71\x05", 4);
		memcpy(b + 0x4f, dns6, 16);
		b[0x4f + 14] = 0x50;
	}
	le32(b + 127, 1420);
	b[0x84] = 2;
}

static void
say_contexts(struct modem *m)
{
	uint8_t b[1 + 2 * 292];
	uint32_t n = 1;

	b[0] = 0;
	for (uint8_t cid = 1; cid <= 2; cid++) {
		if (m->data[cid]) {
			item_body(m, cid, b + n);
			n += 292;
			b[0]++;
		}
	}
	modem_say(m, 0x0604, b, n, 5);
}

void
modem_drop_context(struct modem *m, uint8_t cid)
{
	m->data[cid] = false;
	say_contexts(m);
}

static void
say_ims(struct modem *m, bool on)
{
	uint8_t b[12 + 24] = { on ? 2 : 1, on ? 3 : 0, on ? 3 : 0 };

	le16(b + 8, 24);
	memcpy(b + 12, "sip:subscriber@ims.test", 23);
	modem_say(m, 0x0d05, b, sizeof(b), 300);
}

/* ---- calls ---- */

static struct modem_call *
call_of(struct modem *m, uint8_t id)
{
	for (unsigned i = 0; i < 8; i++) {
		if (m->calls[i].id == id && id != 0) {
			return &m->calls[i];
		}
	}
	return NULL;
}

static struct modem_call *
call_new(struct modem *m, uint8_t id, uint8_t state, bool ims, bool incoming, const char *number)
{
	for (unsigned i = 0; i < 8; i++) {
		if (m->calls[i].id == 0) {
			m->calls[i] = (struct modem_call){ .id = id, .state = state, .ims = ims, .incoming = incoming };
			snprintf(m->calls[i].number, sizeof(m->calls[i].number), "%s", number);
			return &m->calls[i];
		}
	}
	wrong(m, 0, "more calls than there can be");
	return &m->calls[0];
}

static void
say_call(struct modem *m, const struct modem_call *c, uint8_t cause, uint32_t after)
{
	uint8_t b[12] = { 1, 0, c->id, c->state, 0, 0, 0, cause };

	if (c->ims) {
		modem_say(m, 0x0d04, b, 12, after);
	} else {
		modem_say(m, 0x0009, b, 0, after);
	}
}

void
modem_ring(struct modem *m, uint8_t id, const char *number, bool ims)
{
	uint8_t b[600] = { 1, 0, id };
	uint32_t n = (uint32_t)strlen(number);

	(void)call_new(m, id, 4, ims, true, number);
	if (ims) {
		le16(b + 3, n);
		memcpy(b + 5, number, n);
		modem_say(m, 0x0d01, b, 5 + n, 5);
	} else {
		modem_say(m, 0x000a, b, 0, 5);
	}
}

void
modem_call_state(struct modem *m, uint8_t id, uint8_t state, uint8_t cause)
{
	struct modem_call *c = call_of(m, id);

	if (c == NULL) {
		wrong(m, 0, "the test speaks of a call that is not there");
		return;
	}
	c->state = state;
	say_call(m, c, cause, 5);
	if (state == 6) {
		memset(c, 0, sizeof(*c));
	}
}

void
modem_text(struct modem *m, uint16_t what, uint8_t reference, const uint8_t *pdu, uint8_t n)
{
	uint8_t b[300] = { reference, n };

	memcpy(b + 2, pdu, n);
	modem_say(m, what, b, 2u + n, 5);
}

static void
check_number(struct modem *m, uint32_t what, const uint8_t *p, uint32_t n)
{
	static const char *const never[] = { "112", "911", "999", "000", "08", "110", "118", "119", "+112", "+911", "7", "100", "113", "190", "1122", "10111", "+10177" };

	if (n == 0 || n > 82) {
		wrong(m, what, "a number of no length or too long");
		return;
	}
	memcpy(m->last_number, p, n);
	m->last_number[n] = 0;
	for (unsigned i = 0; i < sizeof(never) / sizeof(never[0]); i++) {
		if (strcmp(m->last_number, never[i]) == 0) {
			wrong(m, what, "AN EMERGENCY NUMBER WAS DIALLED");
		}
	}
}

/* ---- questions ---- */

/* how long each question has to be; 0: any other one is not to be asked at all */
static uint32_t
length_of(uint32_t what, uint32_t n)
{
	switch (what) {
	case 0x0000: case 0x0004: case 0x0108: case 0x0200: case 0x0602: case 0x0700: case 0x0701: case 0x0702: case 0x0801: case 0x0900:
		return 12;
	case 0x0001: return 104;
	case 0x0008: return 20;
	case 0x0100: return 271;
	case 0x0102: case 0x0d1d: return 21;
	case 0x0201: return 38;
	case 0x0600: return 983;
	case 0x0603: return 251;
	case 0x0613: return 246;
	case 0x0625: case 0x0d39: return 14;
	case 0x0710: case 0x0748: return 13;
	case 0x0800: return 18;
	case 0x0a00: return 16;
	case 0x0d00: return 691;
	case 0x0d02: return 18;
	case 0x0d03: case 0x0d0a: return 15;
	case 0x0d07: return n > 20 ? n : 21;
	case 0x0d08: return n;
	case 0x0d1b: return 272;
	default: return 0;
	}
}

bool
modem_takes(uint16_t what)
{
	return length_of(what, 21) != 0;
}

static bool
name_at(const uint8_t *p, const char *want)
{
	return memcmp(p, want, strlen(want) + 1) == 0;
}

static void
hear_data(struct modem *m, const uint8_t *q, const struct fault *f)
{
	uint8_t cid = q[12], b[292];

	if ((cid != 1 && cid != 2) || !name_at(q + 16, cid == 1 ? "internet.test" : "ims") || q[0xf5] != 2 || q[0x105] != 1 ||
	    rd32(q + 0xfc) != 0xffffffffu || rd32(q + 0x101) != 0xffffffffu || q[13] == 0) {
		wrong(m, 0x0600, "not a context it knows");
	}
	if (cid == 1 ? q[15] != 0 || q[0xda] != 1 || rd32(q + 0xf1) != 1 : q[15] != 1 || q[0xda] != 3 || q[0xdb] != 3 || rd32(q + 0xf1) != 0x40) {
		wrong(m, 0x0600, "a context of the wrong kind");
	}
	if (!m->radio || !m->allowed || !m->attach || (m->reg != 1 && m->reg != 5)) {
		memset(b, 0, sizeof(b));
		le16(b, 36);                            /* (as a Pixel 9a said when it was too early) */
		b[2] = cid;
		reply(m, q, f, 0, b, 132, 200);
		return;
	}
	item_body(m, cid, b);
	if (f == NULL || f->kind != BUT_DO_NOT) {
		m->data[cid] = true;
	}
	reply(m, q, f, 0, b, 292, 400);
	say_contexts(m);
}

static void
hear_bearer(struct modem *m, const uint8_t *q, uint32_t n)
{
	/* kind, families, 4 + 16 bytes of addresses, the technology and its flags, then the servers */
	uint32_t at = 12 + 2 + 20 + 17, fours, sixes;

	fours = q[at++];
	at += 4 * fours;
	sixes = q[at++];
	at += 16 * sixes;
	if (q[12] != 2 || q[13] != 3 || memcmp(q + 14, "\xc0\x00\x02\x0b", 4) != 0 || q[18] != 0x20 || q[34] != 17 || q[37] != 1 || q[44] != 1 ||
	    rd16(q + 40) != 35) {
		wrong(m, 0x0d08, "not the context it has");
	}
	if (fours != 1 || sixes != 1 || memcmp(q + 52, "\xcb\x00\x71\x05", 4) != 0 || q[57 + 14] != 0x50) {
		wrong(m, 0x0d08, "not the servers it named");
	}
	if (memcmp(q + at, "\xc6\x33\x64\x01\x20\x01", 6) != 0 || memcmp(q + at + 20, "\xc6\x33\x64\x02\0", 5) != 0) {
		wrong(m, 0x0d08, "not the name servers");
	}
	/* 691 long with one server of 16 bytes; the 4-byte one's bytes come on top */
	if (n != 691 - 16 + 4 * fours + 16 * sixes - 0 || !m->ims_started || !m->ims_menu || !m->ims_menu2 || !m->data[2]) {
		wrong(m, 0x0d08, "too early, or of a length that is not right");
	}
	if (m->ims_works) {
		say_ims(m, true);
	}
}

static void
hear_menu(struct modem *m, const uint8_t *q, uint32_t n)
{
	uint32_t at = 15, numbers = 0, names = 0;

	if (q[12] != 0 || rd16(q + 13) != n - 15) {
		wrong(m, 0x0d07, "its inner length is not right");
	}
	if (n == 21) {
		m->ims_menu2 = rd16(q + 15) == 777 && rd32(q + 17) == 1;
		return;
	}
	while (at + 6 <= n) {
		uint32_t tag = rd16(q + at);

		at += 2;
		if (tag >= 520 && tag < 600) {
			numbers++;
			at += 4;
			continue;
		}
		while (at + 1 < n && (q[at] != '#' || q[at + 1] != '#')) {
			at++;
		}
		at += 2;
		names++;
	}
	m->ims_menu = numbers == 5 && names == 5 && at == n;
	if (!m->ims_menu) {
		wrong(m, 0x0d07, "not made of what it says");
	}
}

static void
hear_text(struct modem *m, const uint8_t *q, const struct fault *f, bool ims)
{
	static const uint8_t centre[13] = { 7, 0x91, 0x21, 0x43, 0x65, 0x87, 0x09, 0xf1 };
	uint32_t at = ims ? 12 : 13;
	uint8_t b[260] = { 0x2a };

	if (memcmp(q + at, centre, 13) != 0 && (ims || q[at] != 1 || q[at + 1] != 0)) {
		wrong(m, ims ? 0x0d1b : 0x0100, "not the service centre of the card");
	}
	if (q[at + 13] < 5) {
		wrong(m, ims ? 0x0d1b : 0x0100, "a text of no length");
	}
	memcpy(m->last_text, q + at + 13, 1u + (q[at + 13] < 178 ? q[at + 13] : 178));
	le32(b + 249, m->text_cause);
	reply(m, q, f, 0, b, 257, 700);
}

static void
hear_calls(struct modem *m, const uint8_t *q, const struct fault *f)
{
	uint8_t b[4 + 8 * 100] = { 0 };
	uint32_t n = 4;

	for (unsigned i = 0; i < 8; i++) {
		const struct modem_call *c = &m->calls[i];

		if (c->id != 0) {
			uint8_t *p = b + n;

			p[0] = c->state;
			p[1] = c->id;
			p[10] = c->incoming;
			p[12] = 1;
			p[14] = (uint8_t)strlen(c->number);
			memcpy(p + 15, c->number, p[14]);
			n += 100;
			b[0]++;
		}
	}
	reply(m, q, f, 0, b, n, 20);
}

static void
hear_dial(struct modem *m, const uint8_t *q, const struct fault *f, bool ims)
{
	struct modem_call *c;
	uint32_t n = ims ? rd16(q + 15) : q[14];

	check_number(m, ims ? 0x0d00 : 1, q + (ims ? 17 : 15), n);
	if (ims ? rd16(q + 12) != 1 || q[14] != 0 : q[12] != 1 || q[13] != 0 || q[98] != 1 || q[97] != (q[15] == '+' ? 0x10 : 0x20)) {
		wrong(m, ims ? 0x0d00 : 1, "not a plain voice call");
	}
	reply(m, q, f, 0, NULL, 0, 20);
	if (f != NULL && f->kind == BUT_DO_NOT) {
		return;
	}
	c = call_new(m, ++m->next_call, 2, ims, false, m->last_number);
	say_call(m, c, 0, 60);
	if (m->rings_there) {
		c->state = 3;
		say_call(m, c, 0, 900);
	}
}

static void
hear_hang_up(struct modem *m, const uint8_t *q, const struct fault *f, bool ims)
{
	uint8_t id = q[12];
	struct modem_call *c = call_of(m, id);

	if (ims ? q[13] != 1 || q[14] != 0 : rd32(q + 16) != 1) {
		wrong(m, ims ? 0x0d03 : 8, "not a hang-up");
	}
	if (c == NULL || c->ims != ims) {
		reply(m, q, f, 2, NULL, 0, 20);
		return;
	}
	reply(m, q, f, 0, NULL, 0, 20);
	if (f == NULL || f->kind != BUT_DO_NOT) {
		c->state = 6;
		say_call(m, c, 16, 40);
		memset(c, 0, sizeof(*c));
	}
}

static void
hear_answer(struct modem *m, const uint8_t *q, const struct fault *f, bool ims)
{
	if (ims && (rd16(q + 12) != 1 || rd16(q + 14) != 1 || rd16(q + 16) != 0)) {
		wrong(m, 0x0d02, "not an answer to a voice call");
	}
	for (unsigned i = 0; i < 8; i++) {
		struct modem_call *c = &m->calls[i];

		if (c->id != 0 && c->incoming && c->ims == ims && (c->state == 4 || c->state == 5)) {
			reply(m, q, f, 0, NULL, 0, 20);
			c->state = 0;
			say_call(m, c, 0, 100);
			return;
		}
	}
	reply(m, q, f, 2, NULL, 0, 20);
}

static void
hear_pin(struct modem *m, const uint8_t *q, const struct fault *f)
{
	char typed[9] = { 0 };

	if (q[12] < 4 || q[12] > 8 || q[21] != 16 || memcmp(q + 22, "\xa0\x00\x00\x00\x87", 5) != 0) {
		wrong(m, 0x0201, "not a PIN for this card");
		return;
	}
	memcpy(typed, q + 13, q[12]);
	if (m->app == 2 && strcmp(typed, m->pin) == 0) {
		m->app = 5;
		m->tries = 3;
		reply(m, q, f, 0, NULL, 0, 50);
	} else {
		m->app = --m->tries <= 0 ? 3 : m->app;
		reply(m, q, f, 3, NULL, 0, 50);
	}
	modem_say(m, 0x0210, NULL, 0, 60);
}

static void
hear_card(struct modem *m, const uint8_t *q, const struct fault *f)
{
	uint8_t b[3 + 63 + 30] = { m->card, 0, 1, 2, m->app, 0, 16, 0xa0, 0, 0, 0, 0x87 };

	if (m->card == 0) {
		reply(m, q, f, 11, NULL, 0, 20);
		return;
	}
	b[3 + 57] = m->app == 2 ? 1 : 2;
	b[3 + 59] = (uint8_t)m->tries;
	b[3 + 60] = 10;
	memcpy(b + 66, "THE-CARD-S-OWN-NUMBER", 21);     /* (nobody may show it) */
	reply(m, q, f, 0, b, sizeof(b), 20);
}

static void
hear_radio(struct modem *m, const uint8_t *q, const struct fault *f)
{
	uint8_t b[4] = { 0 };
	uint32_t want = rd32(q + 12);

	if (want != 1 && want != 2) {
		wrong(m, 0x0800, "a radio state that is none");
	}
	if (want == 2 && !m->may_5g && m->asked[0x748] == 0) {
		wrong(m, 0x0800, "5G is to be off before the radio is on");
	}
	reply(m, q, f, 0, NULL, 0, 30);
	if (f != NULL && f->kind == BUT_DO_NOT) {
		return;
	}
	m->radio = want == 2;
	b[0] = m->radio ? 2 : 0;
	modem_say(m, 0x0802, b, 4, 50);
	if (m->radio) {
		modem_say(m, 0x0906, "\0\0\0\0\0\0\0\0\0", 9, 60);
		modem_network(m, m->home);
	} else {
		memset(m->calls, 0, sizeof(m->calls));
		m->data[1] = m->data[2] = m->allowed = false;
		modem_network(m, 0);
	}
}

void
modem_hear(struct modem *m, const uint8_t *q, uint32_t n, uint64_t now)
{
	uint32_t what = n >= 12 ? rd16(q + 2) : 0xffff;
	uint8_t b[300] = { 0 };
	struct fault *f;

	m->now = now;
	if (n < 12 || q[0] != 0 || q[1] != 0 || rd16(q + 4) != n || rd32(q + 6) == 0 || q[10] != 0 || q[11] != 0) {
		wrong(m, what, "its head is not one");
		return;
	}
	if (length_of(what, n) != n) {
		wrong(m, what, length_of(what, n) == 0 ? "NEVER TO BE ASKED" : "not of its length");
		return;
	}
	m->asked[what & 0xfff]++;
	if (!m->talks) {
		return;
	}
	f = fault(m, what);
	if (f != NULL && f->kind == REFUSE) {
		reply(m, q, NULL, (uint8_t)f->value, NULL, 0, 20);
		return;
	}
	switch (what) {
	case 0x0000: hear_calls(m, q, f); return;
	case 0x0001: hear_dial(m, q, f, false); return;
	case 0x0004: hear_answer(m, q, f, false); return;
	case 0x0008: hear_hang_up(m, q, f, false); return;
	case 0x0100: hear_text(m, q, f, false); return;
	case 0x0108:
		memcpy(b, "\x07\x91\x21\x43\x65\x87\x09\xf1", 8);
		reply(m, q, f, 0, b, 13, 20);
		return;
	case 0x0102: case 0x0d1d:
		m->acks++;
		m->last_ack = rd32(q + 12);
		m->last_ack_reference = rd32(q + 17);
		if ((m->last_ack == 1) != (q[16] == 0)) {
			wrong(m, what, "yes and no at once");
		}
		break;
	case 0x0200: hear_card(m, q, f); return;
	case 0x0201: hear_pin(m, q, f); return;
	case 0x0600: hear_data(m, q, f); return;
	case 0x0602: {
		uint8_t list[1 + 2 * 292] = { 0 };
		uint32_t all = 1;

		for (uint8_t cid = 1; cid <= 2; cid++) {
			if (m->data[cid]) {
				item_body(m, cid, list + all);
				all += 292;
				list[0]++;
			}
		}
		reply(m, q, f, 0, list, all, 20);
		return;
	}
	case 0x0603:
		m->attach = q[12] == 1 && q[13] == 14 && q[0xf5] == 2 && q[0xf8] == q[0xda] &&
		    ((name_at(q + 16, "internet.test") && q[0xda] == 1) || (name_at(q + 16, "ims") && q[0xda] == 3));
		if (!m->attach) {
			wrong(m, what, "not an attach it takes");
		}
		break;
	case 0x0613:
		if (!name_at(q + 16, "internet.test") || q[0x75] != 1 || q[0x76] != 1 || q[0xe9] != 1 || rd32(q + 0xea) != 1) {
			wrong(m, what, "not a profile it takes");
		}
		break;
	case 0x0625: m->allowed = q[12] == 1; break;
	case 0x0700: b[0] = m->circuit ? m->reg : m->reg == 1 || m->reg == 5 ? 0 : m->reg; reply(m, q, f, 0, b, 42, 20); return;
	case 0x0701: packet_body(m, b); reply(m, q, f, 0, b, 42, 20); return;
	case 0x0702:
		memcpy(b, "00101#Test", 10);
		memcpy(b + 38, "Test Network", 12);
		reply(m, q, f, 0, b, 107, 20);
		return;
	case 0x0710:
		if (q[12] != 1) {
			wrong(m, what, "not allowed");
		}
		break;
	case 0x0748:
		if (q[12] != 0 || m->may_5g) {
			wrong(m, what, "5G switched on, or off without being asked to");
		}
		break;
	case 0x0800: hear_radio(m, q, f); return;
	case 0x0801: le32(b, m->radio ? 10 : 0); reply(m, q, f, 0, b, 4, 20); return;
	case 0x0900:
		le16(b, 1u << 2);
		le32(b + 2 + 4 * 16, 95);
		reply(m, q, f, 0, b, 150, 20);
		return;
	case 0x0a00:
		m->muted = rd32(q + 12) == 1;
		break;
	case 0x0d00: hear_dial(m, q, f, true); return;
	case 0x0d02: hear_answer(m, q, f, true); return;
	case 0x0d03: hear_hang_up(m, q, f, true); return;
	case 0x0d07: hear_menu(m, q, n); break;
	case 0x0d08: hear_bearer(m, q, n); break;
	case 0x0d0a:
		if (call_of(m, q[12]) == NULL || q[13] != 0 || q[14] < '#') {
			wrong(m, what, "a tone for no call");
		}
		break;
	case 0x0d1b: hear_text(m, q, f, true); return;
	case 0x0d39:
		m->ims_started = q[12] == 1 && q[13] == 1;
		break;
	default: break;
	}
	reply(m, q, f, 0, NULL, 0, 20);
}

void
modem_power_on(struct modem *m, uint64_t now)
{
	m->now = now;
	memset(m->out, 0, sizeof(m->out));
	memset(m->calls, 0, sizeof(m->calls));
	m->talks = true;
	m->radio = m->allowed = m->attach = m->ims_started = m->ims_menu = m->ims_menu2 = false;
	memset(m->data, 0, sizeof(m->data));
	m->reg = 0;
	m->app = m->pin[0] != 0 ? 2 : m->app;
	modem_say(m, 0x0803, NULL, 0, 200);
}
