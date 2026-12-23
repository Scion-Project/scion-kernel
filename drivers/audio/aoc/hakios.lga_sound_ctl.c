/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's sound: the four services of the always-on core (the AoC) it goes through, and one command told and answered.
 * What the commands are: hakios.aoc_sound_cmd.h.
 */
#include <stdint.h>
#include <mach/mach_time.h>
#include <machine/atomic.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_sound_internal.h"

#define SEND_MS         500u
#define ANSWER_MS       1000u           /* as long as Android waits */
#define SILENT_MOST     3u              /* commands in a row without an answer, and the AoC is taken for crashed */

static struct service {
	const char *name;
	struct lga_aoc_port *port;
	uint32_t online;
	uint32_t silent;                /* a control: commands not answered since the last answer */
	uint8_t counter;                /* a control: the last command's */
} services[LGA_SOUND_SERVICES] = {
	[LGA_SOUND_OUT] = { .name = AOC_SOUND_OUT_CONTROL },
	[LGA_SOUND_PLAY] = { .name = AOC_SOUND_PLAY_RING },
	[LGA_SOUND_IN] = { .name = AOC_SOUND_IN_CONTROL },
	[LGA_SOUND_LISTEN] = { .name = AOC_SOUND_LISTEN_RING },
};

uint64_t
hakios_lga_sound_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

/* on the AoC driver's thread */
static void
online(void *ctx, bool on)
{
	os_atomic_store(&((struct service *)ctx)->online, on, release);
}

const char *
hakios_lga_sound_open(enum lga_sound_service control, enum lga_sound_service ring)
{
	const enum lga_sound_service both[] = { control, ring };
	const char *why = NULL;

	for (unsigned i = 0; why == NULL && i < 2; i++) {
		struct service *s = &services[both[i]];
		const struct lga_aoc_client client = { s->name, online, NULL, s };

		why = hakios_lga_aoc_open(&client, &s->port);
	}
	return why;
}

bool
hakios_lga_sound_online(enum lga_sound_service control, enum lga_sound_service ring)
{
	return os_atomic_load(&services[control].online, acquire) != 0 && os_atomic_load(&services[ring].online, acquire) != 0;
}

struct lga_aoc_port *
hakios_lga_sound_port(enum lga_sound_service which)
{
	return services[which].port;
}

const char *
hakios_lga_sound_tell(enum lga_sound_service control, struct aoc_sound_cmd *c)
{
	struct service *s = &services[control];
	uint8_t answer[256];                    /* longer than any answer to a command of ours */
	int32_t status = 0;
	uint64_t end;
	const char *why;

	/* what is still there was for a command that was given up */
	if ((why = hakios_lga_aoc_discard(s->port)) != NULL) {
		return why;
	}
	s->counter = s->counter == 0xff ? 1 : s->counter + 1;   /* never 0 */
	c->bytes[1] = s->counter;
	if ((why = hakios_lga_aoc_send(s->port, c->bytes, c->n, SEND_MS)) != NULL) {
		say("lga_sound: %s: %s\n", c->what, why);
		return why;
	}
	end = hakios_lga_sound_ms() + ANSWER_MS;
	for (uint64_t now = end - ANSWER_MS; now < end; now = hakios_lga_sound_ms()) {
		uint32_t n = 0;

		if ((why = hakios_lga_aoc_receive(s->port, answer, sizeof(answer), &n, (uint32_t)(end - now))) != NULL) {
			say("lga_sound: %s: %s\n", c->what, why);
			return why;
		}
		switch (n == 0 ? AOC_ANSWER_OTHER : aoc_sound_answer(c, answer, n, &status)) {
		case AOC_ANSWER_DONE:
			s->silent = 0;
			for (uint32_t i = 0; i < n && i < sizeof(c->bytes); i++) {
				c->bytes[i] = answer[i];
			}
			return NULL;
		case AOC_ANSWER_REFUSED:
			s->silent = 0;
			say("lga_sound: %s: the always-on core refuses, %d\n", c->what, status);
			return "the always-on core refuses a command";
		case AOC_ANSWER_OTHER:
			break;
		}
	}
	say("lga_sound: %s: no answer within %u ms\n", c->what, ANSWER_MS);
	if (++s->silent == SILENT_MOST) {
		s->silent = 0;
		hakios_lga_aoc_unresponsive(s->port, "the sound's commands are not answered");
	}
	return "no answer from the always-on core";
}
