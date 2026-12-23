/* SPDX-License-Identifier: MIT-0 */
/*
 * sit_client.h: the conversation with a Pixel's Samsung modem over its telephony channel, a back end of phone.h. It has no
 * clock, no thread and no file: it is given each message, the time, and what the user wants, and says what to send through its
 * host. Host test: tools/phone-test.sh, against a made-up modem (tools/phone/modem.c).
 *
 * THE START, one question after the other, each after the one before is answered: the card is ready -> the first attach's access
 * point, the data profile, 5G off or on -> the radio on -> registered -> data allowed, then quiet for 3 s -> the internet
 * context (1) -> the IMS software started, its context (2), its settings, the context told to it -> it registers. That order is
 * the one that worked on two other Pixels (sit_wire.h, Sources). What fails is tried again later, a few times, and what comes
 * after it is done all the same: no data does not mean no calls.
 *
 * WHAT IS NEVER DONE. A question whose answer is lost is not asked again if it costs something or can happen twice: a PIN, a
 * call, a text. No number that phone_is_emergency() knows is dialled. Only what sit_may_ask() names is asked.
 */
#ifndef SCION_SIT_CLIENT_H
#define SCION_SIT_CLIENT_H

#include "phone.h"
#include "sit_wire.h"

#define SIT_ASKS                12u             /* questions open at once */
#define SIT_FIRST_TOKEN         0x40000000u     /* the kernel's own conversation counts from 1 on the same channel: its answers are not ours */

struct sit_config {
	bool radio;                             /* the radio may be on at all */
	char apn[SIT_APN];                      /* empty: no data */
	uint8_t ip;                             /* SIT_IP4 ...: pdp_ip0 carries IPv4 today */
	bool abroad;                            /* data when roaming too */
	bool ims;                               /* calls and texts over LTE and 5G */
	char ims_apn[SIT_APN];
	uint8_t ims_ip;
	bool nr;                                /* 5G may be used: off, LTE, is what has worked */
	bool calls;                             /* calls may be placed and taken */
};

/* what a question was for, when its answer comes */
enum sit_why {
	SIT_FOR_NOTHING, SIT_FOR_STEP, SIT_FOR_LOOK, SIT_FOR_PIN, SIT_FOR_DIAL, SIT_FOR_ANSWER, SIT_FOR_HANG_UP,
	SIT_FOR_CHECK, SIT_FOR_CENTRE, SIT_FOR_TEXT,
};

struct sit_ask {
	uint32_t token;
	uint16_t what;                          /* the place is free when `until` is 0 */
	uint8_t why, about;                     /* about: the call */
	uint64_t until;
};

struct sit_line {                               /* a call */
	struct phone_call c;                    /* c.id 0: the place is free */
	uint8_t modem;                          /* the modem's number for it, 0 not told yet */
	bool ims, ending, answering;
	bool astray;                            /* nobody here made or saw it */
	uint8_t tried;                          /* how often its end was asked for */
	uint64_t check;                         /* when to doubt it, 0: no doubt */
};

struct sit_client {
	struct sit_config cfg;
	struct phone_host host;
	struct phone_state s, told;
	uint64_t now;
	bool here;                              /* there is a modem */
	bool want_radio;                        /* the user's switch */
	uint32_t token;
	struct sit_ask asks[SIT_ASKS];
	struct sit_line lines[PHONE_CALLS];
	uint8_t last_id;
	bool muted;
	struct sit_card card;
	/* the start */
	uint8_t step, tries;
	uint64_t not_before, settle_from, last_said;
	uint8_t data_tries, ims_tries;
	uint64_t data_again, ims_again;
	bool ims_up;                            /* the IMS context is there */
	bool ims_told;                          /* ... and the IMS software knows it */
	struct sit_ims_reg ims;
	uint8_t reg_voice;                      /* the circuit side's registration, enum phone_reg */
	uint8_t raw_tech;
	uint8_t ims_item[1024];
	uint32_t ims_item_n;
	/* looking */
	uint32_t look;                          /* what is to be asked for its state */
	uint64_t next_look, off_again;
	/* one text at a time */
	bool text_busy, text_ims;
	uint32_t text_tag;
	uint8_t text[PHONE_TPDU];
	uint32_t text_n;
	uint8_t centre[SIT_CENTRE];
	bool has_centre;
	/* what went wrong, for the log */
	uint32_t strays, late, lost, unknown, broken;
	uint8_t question[SIT_QUESTION];
};

/* everything off; and one line of the configuration file ("radio=1"), without its end. False: not one, or its value is none */
void sit_config_none(struct sit_config *c);
bool sit_config_line(struct sit_config *c, const char *line);
void sit_client_init(struct sit_client *c, const struct sit_config *cfg, const struct phone_host *host);
extern const struct phone_backend sit_backend;

#endif /* SCION_SIT_CLIENT_H */
