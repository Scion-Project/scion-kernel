/* SPDX-License-Identifier: MIT-0 */
/*
 * phone.h: a phone as iOS's side needs it - its SIM, its network, its calls, its texts, its data - whatever modem does the work.
 * Above it: scion-phoned (phone_service.h), the library in callservicesd and imagent. Below it: one back end per kind of modem
 * (sit_client.h the Pixel 10's; the Galaxy S9's Samsung IPC is to be the second). docs/pixel10-cellular.md. Plain C: no system
 * call, no clock, no memory asked for. Host test: tools/phone-test.sh.
 *
 * WHAT MAY BE LOGGED: states, numbers of messages, counts, error codes. NEVER a phone number, a text, a PIN, an address, a cell,
 * or anything that names the card, the subscriber or the modem. A back end does not ask the modem for an identity at all.
 */
#ifndef SCION_PHONE_H
#define SCION_PHONE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PHONE_NUMBER            48u             /* a number with its '+' and the 0 at its end */
#define PHONE_CALLS             6u
#define PHONE_TPDU              176u            /* a text's bytes on the air: 3GPP TS 23.040 allows 164, and some more is refused */

enum phone_power { PHONE_NO_MODEM, PHONE_STARTING, PHONE_RADIO_OFF, PHONE_RADIO_ON };
enum phone_sim { PHONE_SIM_UNKNOWN, PHONE_SIM_NONE, PHONE_SIM_BROKEN, PHONE_SIM_PIN, PHONE_SIM_PUK, PHONE_SIM_REFUSED, PHONE_SIM_READY };
enum phone_reg { PHONE_REG_NONE, PHONE_REG_SEARCHING, PHONE_REG_DENIED, PHONE_REG_HOME, PHONE_REG_ROAMING };
enum phone_tech { PHONE_TECH_NONE, PHONE_TECH_2G, PHONE_TECH_3G, PHONE_TECH_LTE, PHONE_TECH_5G };

struct phone_data {
	bool up, has4, has6;
	uint8_t ip4[4], dns4[2][4], ip6[16], dns6[2][16];
	uint32_t mtu;                           /* 0: not said */
};

struct phone_state {
	uint32_t gen;                           /* counts changes */
	uint8_t power, sim, reg, tech;          /* the enums above */
	int8_t pin_tries, puk_tries;            /* -1: not known */
	int8_t bars;                            /* 0 to 4, -1 not known */
	int16_t dbm;                            /* 0: not known */
	char oper[7];                           /* the network's public code, digits */
	char network[65];                       /* its name, as it says it */
	bool voice, sms;                        /* a call can be placed, a text sent, now */
	struct phone_data data;
	uint16_t data_error, ims_error;         /* the last refusal's number; 0: none */
};

enum phone_call_state {
	PHONE_CALL_DIALING, PHONE_CALL_ALERTING, PHONE_CALL_INCOMING, PHONE_CALL_WAITING, PHONE_CALL_ACTIVE, PHONE_CALL_HELD, PHONE_CALL_ENDED
};
enum phone_call_end {
	PHONE_END_NONE, PHONE_END_NORMAL, PHONE_END_FAILED,
	PHONE_END_LOST,                         /* the modem went away, or never said that it ended */
};

struct phone_call {
	uint8_t id;                             /* ours, 1 to 255: not the modem's number for it */
	uint8_t state, end;
	bool outgoing;
	char number[PHONE_NUMBER];              /* empty: hidden or not known */
};

/* what became of something that was asked for */
enum phone_result {
	PHONE_OK, PHONE_BAD,                    /* what was asked makes no sense */
	PHONE_NOT_NOW,                          /* no service, no SIM, another call, another text on its way */
	PHONE_UNSUPPORTED, PHONE_REFUSED,       /* the modem or the network said no */
	PHONE_UNCERTAIN,                        /* no answer: it may have happened. NEVER repeated by itself */
	PHONE_WRONG_PIN,
	PHONE_EMERGENCY,                        /* an emergency number: not dialled, and the user has to be told at once */
};

/* what a back end needs from whoever runs it */
struct phone_host {
	void *arg;
	/* one whole message to the modem; false: not now */
	bool (*write)(void *arg, const uint8_t *message, uint32_t n);
	void (*state)(void *arg, const struct phone_state *s);
	void (*call)(void *arg, const struct phone_call *c);
	/* a text or a report came, as the network sent it, its service centre's address before it. True ONLY when it is where a crash
	 * or an empty battery cannot take it: the network is then told that this phone has it, and forgets it */
	bool (*text)(void *arg, const uint8_t *pdu, uint32_t n);
	/* the text `tag` that was sent; `reference`: the number its delivery report will have */
	void (*text_sent)(void *arg, uint32_t tag, enum phone_result r, uint32_t cause, uint8_t reference);
	void (*pin)(void *arg, enum phone_result r);
	void (*log)(void *arg, const char *line);
};

/* what a back end can be asked, each with the time now in milliseconds; an answer that takes time comes through the host */
struct phone_backend {
	const char *name;
	void (*heard)(void *b, const uint8_t *message, uint32_t n, uint64_t now);
	void (*modem)(void *b, bool here, uint64_t now);        /* the modem started, or went away */
	void (*tick)(void *b, uint64_t now);                    /* ten times a second or so */
	enum phone_result (*radio)(void *b, bool on, uint64_t now);
	enum phone_result (*pin)(void *b, const char *digits, uint64_t now);
	enum phone_result (*dial)(void *b, const char *number, uint8_t *id, uint64_t now);
	enum phone_result (*answer)(void *b, uint8_t id, uint64_t now);
	enum phone_result (*hang_up)(void *b, uint8_t id, uint64_t now);
	enum phone_result (*tone)(void *b, uint8_t id, char digit, uint64_t now);
	enum phone_result (*mute)(void *b, bool on, uint64_t now);      /* in the call there is; gone with it */
	enum phone_result (*send_text)(void *b, uint32_t tag, const uint8_t *tpdu, uint32_t n, uint64_t now);
	const struct phone_state *(*state)(void *b);
	const struct phone_call *(*call)(void *b, unsigned i);  /* the i-th call there is, NULL after the last */
};

/*
 * A number a call can go to: '+' first or nowhere, then 1 to 20 digits. Not '*' and '#': those are orders to the network, which
 * change what the subscriber pays for or where his calls go, not calls.
 */
static inline bool
phone_number_ok(const char *number)
{
	size_t n = 0;

	number += number[0] == '+';
	while (number[n] >= '0' && number[n] <= '9') {
		n++;
	}
	return number[n] == 0 && n >= 1 && n <= 20;
}

/*
 * A number that may be an emergency number somewhere: every one of up to three digits, and the longer ones Google's libphonenumber
 * has for a country (ShortNumberMetadata.xml, Apache-2.0, read for facts; not Gabon's 13xx, nor the six-digit ones of police
 * stations in Eritrea, Micronesia and Niger). Which country this is, is not looked at: some of these are other services elsewhere,
 * and those cannot be reached then. That is the smaller mistake. See the design page for why nothing is dialled.
 */
static inline bool
phone_is_emergency(const char *number)
{
	static const char *const list[] = { "1022", "1122", "1220", "1298", "1444", "1669", "1730", "2611", "9999", "10111", "10177", "90000" };

	number += number[0] == '+';
	if (strlen(number) <= 3) {
		return phone_number_ok(number);
	}
	for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
		if (strcmp(number, list[i]) == 0) {
			return true;
		}
	}
	return false;
}

/* bars from the level, with the limits Android's defaults have for each technology (RSRP for LTE and 5G) */
static inline int8_t
phone_bars(uint8_t tech, int dbm)
{
	static const int16_t limit[][4] = {
		[PHONE_TECH_2G] = { -107, -103, -97, -89 }, [PHONE_TECH_3G] = { -115, -105, -95, -85 },
		[PHONE_TECH_LTE] = { -128, -118, -108, -98 }, [PHONE_TECH_5G] = { -110, -90, -80, -65 },
	};
	int8_t bars = 0;

	if (tech == PHONE_TECH_NONE || tech > PHONE_TECH_5G || dbm == 0) {
		return -1;
	}
	while (bars < 4 && dbm >= limit[tech][bars]) {
		bars++;
	}
	return bars;
}

#endif /* SCION_PHONE_H */
