/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_ril.h: the telephony conversation with the Pixel 10's modem: ready, version, radio, SIM, registration, operator,
 * signal, one data context. One question at a time: s5400_ril_say() gives the next, s5400_ril_heard() takes whatever the modem
 * says and decides what is asked after it. Plain C over bytes: no kernel. Host test: tools/modem/s5400-codec-test.sh.
 *
 *   u8 kind (0 asked, 1 answered, 2 said by itself), u8 0, u16 what, u16 length of all; then, asked and answered: u32 token,
 *   u8 error, u8 0, and from 12 on what belongs to it; said by itself: u16 0, and from 8 on.
 *
 * WHAT IS NOT KEPT. Several answers have the subscriber's or the card's numbers, or where the phone is (the cell), next to what
 * is read here. They are not copied, not returned and have no name here: a state, a technology, a level, the operator's public
 * code and the context's own addresses are all that leaves this file. Nothing here asks for an identity.
 *
 * WHAT IS NOT DONE. No PIN is ever sent (a wrong one counts). Texts and calls are not taken: a text the modem announces is not
 * acknowledged, so the network keeps it. NO EMERGENCY CALL CAN BE MADE with this.
 *
 * WHEN A PROGRAM HAS THE TELEPHONE (`follows`: hakios.s5400_user.h) only the version and "radio off" are asked here; the program's
 * questions have numbers from S5400_RIL_THEIRS on, and the answers to them are read here too, for the state.
 *
 * The facts are from a separate reader's page on the phone's own files (docs/pixel10-modem.md).
 */
#ifndef HAKIOS_S5400_RIL_H
#define HAKIOS_S5400_RIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define S5400_RIL_MOST          0xfbu           /* the longest question */
#define S5400_RIL_ANSWER_MS     30000
#define S5400_RIL_AGAIN_MS      10000           /* a context that did not come up is asked for again after this, */
#define S5400_RIL_TRIES         5u              /* ... this often */
#define S5400_RIL_CONTEXT       1u              /* its number: it has the first of the packet channels */
#define S5400_RIL_APN           101u
#define S5400_RIL_THEIRS        0x40000000u     /* questions' numbers from here on are a program's; those here count from 1 */

/* what is still to be asked, in this order */
enum {
	S5400_WANT_RADIO_OFF = 1u << 0, S5400_WANT_VERSION = 1u << 1, S5400_WANT_RADIO = 1u << 2, S5400_WANT_SIM = 1u << 3,
	S5400_WANT_ALLOW = 1u << 4, S5400_WANT_ATTACH = 1u << 5, S5400_WANT_VOICE = 1u << 6, S5400_WANT_PACKET = 1u << 7,
	S5400_WANT_OPERATOR = 1u << 8, S5400_WANT_SIGNAL = 1u << 9, S5400_WANT_CONTEXT = 1u << 10,
};
#define S5400_WANT_NETWORK      (S5400_WANT_VOICE | S5400_WANT_PACKET | S5400_WANT_OPERATOR)

enum { S5400_RIL_ASKED = 0, S5400_RIL_ANSWERED = 1, S5400_RIL_SAID = 2 };
enum {
	RIL_SMS_CAME = 0x010c, RIL_SIM = 0x0200, RIL_SIM_CHANGED = 0x0210, RIL_CONTEXT = 0x0600, RIL_ATTACH = 0x0603, RIL_CONTEXTS = 0x0604,
	RIL_VOICE = 0x0700, RIL_PACKET = 0x0701, RIL_OPERATOR = 0x0702, RIL_NETWORK_CHANGED = 0x070e, RIL_ALLOW = 0x0710,
	RIL_RADIO = 0x0800, RIL_RADIO_CHANGED = 0x0802, RIL_READY = 0x0803, RIL_RESET = 0x0804, RIL_RESTART = 0x0805,
	RIL_SIGNAL = 0x0900, RIL_VERSION = 0x0901, RIL_SIGNAL_CHANGED = 0x0906,
};

enum s5400_sim { S5400_SIM_UNKNOWN, S5400_SIM_NONE, S5400_SIM_BROKEN, S5400_SIM_LOCKED, S5400_SIM_READY };

struct s5400_ril {
	/* the driver's */
	bool may_radio;                         /* the radio may be switched on */
	bool follows;                           /* a program of user space asks; this listens */
	char apn[S5400_RIL_APN];                /* empty: no data context */
	/* the conversation */
	uint32_t want, token;
	uint16_t waiting;                       /* for the answer to this, 0: for none */
	uint64_t asked, again;                  /* milliseconds */
	uint32_t tries, silent, refused, last_error, texts;
	/* what the modem has said */
	bool ready, radio;
	uint8_t sim;                            /* enum s5400_sim */
	uint8_t registered;                     /* the packet side's: 0 no, 1 home, 2 searching, 3 denied, 4 unknown, 5 roaming */
	uint8_t tech;                           /* 14 LTE, 21 5G ... */
	int32_t dbm;                            /* 0: not known */
	char oper[8];
	char version[33];
	bool context;                           /* up, with the addresses below */
	uint8_t ip4[4], dns4[2][4];
	uint32_t mtu;
	uint32_t moves;                         /* counts changes */
};

/* the modem starts anew: what the driver allowed stays */
static inline void
s5400_ril_restart(struct s5400_ril *r)
{
	struct s5400_ril kept = { .may_radio = r->may_radio, .follows = r->follows, .moves = r->moves + 1, .token = r->token };

	memcpy(kept.apn, r->apn, sizeof(kept.apn));
	*r = kept;
}

static inline uint32_t
s5400_ril_word(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the start of both context questions: which, over what, the name */
static inline void
s5400_ril_apn(const struct s5400_ril *r, uint8_t *out)
{
	out[12] = S5400_RIL_CONTEXT;
	out[13] = r->tech == 0 ? 14 : r->tech;
	out[15] = 2;                                    /* the default connection's name */
	memcpy(out + 16, r->apn, strlen(r->apn));       /* (shorter than its place: the driver sees to that) */
	out[218] = 1;                                   /* IPv4: what pdp_ip0 carries */
}

/* the next question and its length, or 0: nothing to ask now */
static inline uint32_t
s5400_ril_say(struct s5400_ril *r, uint64_t now, uint8_t out[S5400_RIL_MOST])
{
	static const struct {
		uint32_t want;
		uint16_t what, length;
	} say[] = {
		{ S5400_WANT_RADIO_OFF, RIL_RADIO, 18 }, { S5400_WANT_VERSION, RIL_VERSION, 13 }, { S5400_WANT_RADIO, RIL_RADIO, 18 },
		{ S5400_WANT_SIM, RIL_SIM, 12 }, { S5400_WANT_ALLOW, RIL_ALLOW, 13 }, { S5400_WANT_ATTACH, RIL_ATTACH, 0xfb },
		{ S5400_WANT_VOICE, RIL_VOICE, 12 }, { S5400_WANT_PACKET, RIL_PACKET, 12 }, { S5400_WANT_OPERATOR, RIL_OPERATOR, 12 },
		{ S5400_WANT_SIGNAL, RIL_SIGNAL, 12 }, { S5400_WANT_CONTEXT, RIL_CONTEXT, 0xf6 },
	};

	if (!r->ready) {
		return 0;
	}
	if (r->waiting != 0) {
		if (now - r->asked < S5400_RIL_ANSWER_MS) {
			return 0;
		}
		r->waiting = 0;                         /* (an answer that comes later has another token) */
		r->silent++;
	}
	for (uint32_t i = 0; i < sizeof(say) / sizeof(say[0]); i++) {
		if ((r->want & say[i].want) == 0 || (say[i].want == S5400_WANT_CONTEXT && now < r->again) ||
		    (say[i].want == S5400_WANT_RADIO && !r->may_radio) ||
		    (r->follows && (say[i].want & (S5400_WANT_RADIO_OFF | S5400_WANT_VERSION)) == 0)) {
			continue;
		}
		r->want &= ~say[i].want;
		r->waiting = say[i].what;
		r->asked = now;
		r->token++;
		memset(out, 0, S5400_RIL_MOST);
		out[2] = (uint8_t)say[i].what;
		out[3] = (uint8_t)(say[i].what >> 8);
		out[4] = (uint8_t)say[i].length;
		for (uint32_t b = 0; b < 4; b++) {
			out[6 + b] = (uint8_t)(r->token >> 8 * b);
		}
		switch (say[i].want) {
		case S5400_WANT_RADIO_OFF:
			out[12] = 1;
			break;
		case S5400_WANT_RADIO:
			out[12] = 2;
			break;
		case S5400_WANT_VERSION:
			out[12] = 0xff;
			break;
		case S5400_WANT_ALLOW:
			out[12] = 1;
			break;
		case S5400_WANT_ATTACH:
		case S5400_WANT_CONTEXT:
			s5400_ril_apn(r, out);
			out[0xf8] = say[i].want == S5400_WANT_ATTACH ? 1 : 0;   /* (the same when roaming) */
			r->tries += say[i].want == S5400_WANT_CONTEXT;
			break;
		default:
			break;
		}
		return say[i].length;
	}
	return 0;
}

static inline bool
s5400_ril_is_registered(const struct s5400_ril *r)
{
	return r->registered == 1 || r->registered == 5;
}

/* one of the modem's data contexts, `item` of n bytes; ours alone is looked at */
static inline void
s5400_ril_context(struct s5400_ril *r, const uint8_t *item, uint32_t n)
{
	static const uint8_t none[4];
	bool up = item[0] == 0 && item[1] == 0 && (item[3] == 1 || item[3] == 2) && (item[4] & 1) != 0 && memcmp(item + 5, none, 4) != 0;

	r->context = up;
	if (up) {
		memcpy(r->ip4, item + 5, 4);
		memcpy(r->dns4[0], item + 26, 4);
		memcpy(r->dns4[1], item + 46, 4);
		r->mtu = n >= 131 ? s5400_ril_word(item + 127) : 0;
		r->tries = 0;
	} else {
		memset(r->ip4, 0, sizeof(r->ip4));
		memset(r->dns4, 0, sizeof(r->dns4));
	}
}

/* a context is wanted again, later and not for ever; at home alone: nothing here asks for data abroad */
static inline void
s5400_ril_context_again(struct s5400_ril *r, uint64_t now)
{
	if (r->apn[0] != 0 && r->sim == S5400_SIM_READY && r->registered == 1 && !r->context && r->waiting != RIL_CONTEXT &&
	    r->tries < S5400_RIL_TRIES && (r->want & S5400_WANT_CONTEXT) == 0) {
		r->want |= S5400_WANT_CONTEXT;
		r->again = r->tries == 0 ? now : now + S5400_RIL_AGAIN_MS;
	}
}

/* the signal's levels after their mask: 5G's, else LTE's; minus dBm as a positive number */
static inline void
s5400_ril_levels(struct s5400_ril *r, const uint8_t *p, uint32_t n)
{
	static const struct {
		uint16_t mask;
		uint8_t number;
	} systems[] = { { 1u << 6, 22 }, { 1u << 2 | 1u << 7, 16 } };
	uint32_t mask = n >= 2 ? (uint32_t)(p[0] | p[1] << 8) : 0;

	r->dbm = 0;
	for (uint32_t i = 0; i < 2 && r->dbm == 0; i++) {
		uint32_t at = 2 + 4 * systems[i].number;

		if ((mask & systems[i].mask) != 0 && at + 4 <= n) {
			uint32_t level = s5400_ril_word(p + at);

			r->dbm = level > 0 && level < 200 ? -(int32_t)level : 0;
		}
	}
}

static inline void
s5400_ril_card(struct s5400_ril *r, const uint8_t *m, uint32_t n)
{
	r->sim = m[12] == 0 ? S5400_SIM_NONE : m[12] == 1 || m[12] == 3 ? S5400_SIM_UNKNOWN : S5400_SIM_BROKEN;
	for (uint32_t i = 0; r->sim != S5400_SIM_NONE && r->sim != S5400_SIM_BROKEN && i < m[14] && 15 + 63 * i + 2 <= n; i++) {
		uint8_t type = m[15 + 63 * i], state = m[15 + 63 * i + 1];

		if ((type == 1 || type == 2) && r->sim != S5400_SIM_READY) {
			r->sim = state == 5 ? S5400_SIM_READY : state >= 2 && state <= 4 ? S5400_SIM_LOCKED : r->sim;
		}
	}
}

/* an answer that was asked for, without error: p from 12 on */
static inline void
s5400_ril_answer(struct s5400_ril *r, uint16_t what, const uint8_t *m, uint32_t n, uint64_t now)
{
	if (what == RIL_VERSION && n > 13) {
		uint32_t k = n - 13 < 32 ? n - 13 : 32;

		memset(r->version, 0, sizeof(r->version));
		for (uint32_t i = 0; i < k && m[13 + i] > 0x20 && m[13 + i] < 0x7f; i++) {
			r->version[i] = (char)m[13 + i];
		}
	} else if (what == RIL_SIM && n >= 15) {
		uint8_t was = r->sim;

		s5400_ril_card(r, m, n);
		if (r->sim == S5400_SIM_READY && was != S5400_SIM_READY) {
			r->want |= S5400_WANT_NETWORK | S5400_WANT_SIGNAL;
			if (r->apn[0] != 0) {
				r->want |= S5400_WANT_ALLOW | S5400_WANT_ATTACH;
			}
		}
	} else if (what == RIL_PACKET && n >= 16) {
		uint8_t was = r->registered;

		r->registered = m[12] >= 10 ? (uint8_t)(m[12] - 10) : m[12];
		r->tries = r->registered != was ? 0 : r->tries;
		r->tech = s5400_ril_is_registered(r) ? m[15] : 0;
	} else if (what == RIL_OPERATOR && n >= 18) {
		memset(r->oper, 0, sizeof(r->oper));
		for (uint32_t i = 0; i < 6 && m[12 + i] >= '0' && m[12 + i] <= '9'; i++) {
			r->oper[i] = (char)m[12 + i];
		}
	} else if (what == RIL_SIGNAL && n > 14) {
		s5400_ril_levels(r, m + 12, n - 12);
	} else if (what == RIL_CONTEXT && n >= 12 + 50 && m[14] == S5400_RIL_CONTEXT) {
		s5400_ril_context(r, m + 12, n - 12);
	}
	s5400_ril_context_again(r, now);
}

/* what the modem says, whole; false: nothing this knows, or not a message */
static inline bool
s5400_ril_heard(struct s5400_ril *r, const uint8_t *m, uint32_t n, uint64_t now)
{
	uint16_t what;
	uint32_t length;

	if (n < 8 || (length = (uint32_t)(m[4] | m[5] << 8)) > n || length < 8) {
		return false;
	}
	n = length;
	what = (uint16_t)(m[2] | m[3] << 8);
	if (m[0] == S5400_RIL_ANSWERED) {
		bool ours = n >= 12 && r->waiting == what && s5400_ril_word(m + 6) == r->token;

		if (!ours && (n < 12 || !r->follows || s5400_ril_word(m + 6) < S5400_RIL_THEIRS)) {
			return false;
		}
		r->waiting = ours ? 0 : r->waiting;
		if (m[10] != 0) {
			r->refused++;
			r->last_error = (uint32_t)what << 8 | m[10];
			if (what == RIL_SIM) {
				r->sim = m[10] == 11 ? S5400_SIM_NONE : S5400_SIM_BROKEN;
			}
			s5400_ril_context_again(r, now);
		} else {
			s5400_ril_answer(r, what, m, n, now);
		}
		r->moves++;
		return true;
	}
	if (m[0] != S5400_RIL_SAID) {
		return false;
	}
	switch (what) {
	case RIL_READY:
		r->ready = true;
		r->want |= S5400_WANT_VERSION | S5400_WANT_RADIO;
		break;
	case RIL_RESET:
	case RIL_RESTART:
		s5400_ril_restart(r);
		break;
	case RIL_RADIO_CHANGED:
		if (n < 12) {
			return false;
		}
		r->radio = s5400_ril_word(m + 8) == 2;
		if (r->radio) {
			r->want |= S5400_WANT_SIM | S5400_WANT_NETWORK;
		} else {
			r->registered = 0;
			r->context = false;
		}
		break;
	case RIL_SIM_CHANGED:
		r->want |= S5400_WANT_SIM;
		break;
	case RIL_NETWORK_CHANGED:
		r->want |= S5400_WANT_NETWORK;
		break;
	case RIL_SIGNAL_CHANGED:
		s5400_ril_levels(r, m + 8, n - 8);
		break;
	case RIL_CONTEXTS: {
		uint32_t count = n > 8 ? m[8] : 0, size = count == 0 ? 0 : (n - 9) / count;
		bool there = false;

		for (uint32_t i = 0; size >= 50 && i < count; i++) {
			const uint8_t *item = m + 9 + i * size;

			if (item[2] == S5400_RIL_CONTEXT) {
				s5400_ril_context(r, item, size);
				there = true;
			}
		}
		if (!there) {
			r->context = false;
		}
		s5400_ril_context_again(r, now);
		break;
	}
	case RIL_SMS_CAME:
		r->texts++;
		break;
	default:
		return false;
	}
	r->moves++;
	return true;
}

#endif /* HAKIOS_S5400_RIL_H */
