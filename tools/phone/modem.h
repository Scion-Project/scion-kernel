/* SPDX-License-Identifier: MIT-0 */
/*
 * modem.h: a made-up S5400 modem for tools/phone/sit_test.c: it answers the questions of its telephony channel as the real one is
 * known to (docs/pixel10-cellular.md, Sources), is strict about how long each may be and what is in it, and can be told to lose
 * an answer, give it late, cut it short or refuse. Written from the layouts, with none of sit_wire.h in it, so that a mistake
 * there is not made twice. Not a radio: nothing here reaches a network.
 */
#ifndef TOOLS_PHONE_MODEM_H
#define TOOLS_PHONE_MODEM_H

#include <stdbool.h>
#include <stdint.h>

enum fault_kind { FAULT_NONE, LOSE, LATE, SHORT, REFUSE, LIE, BUT_DO_NOT };

struct fault {
	enum fault_kind kind;           /* LATE: `value` ms; SHORT: `value` bytes long; REFUSE: error `value`; LIE: says it is longer than it is;
	                                 * BUT_DO_NOT: says yes and does nothing */
	uint16_t what;
	uint32_t value, times;
};

struct modem_call {
	uint8_t id, state;
	bool ims, incoming;
	char number[90];
};

struct modem {
	/* what kind of card, network, modem it is */
	uint8_t card, app;              /* 1 there; 2 wants the PIN, 5 ready */
	char pin[9];
	int tries;
	uint8_t home;                   /* the registration it finds: 1 home, 5 roaming, 3 refused, 2 goes on searching */
	uint8_t tech;                   /* 14 LTE */
	bool circuit;                   /* registered for circuit calls too */
	bool may_5g;                    /* 5G is not to be switched off */
	bool ims_works;                 /* its IMS software registers once it is told its context */
	bool servers;                   /* the IMS context names servers */
	bool rings_there;               /* a dialled call goes on by itself */
	uint16_t text_cause;            /* the network's word about a text */
	struct fault faults[4];
	/* what it is doing */
	bool talks, radio, allowed, attach, data[3], ims_started, ims_menu, ims_menu2;
	uint8_t reg;
	struct modem_call calls[8];
	uint8_t next_call;
	uint64_t now;
	struct {
		uint64_t at;                /* 0: free */
		uint32_t n, order;
		uint8_t b[1400];
	} out[128];
	uint32_t order;
	/* what it was asked */
	uint32_t asked[0x1000];         /* how often: by what & 0xfff (no two of them collide) */
	uint8_t last_text[180];         /* the last text sent, its length first */
	char last_number[90];
	bool muted;
	uint16_t keeps_quiet;           /* what it does not say by itself */
	uint32_t acks, last_ack, last_ack_reference;
	char wrong[200];                /* the first thing it was asked that it does not take: the test fails */
};

void modem_power_on(struct modem *m, uint64_t now);     /* starts it, and forgets what it was doing */
bool modem_takes(uint16_t what);                         /* a question with this number is one that may be asked */
void modem_hear(struct modem *m, const uint8_t *q, uint32_t n, uint64_t now);
uint32_t modem_next(struct modem *m, uint8_t *b, uint64_t now);        /* the next message it has said by now, 0: none */
void modem_say(struct modem *m, uint16_t what, const void *body, uint32_t n, uint32_t after);
void modem_ring(struct modem *m, uint8_t id, const char *number, bool ims);
void modem_call_state(struct modem *m, uint8_t id, uint8_t state, uint8_t cause);
void modem_text(struct modem *m, uint16_t what, uint8_t reference, const uint8_t *pdu, uint8_t n);
void modem_network(struct modem *m, uint8_t reg);
void modem_drop_context(struct modem *m, uint8_t cid);

#endif
