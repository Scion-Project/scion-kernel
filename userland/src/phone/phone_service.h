/* SPDX-License-Identifier: MIT-0 */
/*
 * phone_service.h: scion-phoned without its sockets: one modem's back end (phone.h) below, and above it the programs that ask,
 * a line of text at a time: the calls' library in callservicesd, the texts' in imagent, the tool of root. It keeps what must
 * not get lost (a text that came), cuts and joins long texts, and ends calls nobody can end any more. Plain C, no system call.
 * Host test: tools/phone-test.sh. docs/pixel10-cellular.md.
 *
 * LINES. Numbers in decimal, names and texts as UTF-8 in hex, an empty field as "-".
 *   a client says first       H calls | texts | tool
 *   ... calls                 D NUMBER      dial              A ID   answer     E ID   end     T ID DIGIT   a tone    U 0|1   mute
 *   ... texts                 X TAG NUMBER TEXT   send        K ID   the text ID is taken: it may be forgotten here
 *   ... tool                  O 0|1   the radio               P PIN
 *   all of them are told      S POWER SIM REG TECH BARS DBM PIN-TRIES PUK-TRIES VOICE SMS DATA CODE NAME      (phone.h's numbers)
 *   ... calls                 C ID STATE OUTGOING END NUMBER              F D RESULT ID    what became of a D; F A, F E, F T, F U: only if not "ok"
 *   ... texts                 M ID TIME SENDER TEXT       R TAG ok|no|unknown CAUSE        V TAG ok|no   it arrived there, or never will
 *   ... tool                  F O RESULT      F P RESULT, the second one when the card has answered
 */
#ifndef SCION_PHONE_SERVICE_H
#define SCION_PHONE_SERVICE_H

#include "phone.h"
#include "sms_pdu.h"

#define PHONE_CLIENTS           8u
#define PHONE_LINE              66000u          /* the longest line, its 0 included */
#define PHONE_WAITING           64u             /* parts of texts that wait to be taken */
#define PHONE_SENDING           8u
#define PHONE_SENT              16u             /* texts whose arrival may still be reported */
#define PHONE_LONG_TEXT         4096u           /* a text to be sent, in UTF-8 */

enum { PHONE_FOR_CALLS = 1, PHONE_FOR_TEXTS = 2, PHONE_FOR_TOOL = 4 };

/* what the user has to be told, by the daemon itself: no program of iOS's knows of it */
enum phone_notice { PHONE_SAY_PIN, PHONE_SAY_PIN_WRONG, PHONE_SAY_PUK, PHONE_SAY_NO_EMERGENCY, PHONE_SAY_RADIO_OFF,
	PHONE_SAY_TEXTS_WAIT, PHONE_SAYS };

struct phone_service_host {
	void *arg;
	bool (*write)(void *arg, const uint8_t *message, uint32_t n);   /* to the modem */
	void (*line)(void *arg, uint32_t client, const char *line);
	uint32_t (*keep)(void *arg, const uint8_t *pdu, uint32_t n);    /* where a crash cannot take it; its number, 0: not possible */
	void (*forget)(void *arg, uint32_t id);
	void (*notice)(void *arg, enum phone_notice what, int tries);
	void (*log)(void *arg, const char *line);
};

struct phone_waiting {
	uint32_t id, group;                     /* id 0: free; group: under which number it was handed over, 0 not yet */
	uint32_t n;
	int64_t arrived;
	uint8_t pdu[PHONE_TPDU + 13];
};

struct phone_sending {
	uint32_t tag, order;                    /* order 0: free */
	uint8_t client;
	bool out;                               /* a part of it is with the modem */
	uint32_t wire;                          /* ... under this tag */
	uint8_t parts, part, together, reference[SMS_PARTS];
	uint64_t until;
	char number[PHONE_NUMBER], text[PHONE_LONG_TEXT];
};

struct phone_sent {
	uint32_t tag, order;
	uint8_t client, parts;
	bool there[SMS_PARTS];
	uint8_t reference[SMS_PARTS];
	char number[PHONE_NUMBER];
};

struct phone_service {
	const struct phone_backend *modem;
	void *b;
	struct phone_service_host host;
	uint64_t now;
	int64_t wall;                           /* seconds since 1970, 0 not known */
	uint8_t may[PHONE_CLIENTS], is[PHONE_CLIENTS];
	uint8_t pin_from;                       /* the client that gave the PIN, + 1 */
	bool warned;                            /* that there are no emergency calls: said once, before anybody needs one */
	bool said_waiting;
	uint64_t waits;                         /* since when there is a text nobody takes, 0: none */
	uint8_t was_sim;
	int8_t was_tries;
	uint64_t alone;                         /* since when a call has nobody who can end it, 0: not so */
	uint32_t order;
	uint8_t together;
	struct phone_waiting waiting[PHONE_WAITING];
	uint64_t taken[16];                     /* what the last texts looked like: the network says one again if our word was lost */
	uint32_t taken_at;
	uint64_t next_look;
	struct phone_sending sending[PHONE_SENDING];
	struct phone_sent sent[PHONE_SENT];
	char text[PHONE_LINE / 2], out[PHONE_LINE];
};

/* The host a back end is to be started with: what it says goes to the service */
struct phone_host phone_service_host(struct phone_service *s);
void phone_service_init(struct phone_service *s, const struct phone_backend *modem, void *b, const struct phone_service_host *host);
/* a text kept before this program began */
void phone_service_kept(struct phone_service *s, uint32_t id, const uint8_t *pdu, uint32_t n, int64_t arrived);
/* a program has come; may: PHONE_FOR_..., what it can ask to be */
void phone_service_client(struct phone_service *s, uint32_t client, uint8_t may);
void phone_service_gone(struct phone_service *s, uint32_t client, uint64_t now);
void phone_service_line(struct phone_service *s, uint32_t client, const char *line, uint64_t now);
enum phone_result phone_service_pin(struct phone_service *s, const char *digits, uint64_t now);        /* typed into the daemon's own question */
void phone_service_tick(struct phone_service *s, uint64_t now, int64_t wall);

#endif /* SCION_PHONE_SERVICE_H */
