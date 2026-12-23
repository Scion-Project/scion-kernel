/* SPDX-License-Identifier: MIT-0 */
/* sit_host.h: what the SIT client's tests share: the client, its host, the made-up modem, and time that goes when it is told to */
#ifndef TOOLS_PHONE_SIT_HOST_H
#define TOOLS_PHONE_SIT_HOST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "modem.h"
#include "sit_internal.h"

#define CALLER   "+15550100123"
#define CALLED   "+15550100999"
#define PIN      "4711"

/* what the client's host was told */
struct sit_host {
	struct phone_call last, ended;
	unsigned calls_said, ends, texts, sent, pins, states;
	uint8_t text[200];
	uint32_t text_n, cause, tag;
	uint8_t reference;
	enum phone_result sent_result, pin_result;
	bool disk_full, deaf;
	char log[1 << 20];
	size_t log_n;
};

extern struct modem modem;
extern struct sit_client client;
extern struct sit_config config;
extern struct sit_host host;
extern const struct phone_host the_host;
extern uint64_t now;
extern unsigned checks;
extern const char *scenario;
extern uint32_t damage;                         /* one message in so many is damaged, 0 none */
extern uint32_t dice;
extern const uint8_t a_text[18], a_pdu[32];

#define CHECK(x) do { checks++; if (!(x)) { \
	fprintf(stderr, "sit_test: %s: line %d: %s\n%s\nthe modem: %s\n", scenario, __LINE__, #x, \
	    host.log + (host.log_n > 1500 ? host.log_n - 1500 : 0), modem.wrong); exit(1); } } while (0)

void hears(const uint8_t *b, uint32_t n);       /* the client is given this message */
uint32_t roll(uint32_t sides);
void run(uint32_t ms);
const struct phone_state *state(void);
void look_at(void);                             /* nothing wrong was asked, nothing secret left in memory */
void begin(const char *name);
void power_on(void);
void begin_ready(const char *name);             /* ... and 30 s later */

void test_calls(void);
void test_call_faults(void);
void test_texts(void);

#endif
