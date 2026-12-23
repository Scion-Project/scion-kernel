/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's touch screen is wired to the main CPU and to the always-on core (the AoC), which reads it while the screen
 * is off. Who drives the bus is settled by messages (hakios.tbn_msg.h). This kernel wants the bus at all times, so it asks for
 * it each time the AoC's service comes up and each time the AoC says it was reset, as Android does with the screen on, and
 * never gives it away. What follows from an answer is the touch driver's (hakios.lga_touch.c).
 *
 * An answer has 500 ms and a question is asked three times, as in Android. A core that does not answer is not taken for
 * crashed: touch works without it as long as the pads are the main CPU's.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <machine/atomic.h>
#include <sys/hakios.log.h>
#include "hakios.lga_aoc.h"
#include "hakios.lga_touch_bus.h"
#include "hakios.tbn_msg.h"

#define TRIES           3u
#define ANSWER_MS       500u

static struct lga_aoc_port *port;
static uint32_t settle, news;           /* the bus is to be asked for; something came in. Both set on the AoC driver's thread */
static uint32_t last_id;
static int32_t last_error;              /* so that a no is said once, however often it is asked */

static void
online(__unused void *ctx, bool on)
{
	if (on) {
		os_atomic_store(&settle, 1, release);
	}
}

static void
arrived(__unused void *ctx)
{
	os_atomic_store(&news, 1, release);
}

const char *
hakios_lga_touch_bus_open(void)
{
	static const struct lga_aoc_client client = { TBN_SERVICE, online, arrived, NULL };

	return hakios_lga_aoc_open(&client, &port);
}

bool
hakios_lga_touch_bus_unsettled(void)
{
	uint8_t in[TBN_MESSAGE_MAX];
	uint32_t n = 0;
	int32_t error;

	if (os_atomic_xchg(&news, 0, acquire) != 0) {
		while (hakios_lga_aoc_receive(port, in, sizeof(in), &n, 0) == NULL && n > 0) {
			if (tbn_said(in, n, last_id, &error) == TBN_WAS_RESET) {
				os_atomic_store(&settle, 1, relaxed);
			}
		}
	}
	return os_atomic_xchg(&settle, 0, acquire) != 0;
}

static uint64_t
now_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

static const char *
ask_once(enum tbn_said *said)
{
	uint8_t out[TBN_ASK_BYTES], in[TBN_MESSAGE_MAX];
	int32_t error = 0;
	const char *why;

	tbn_ask_for_bus(out, ++last_id);
	if ((why = hakios_lga_aoc_send(port, out, sizeof(out), ANSWER_MS)) != NULL) {
		return why;
	}
	uint64_t now = now_ms(), end = now + ANSWER_MS;
	for (; now < end; now = now_ms()) {
		uint32_t n = 0;

		if ((why = hakios_lga_aoc_receive(port, in, sizeof(in), &n, (uint32_t)(end - now))) != NULL) {
			return why;
		}
		*said = n == 0 ? TBN_OTHER : tbn_said(in, n, last_id, &error);
		if (*said == TBN_YES) {
			last_error = 0;
			return NULL;
		}
		if (*said == TBN_NO) {
			if (error != last_error) {
				say("lga_touch: the always-on core keeps the touch screen's bus, error %d\n", error);
			}
			last_error = error;
			return "the always-on core does not give the bus";
		}
		/* a reset said now is from before the question's answer: the answer still counts */
	}
	return "the always-on core does not answer who has the touch screen's bus";
}

const char *
hakios_lga_touch_bus_ask(void)
{
	enum tbn_said said = TBN_OTHER;
	const char *why = NULL;

	if (port == NULL) {
		return "there is no always-on core to ask for the bus";
	}
	for (unsigned try = 0; try < TRIES; try++) {
		why = ask_once(&said);
		if (why == NULL || said == TBN_NO) {
			break;
		}
	}
	return why;
}
