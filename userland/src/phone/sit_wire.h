/* SPDX-License-Identifier: MIT-0 */
/*
 * sit_wire.h: the messages of a Pixel's Samsung modem ("SIT"), byte for byte: how each question is laid out and where each answer
 * has what. Plain C over bytes. The conversation is sit_client.c; what is below a message (frames, queues) is the kernel's.
 * Host test: tools/phone-test.sh.
 *
 *   u8 kind (0 asked, 1 answered, 2 said by itself), u8 0, u16 what, u16 length of all; then, asked and answered: u32 token,
 *   u8 error, u8 0, and from 12 on what belongs to it; said by itself: u16 0, and from 8 on.
 *
 * Offsets below are from the start of the message, as in the sources. A longer message is a newer form of the same: what is
 * known is read, the rest is left alone.
 *
 * Sources: the ids, the header and groups 01 to 09 from a separate reader's page on the phone's own files (libsitril.so,
 * vendor.radio.protocol.sit.*; none of them opened by who wrote this). The calls and texts over the network's IMS (group 0d),
 * the 983-byte form of a data context, the attach and profile forms and the order of the start-up from omamobile-modem-sit
 * (github.com/omamobile/omamobile, MIT, Copyright (c) 2026 the omamobile authors; NOTICE), where they worked on a Pixel 7 Pro
 * and a Pixel 9a: NOT YET ON A PIXEL 10.
 */
#ifndef SCION_SIT_WIRE_H
#define SCION_SIT_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { SIT_ASKED = 0, SIT_ANSWERED = 1, SIT_SAID = 2 };

enum sit_what {
	SIT_CALLS = 0x0000, SIT_DIAL = 0x0001, SIT_ANSWER = 0x0004, SIT_HANG_UP = 0x0008, SIT_CALLS_CHANGED = 0x0009, SIT_RING = 0x000a,
	SIT_TEXT = 0x0100, SIT_TEXT_ACK = 0x0102, SIT_TEXT_CENTRE = 0x0108, SIT_TEXT_CAME = 0x010c, SIT_REPORT_CAME = 0x010d,
	SIT_SIM = 0x0200, SIT_PIN = 0x0201, SIT_SIM_CHANGED = 0x0210,
	SIT_DATA = 0x0600, SIT_DATA_END = 0x0601, SIT_DATA_LIST = 0x0602, SIT_ATTACH = 0x0603, SIT_DATA_CHANGED = 0x0604,
	SIT_PROFILE = 0x0613, SIT_ALLOW_DATA = 0x0625,
	SIT_REG_VOICE = 0x0700, SIT_REG_PACKET = 0x0701, SIT_OPERATOR = 0x0702, SIT_NETWORK_CHANGED = 0x070e, SIT_ALLOW_PACKET = 0x0710,
	SIT_5G_MODE = 0x0748,
	SIT_RADIO = 0x0800, SIT_RADIO_STATE = 0x0801, SIT_RADIO_CHANGED = 0x0802, SIT_READY = 0x0803, SIT_RESET = 0x0804,
	SIT_RESTARTED = 0x0805,
	SIT_SIGNAL = 0x0900, SIT_SIGNAL_CHANGED = 0x0906,
	SIT_IMS_DIAL = 0x0d00, SIT_IMS_RING = 0x0d01, SIT_IMS_ANSWER = 0x0d02, SIT_IMS_HANG_UP = 0x0d03, SIT_IMS_CALL = 0x0d04,
	SIT_IMS_REG = 0x0d05, SIT_IMS_MENU = 0x0d07, SIT_IMS_BEARER = 0x0d08, SIT_IMS_TONE = 0x0d0a, SIT_IMS_TEXT = 0x0d1b,
	SIT_IMS_TEXT_ACK = 0x0d1d, SIT_IMS_TEXT_CAME = 0x0d1e, SIT_IMS_REPORT_CAME = 0x0d20, SIT_IMS_BEARER_END = 0x0d38,
	SIT_IMS_START = 0x0d39,
};

/* errors of an answer that mean something here; the rest are "no" */
enum { SIT_E_WRONG_PIN = 3, SIT_E_UNSUPPORTED = 6, SIT_E_NO_SIM = 11 };

#define SIT_HEAD                12u             /* before what a question or an answer has */
#define SIT_SAID_HEAD           8u              /* before what the modem says by itself has */
#define SIT_QUESTION            983u            /* the longest question */
#define SIT_APN                 100u
#define SIT_CENTRE              13u             /* a service centre's address: its length, then 12 bytes */
#define SIT_AID                 16u
#define SIT_NUMBER              82u             /* the longest number a circuit call can have */

/*
 * Every question this client may ask. Nothing else goes out, whatever asks for it: the modem also takes orders that change its
 * non-volatile memory, its identity, what card it accepts, or start it over, and none of them has a name in this file.
 */
static inline bool
sit_may_ask(uint16_t what)
{
	static const uint16_t may[] = {
		SIT_CALLS, SIT_DIAL, SIT_ANSWER, SIT_HANG_UP, SIT_TEXT, SIT_TEXT_ACK, SIT_TEXT_CENTRE, SIT_SIM, SIT_PIN, SIT_DATA, SIT_DATA_END,
		SIT_DATA_LIST, SIT_ATTACH, SIT_PROFILE, SIT_ALLOW_DATA, SIT_REG_VOICE, SIT_REG_PACKET, SIT_OPERATOR, SIT_ALLOW_PACKET, SIT_5G_MODE,
		SIT_RADIO, SIT_RADIO_STATE, SIT_SIGNAL, SIT_IMS_DIAL, SIT_IMS_ANSWER, SIT_IMS_HANG_UP, SIT_IMS_MENU, SIT_IMS_BEARER, SIT_IMS_TONE,
		SIT_IMS_TEXT, SIT_IMS_TEXT_ACK, SIT_IMS_BEARER_END, SIT_IMS_START,
	};

	for (size_t i = 0; i < sizeof(may) / sizeof(may[0]); i++) {
		if (may[i] == what) {
			return true;
		}
	}
	return false;
}

static inline uint16_t
sit_get16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t
sit_get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline void
sit_set16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline void
sit_set32(uint8_t *p, uint32_t v)
{
	sit_set16(p, v);
	sit_set16(p + 2, v >> 16);
}

struct sit_message {
	uint8_t kind, error;
	uint16_t what;
	uint32_t token;
	const uint8_t *m;                       /* the whole message */
	uint32_t n;                             /* what it says its length is */
};

/* false: not a message, or shorter than it says. What is behind its end (padding) does not belong to it */
static inline bool
sit_parse(const uint8_t *m, uint32_t n, struct sit_message *out)
{
	uint32_t length = n >= SIT_SAID_HEAD ? sit_get16(m + 4) : 0;

	if (length < SIT_SAID_HEAD || length > n || (m[0] != SIT_ANSWERED && m[0] != SIT_SAID) || (m[0] == SIT_ANSWERED && length < SIT_HEAD)) {
		return false;
	}
	*out = (struct sit_message){ .kind = m[0], .what = sit_get16(m + 2), .m = m, .n = length };
	if (m[0] == SIT_ANSWERED) {
		out->token = sit_get32(m + 6);
		out->error = m[10];
	}
	return true;
}

/* a question's head; what belongs to it is in place already, from SIT_HEAD on */
static inline void
sit_head(uint8_t *q, uint16_t what, uint32_t n, uint32_t token)
{
	q[0] = SIT_ASKED;
	q[1] = 0;
	sit_set16(q + 2, what);
	sit_set16(q + 4, n);
	sit_set32(q + 6, token);
	q[10] = q[11] = 0;
}

/* ---- the card ---- */

struct sit_card {
	uint8_t card;                           /* 0 none, 1 or 3 there, 2 broken, 4 restricted */
	uint8_t app;                            /* 0 not known, 1 found, 2 PIN, 3 PUK, 4 locked by an operator, 5 ready */
	int8_t pin_tries, puk_tries;
	uint8_t aid_length, aid[SIT_AID];       /* which program on the card takes the PIN: sent back with it, never shown */
};

/* The first subscriber program (USIM, else SIM). What comes after the list names the card and is not looked at */
static inline bool
sit_read_card(const struct sit_message *a, struct sit_card *c)
{
	const uint8_t *found = NULL;

	*c = (struct sit_card){ .pin_tries = -1, .puk_tries = -1 };
	if (a->n < 15 || a->m[14] > 8 || (a->n < 15u + 63u * a->m[14])) {
		return false;
	}
	c->card = a->m[12];
	for (uint32_t i = 0; i < a->m[14]; i++) {
		const uint8_t *app = a->m + 15 + 63 * i;

		if (app[0] == 2 || (app[0] == 1 && found == NULL)) {
			found = app;
			if (app[0] == 2) {
				break;
			}
		}
	}
	if (found != NULL) {
		c->app = found[1];
		c->pin_tries = (int8_t)(found[59] < 100 ? found[59] : -1);
		c->puk_tries = (int8_t)(found[60] < 100 ? found[60] : -1);
		c->aid_length = found[3] <= SIT_AID ? found[3] : 0;
		memcpy(c->aid, found + 4, c->aid_length);
	}
	return true;
}

/* 38 bytes. The caller has checked the digits: every wrong one counts */
static inline uint32_t
sit_put_pin(uint8_t *q, const char *digits, const struct sit_card *c)
{
	size_t n = strlen(digits);

	memset(q, 0, 38);
	q[12] = (uint8_t)n;
	memcpy(q + 13, digits, n <= 8 ? n : 8);
	q[21] = c->aid_length;
	memcpy(q + 22, c->aid, SIT_AID);
	return 38;
}

/* ---- network ---- */

/* the levels after their mask: `number` counts u32 values. 0: that system says nothing */
static inline uint32_t
sit_level(const uint8_t *p, uint32_t n, uint16_t systems, uint32_t number)
{
	uint32_t at = 2 + 4 * number;

	return n >= 2 && (sit_get16(p) & systems) != 0 && at + 4 <= n ? sit_get32(p + at) : 0;
}

struct sit_levels {
	int gsm, umts, lte, nr;                 /* dBm, 0 not known */
};

static inline void
sit_read_levels(const uint8_t *p, uint32_t n, struct sit_levels *l)
{
	uint32_t gsm = sit_level(p, n, 1u << 0, 0), umts = sit_level(p, n, 1u << 1, 5);
	uint32_t lte = sit_level(p, n, 1u << 2 | 1u << 7, 16), nr = sit_level(p, n, 1u << 6, 22);

	/* (GSM's is Android's 0 to 31, the others minus dBm as a positive number, in the range each can have) */
	l->gsm = gsm > 0 && gsm <= 31 ? -113 + 2 * (int)gsm : 0;
	l->umts = umts >= 24 && umts <= 120 ? -(int)umts : 0;
	l->lte = lte >= 44 && lte <= 140 ? -(int)lte : 0;
	l->nr = nr >= 44 && nr <= 140 ? -(int)nr : 0;
}

/* ---- data ---- */

enum { SIT_IP4 = 1, SIT_IP6 = 2, SIT_IP46 = 3 };

/* an access point's name as operators write them: letters, digits, '-', '.' between them */
static inline bool
sit_apn_ok(const char *apn)
{
	size_t n = strlen(apn);

	if (n == 0 || n >= SIT_APN || apn[0] == '.' || apn[n - 1] == '.') {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		char c = apn[i];

		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || (c == '.' && apn[i + 1] != '.'))) {
			return false;
		}
	}
	return true;
}

struct sit_context {
	uint8_t cid, tech, ip;
	bool ims;
	const char *apn;
};

/* 983 bytes, the form the phone's own software sends (its newest). No user, no password, no slice, no session number */
static inline uint32_t
sit_put_data(uint8_t *q, const struct sit_context *x)
{
	memset(q, 0, 983);
	q[12] = x->cid;
	q[13] = x->tech;
	q[15] = x->ims ? 1 : 0;
	memcpy(q + 16, x->apn, strlen(x->apn));
	q[0xda] = x->ip;
	q[0xdb] = x->ims ? x->ip : 0;                   /* the IMS servers' addresses are wanted, of these kinds */
	sit_set32(q + 0xf1, x->ims ? 0x40 : 1);         /* what the access point is for, Android's bits */
	q[0xf5] = 2;                                    /* which form this is */
	sit_set32(q + 0xfc, 0xffffffff);
	sit_set32(q + 0x101, 0xffffffff);
	q[0x105] = 1;
	return 983;
}

/* 251 bytes: what the first attach to LTE is made with. On a Pixel 9a a context was refused (36) without it */
static inline uint32_t
sit_put_attach(uint8_t *q, const char *apn, uint8_t ip)
{
	memset(q, 0, 251);
	q[12] = 1;
	q[13] = 14;
	memcpy(q + 16, apn, strlen(apn));
	q[0xda] = ip;
	q[0xf5] = 2;
	q[0xf8] = ip;                                   /* ... and abroad */
	return 251;
}

/* 246 bytes: the default data profile */
static inline uint32_t
sit_put_profile(uint8_t *q, const char *apn, uint8_t ip)
{
	memset(q, 0, 246);
	memcpy(q + 16, apn, strlen(apn));
	q[0x75] = q[0x76] = ip;
	q[0xe9] = 1;
	sit_set32(q + 0xea, 1);
	return 246;
}

#define SIT_ITEM                132u            /* the shortest form of a data context's item */

/* An answer with one item, or a list of them after their count: how long each is, 0 if the list makes no sense */
static inline uint32_t
sit_item_size(uint32_t bytes, uint32_t count)
{
	return count == 0 || count > 15 || bytes % count != 0 || bytes / count < SIT_ITEM ? 0 : bytes / count;
}

static inline bool
sit_any(const uint8_t *p, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		if (p[i] != 0) {
			return true;
		}
	}
	return false;
}

static inline bool
sit_item_up(const uint8_t *item)
{
	return sit_get16(item) == 0 && (item[3] == 1 || item[3] == 2) &&
	       (((item[4] & SIT_IP4) != 0 && sit_any(item + 5, 4)) || ((item[4] & SIT_IP6) != 0 && sit_any(item + 9, 16)));
}

/* the IMS servers' addresses in an item: up to three of the family; more of them follow in the longer forms */
static inline uint32_t
sit_item_servers(const uint8_t *item, uint32_t n, bool six, uint8_t out[3][16])
{
	uint32_t size = six ? 16 : 4, count = 0;
	uint8_t family = six ? SIT_IP6 : SIT_IP4;

	for (uint32_t i = 0; i < 8 && count < 3; i++) {
		uint32_t at = i < 3 ? (six ? 0x4fu : 0x43u) + size * i : (six ? 0x9au : 0x86u) + size * (i - 3);
		bool known = i < 3 ? (item[0x42] & family) != 0 : n >= 234 && item[0x84] >= 2;
		bool again = false;

		if (!known || !sit_any(item + at, size)) {
			continue;
		}
		for (uint32_t k = 0; k < count; k++) {
			again = again || memcmp(out[k], item + at, size) == 0;
		}
		if (!again) {
			memcpy(out[count++], item + at, size);
		}
	}
	return count;
}

/* ---- IMS: calls and texts over LTE and 5G, made by the modem's own IMS software ---- */

/* its settings: five numbers it wants, and four names it puts into its messages to the network; `who` says what it is */
static inline uint32_t
sit_put_ims_menu(uint8_t *q)
{
	static const uint16_t numbers[] = { 523, 527, 529, 531, 533 };
	static const struct {
		uint16_t tag;
		const char *text;
	} names[] = { { 772, "Google" }, { 773, "Pixel 10" }, { 775, "Scion" }, { 776, "XNU" }, { 519, "Google Pixel 10 / Scion" } };
	uint32_t at = SIT_HEAD + 3;

	for (uint32_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++, at += 6) {
		sit_set16(q + at, numbers[i]);
		sit_set32(q + at + 2, 30);
	}
	for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		uint32_t n = (uint32_t)strlen(names[i].text);

		sit_set16(q + at, names[i].tag);
		memcpy(q + at + 2, names[i].text, n);
		memcpy(q + at + 2 + n, "##", 2);
		at += n + 4;
	}
	q[SIT_HEAD] = 0;
	sit_set16(q + SIT_HEAD + 1, at - SIT_HEAD - 3);
	return at;
}

/* ... and the one that has to be there before the first bearer after the card is read */
static inline uint32_t
sit_put_ims_menu2(uint8_t *q)
{
	q[SIT_HEAD] = 0;
	sit_set16(q + SIT_HEAD + 1, 6);
	sit_set16(q + SIT_HEAD + 3, 777);
	sit_set32(q + SIT_HEAD + 5, 1);
	return SIT_HEAD + 9;
}

/* The IMS context told to the IMS software. 0: the item has no address or no server, and it cannot register with it */
static inline uint32_t
sit_put_ims_bearer(uint8_t *q, const uint8_t *item, uint32_t n)
{
	bool has4 = (item[4] & SIT_IP4) != 0 && sit_any(item + 5, 4), has6 = (item[4] & SIT_IP6) != 0 && sit_any(item + 9, 16);
	uint8_t four[3][16], six[3][16];
	uint32_t fours = has4 ? sit_item_servers(item, n, false, four) : 0, sixes = has6 ? sit_item_servers(item, n, true, six) : 0;
	uint32_t at = SIT_HEAD;

	if (fours + sixes == 0) {
		return 0;
	}
	memset(q, 0, SIT_QUESTION);
	q[at++] = 2;                                    /* IMS */
	q[at++] = (uint8_t)((has4 ? 1 : 0) | (has6 ? 2 : 0));
	memcpy(q + at, item + 5, has4 ? 4 : 0);
	memcpy(q + at + 4, item + 9, has6 ? 16 : 0);
	at += 20;
	q[at] = 17;
	q[at + 3] = 1;                                  /* a new one */
	sit_set16(q + at + 6, 35);                      /* voice, texts, mobile */
	q[at + 10] = 1;
	at += 11 + 6;
	q[at++] = (uint8_t)fours;
	for (uint32_t i = 0; i < fours; i++, at += 4) {
		memcpy(q + at, four[i], 4);
	}
	q[at++] = (uint8_t)sixes;
	for (uint32_t i = 0; i < sixes; i++, at += 16) {
		memcpy(q + at, six[i], 16);
	}
	for (uint32_t i = 0; i < 2; i++, at += 20) {    /* two name servers, each in both kinds */
		memcpy(q + at, item + 26 + 20 * i, has4 ? 4 : 0);
		memcpy(q + at + 4, item + 30 + 20 * i, has6 ? 16 : 0);
	}
	at += 80;                                       /* (what only Wi-Fi calling has) */
	sit_set16(q + at, 12);
	sit_set16(q + at + 2, 1);
	sit_set16(q + at + 4, 8);
	return at + 2 + 12 + 488;
}

struct sit_ims_reg {
	bool registered, voice, texts;
	uint16_t status;
};

/* what comes after these 20 bytes is the subscriber's address: not looked at */
static inline bool
sit_read_ims_reg(const struct sit_message *s, struct sit_ims_reg *r)
{
	if (s->n < 20 || s->m[8] < 1 || s->m[8] > 3) {
		return false;                           /* (states 4 and up are other registrations: emergency, RCS) */
	}
	r->registered = s->m[8] == 2;
	r->voice = r->registered && (s->m[9] & 1) != 0;
	r->texts = r->registered && (s->m[9] & 2) != 0;
	r->status = sit_get16(s->m + 14);
	return true;
}

/* ---- calls ---- */

/* over IMS: 691 bytes; a voice call, the own number shown as the subscriber has it */
static inline uint32_t
sit_put_ims_dial(uint8_t *q, const char *number)
{
	uint32_t n = (uint32_t)strlen(number);

	memset(q, 0, 691);
	sit_set16(q + 12, 1);
	sit_set16(q + 15, n);
	memcpy(q + 17, number, n);
	return 691;
}

/* a circuit call: 104 bytes */
static inline uint32_t
sit_put_dial(uint8_t *q, const char *number)
{
	uint32_t n = (uint32_t)strlen(number);

	memset(q, 0, 104);
	q[12] = 1;
	q[14] = (uint8_t)n;
	memcpy(q + 15, number, n);
	q[97] = number[0] == '+' ? 0x10 : 0x20;
	q[98] = 1;
	return 104;
}

struct sit_call {
	uint8_t id, state;                      /* 0 active, 1 held, 2 dialling, 3 it rings there, 4 it rings here, 5 waiting, 6 ended */
	bool voice, incoming;
	uint8_t cause;                          /* of its end: 16 normal */
	const uint8_t *number;                  /* not a text: `digits` long, and as the network says it */
	uint32_t digits;
};

static inline bool
sit_read_ims_ring(const struct sit_message *s, struct sit_call *c)
{
	uint32_t n = s->n >= 13 ? sit_get16(s->m + 11) : 0;

	if (s->n < 13 || n > 513 || s->n < 13 + n) {
		return false;
	}
	*c = (struct sit_call){ .id = s->m[10], .state = 4, .voice = sit_get16(s->m + 8) == 1, .incoming = true, .number = s->m + 13, .digits = n };
	return true;
}

static inline bool
sit_read_ims_call(const struct sit_message *s, struct sit_call *c)
{
	/* what the phone's software calls 7 and 8 are held and active again */
	static const uint8_t state[] = { 0, 1, 2, 3, 4, 5, 6, 1, 0 };

	if (s->n < 19 || s->m[11] >= sizeof(state)) {
		return false;
	}
	*c = (struct sit_call){ .id = s->m[10], .state = state[s->m[11]], .voice = sit_get16(s->m + 8) == 1, .cause = s->m[15] };
	return true;
}

/* how many calls the list has, and how long one is; false: it makes no sense */
static inline bool
sit_read_calls(const struct sit_message *a, uint32_t *count, uint32_t *size)
{
	if (a->n < 16 || (*count = sit_get32(a->m + 12)) > 16) {
		return false;
	}
	*size = *count == 0 ? 0 : (a->n - 16) / *count;
	return *count == 0 || ((a->n - 16) % *count == 0 && *size >= 0x61);
}

static inline bool
sit_read_call(const uint8_t *item, struct sit_call *c)
{
	if (item[0] > 5 || item[1] == 0 || item[2] != 0 || item[14] > SIT_NUMBER) {
		return false;
	}
	*c = (struct sit_call){ .id = item[1], .state = item[0], .voice = item[12] != 3, .incoming = item[10] == 1, .number = item + 15,
		.digits = item[14] };
	return true;
}

/* ---- texts ---- */

/* over IMS: 272 bytes, with the service centre the card names; else 271, for which it may be left to the modem (NULL) */
static inline uint32_t
sit_put_text(uint8_t *q, bool ims, const uint8_t centre[SIT_CENTRE], const uint8_t *tpdu, uint32_t n)
{
	uint32_t at = ims ? 12 : 13, all = ims ? 272 : 271;

	memset(q, 0, all);
	if (centre != NULL) {
		memcpy(q + at, centre, SIT_CENTRE);
	} else {
		q[at] = 1;
	}
	q[at + SIT_CENTRE] = (uint8_t)n;
	memcpy(q + at + SIT_CENTRE + 1, tpdu, n);
	return all;
}

/* 21 bytes: a text is kept (or not: the cause is "no memory", and the network tries again later) */
static inline uint32_t
sit_put_text_ack(uint8_t *q, bool kept, uint8_t reference)
{
	memset(q + SIT_HEAD, 0, 9);
	sit_set32(q + 12, kept ? 1 : 0);
	q[16] = kept ? 0 : 0xd3;
	sit_set32(q + 17, reference);
	return 21;
}

#endif /* SCION_SIT_WIRE_H */
