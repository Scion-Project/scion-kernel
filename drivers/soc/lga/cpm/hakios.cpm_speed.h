/* SPDX-License-Identifier: MIT-0 */
/*
 * The speed tables of the Tensor G5, asked of the CPM: which speeds each clock domain of the chip has. Reading only, and the
 * service has no other command here: a speed is set elsewhere (the CPU's in its own registers, drivers/power/cpufreq/lga).
 *
 *   the request     payload 0: 3 in 7:0, what is asked in 15:8 (0 how many domains, 1 one domain, 2 two of its steps),
 *                   the domain in 23:16, the first of the two steps in 31:24
 *   the response    how many, in payload 0, 7:0; for a domain that is its steps, and payloads 1 and 2 hold its name, eight
 *                   characters; for two steps they hold one step each: MHz in 13:0, usable in bit 14, millivolts in 29:16
 *
 * A step's place in the table is the level by which the hardware knows it, 0 the fastest. A step that is not usable keeps its
 * place, or every level after it would mean another speed. The voltage is information for the log; nothing in this kernel sets
 * one. The response has no status word, so a table is believed only if it makes sense (cpm_speed_read(), and the reader's rules).
 *
 * Plain C; tools/lga_cpm_test.c runs it against a model of the CPM (tools/lga-cpm-test.sh).
 *
 * Sources, read for the facts, no code taken: Google's GPL-2.0 kernel modules for the Pixel 10 (the "dvfs helper" and
 * goog_cpm_service_ids.h) and omamobile's kernel for the same chip (google-lga-cpufreq.c, GPL-2.0), which reads the same tables on
 * a phone. Not yet run against a CPM by this kernel.
 */
#ifndef _HAKIOS_CPM_SPEED_H_
#define _HAKIOS_CPM_SPEED_H_

#include <string.h>
#include "hakios.cpm_call.h"

#define CPM_SVC_SPEED           0x0e
#define CPM_SPEED_GET           3
#define CPM_SPEED_DOMAINS       48              /* at most */
#define CPM_SPEED_STEPS         32
#define CPM_SPEED_NAME          8

enum cpm_speed_ask { CPM_SPEED_ASK_COUNT, CPM_SPEED_ASK_DOMAIN, CPM_SPEED_ASK_STEPS };

struct cpm_speed_step {
	uint16_t mhz, mv;
	bool usable;
};

struct cpm_speed_table {
	char name[CPM_SPEED_NAME + 1];          /* given by who asks */
	bool found;
	uint8_t domain, steps;                  /* the CPM's number of it, how many places the table has */
	struct cpm_speed_step step[CPM_SPEED_STEPS];
};

static inline const char *
cpm_speed_ask(struct cpm_client *c, enum cpm_speed_ask what, uint8_t domain, uint8_t step, uint32_t r[CPM_PAYLOAD_WORDS], uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = {
		(uint32_t)step << 24 | (uint32_t)domain << 16 | (uint32_t)what << 8 | CPM_SPEED_GET, 0, 0 };
	return cpm_call(c, CPM_AP_NONE, CPM_SVC_SPEED, p, r, polls);
}

static inline struct cpm_speed_step
cpm_speed_step_of(uint32_t word)
{
	return (struct cpm_speed_step){ (uint16_t)(word & 0x3fff), (uint16_t)(word >> 16 & 0x3fff), (word >> 14 & 1) != 0 };
}

/* the steps of a table whose domain and number of steps are known */
static inline const char *
cpm_speed_steps(struct cpm_client *c, struct cpm_speed_table *t, uint32_t polls)
{
	uint32_t r[CPM_PAYLOAD_WORDS];

	for (uint8_t i = 0; i < t->steps; i += 2) {
		const char *why = cpm_speed_ask(c, CPM_SPEED_ASK_STEPS, t->domain, i, r, polls);
		if (why != NULL) {
			return why;
		}
		t->step[i] = cpm_speed_step_of(r[1]);
		if (i + 1 < t->steps) {
			t->step[i + 1] = cpm_speed_step_of(r[2]);
		}
	}
	return NULL;
}

/* the tables of the domains named in t[]; one that the CPM does not have is left with found false */
static inline const char *
cpm_speed_read(struct cpm_client *c, struct cpm_speed_table *t, uint32_t n, uint32_t polls)
{
	uint32_t r[CPM_PAYLOAD_WORDS], domains;
	const char *why = cpm_speed_ask(c, CPM_SPEED_ASK_COUNT, 0, 0, r, polls);

	if (why != NULL) {
		return why;
	}
	domains = r[0] & 0xff;
	if (domains == 0 || domains > CPM_SPEED_DOMAINS) {
		return "the CPM named no believable number of clock domains";
	}
	for (uint32_t i = 0; i < n; i++) {
		t[i].found = false;
	}
	for (uint32_t d = 0; d < domains; d++) {
		char name[CPM_SPEED_NAME + 1] = { 0 };

		why = cpm_speed_ask(c, CPM_SPEED_ASK_DOMAIN, (uint8_t)d, 0, r, polls);
		if (why != NULL) {
			return why;
		}
		memcpy(name, &r[1], CPM_SPEED_NAME);
		for (uint32_t i = 0; i < n; i++) {
			if (t[i].found || strcmp(name, t[i].name) != 0) {
				continue;
			}
			t[i].domain = (uint8_t)d;
			t[i].steps = (uint8_t)(r[0] & 0xff);
			if (t[i].steps == 0 || t[i].steps > CPM_SPEED_STEPS) {
				return "a clock domain with no believable number of steps";
			}
			why = cpm_speed_steps(c, &t[i], polls);
			if (why != NULL) {
				return why;
			}
			t[i].found = true;
		}
	}
	return NULL;
}

#endif /* _HAKIOS_CPM_SPEED_H_ */
