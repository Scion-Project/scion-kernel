// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's touch driver and its talk with the always-on core about the bus (drivers/input/touch/hakios.lga_touch.c and
 * hakios.lga_touch_bus.c, as they stand), on this machine: tools/lga-touch-test.sh builds them with this file. The clock, the CPM,
 * the pads, the bus, the chip and the core are made up. Each scenario runs in a process of its own, because the driver's thread
 * never ends. What is watched all the time: one read at most goes out on the bus after the data pad has left SPI, and no pad is
 * put back on SPI unless the core has given the bus. The core's messages are written out in bytes here, not taken from the headers.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "lga_touch_kernel.h"
#include "hakios.cpm_msg.h"
#include "hakios.lga_aoc.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_spi.h"

#define SPI     0x20u           /* function 5 */
#define CORES   0x02u           /* any other: the core's */

void (*test_init)(void);
test_call_t test_call;
uint64_t test_now;

static const char *scenario;
static uint32_t arg_touch = 3;
static uint32_t core_power = 3;         /* the CPM's word for the core's part of the chip: on, or 2 */
static uint64_t end_ms;
static void (*at)(uint64_t ms);                 /* what happens on the phone, asked every millisecond */
static char lines[65536];

static uint32_t data_pad = SPI;
static bool finger, gave;                       /* a finger on the glass; the core gave the bus and has not taken it back */
static unsigned strays, reads, reads_last_second, back, downs, ups;

static struct {
	bool absent, online, silent, deaf;      /* no such core; its service there; never answers; takes nothing */
	int32_t error;
	unsigned late_ms, asked, wrong_first;
	uint32_t last_id;
	struct { uint8_t bytes[64]; uint32_t n; uint64_t at; } out[8];
	unsigned head, tail;
	const struct lga_aoc_client *client;
} core;
static struct lga_aoc_client client;

static void
fail(const char *what)
{
	printf("lga-touch-test: %s: %s (at %llu ms)\n%s", scenario, what, (unsigned long long)(test_now / 1000000),
	    getenv("TOUCH_LOG") ? lines : "");
	fflush(stdout);
	_exit(1);
}
#define CHECK(c) do { if (!(c)) { fail(#c); } } while (0)

/* ---- the kernel ---- */

int
say(const char *fmt, ...)
{
	size_t n = strlen(lines);
	va_list l;

	va_start(l, fmt);
	vsnprintf(lines + n, sizeof(lines) - n, fmt, l);
	va_end(l);
	return 0;
}

bool
PE_parse_boot_argn(const char *name, void *value, __unused int size)
{
	if (strcmp(name, "lga_touch") == 0) {
		*(uint32_t *)value = arg_touch;
		return true;
	}
	return false;
}

kern_return_t
kernel_thread_start_priority(thread_continue_t run, void *arg, __unused integer_t priority, __unused thread_t *thread)
{
	run(arg, 0);
	return KERN_SUCCESS;
}

static void (*verdict)(void);

void
thread_terminate(__unused void *t)
{
	verdict();
	_exit(0);
}

void
test_tick(uint64_t ns)
{
	for (uint64_t to = test_now + ns; test_now < to;) {
		uint64_t step = 1000000 - test_now % 1000000;

		test_now += step < to - test_now ? step : to - test_now;
		if (test_now % 1000000 != 0) {
			continue;
		}
		uint64_t ms = test_now / 1000000;
		if (ms == end_ms) {
			verdict();
			_exit(0);
		}
		if (at != NULL) {
			at(ms);
		}
		for (unsigned i = core.head; i < core.tail; i++) {
			if (core.out[i % 8].at == ms && core.client != NULL && core.client->arrived != NULL) {
				core.client->arrived(core.client->ctx);
			}
		}
	}
}

void
hakios_touch_post(uint32_t type, __unused uint32_t id, __unused uint16_t x, __unused uint16_t y)
{
	downs += type == HAKIOS_TOUCH_DOWN;
	ups += type == HAKIOS_TOUCH_UP;
}

/* ---- the CPM, the pads, the bus and the chip ---- */

const char *hakios_lga_cpm_power_get(__unused uint8_t ss, uint32_t *state) { *state = core_power; return NULL; }
const char *hakios_lga_cpm_rail_is_on(__unused uint16_t rail, bool *on) { *on = true; return NULL; }
const char *
hakios_lga_cpm_pmic_pad(__unused uint16_t pad, struct cpm_pmic_pad *state)
{
	memset(state, 0, sizeof(*state));
	state->output = state->high = true;
	return NULL;
}

const char *
hakios_lga_gpio_read(enum lga_gpio_bank bank, uint32_t pad, struct lga_pad_state *state)
{
	CHECK(bank == LGA_GPIO_AOC && (pad == 73 || pad == 65));
	memset(state, 0, sizeof(*state));
	state->function = pad == 73 ? data_pad : 1;
	state->level = true;
	return NULL;
}

const char *
hakios_lga_spi_open(unsigned bus)
{
	CHECK(bus == 20);
	return NULL;
}

const char *
hakios_lga_spi_pads_back(unsigned bus)
{
	CHECK(bus == 20);
	CHECK(gave);
	back++;
	data_pad = SPI;
	return NULL;
}

const char *
hakios_lga_spi_transfer(unsigned bus, __unused const struct dw_ssi_mode *m, const uint8_t *tx, uint8_t *rx, size_t n)
{
	size_t bytes = n - 9;
	uint16_t crc = 0xffff;

	CHECK(bus == 20);
	CHECK(tx[1] == 0xa0);
	if (data_pad != SPI) {                  /* found out by one read that fails, three messages */
		memset(rx, 0, n);
		CHECK(++strays <= 3);
		return NULL;
	}
	strays = 0;
	reads++;
	reads_last_second += test_now / 1000000 + 1000 >= end_ms;
	memset(rx, 0, n);
	uint8_t *in = rx + 7;
	if (tx[0] == 0xa3) {
		in[0] = 0x56;
	} else if (tx[0] == 0x9f) {
		in[0] = 0x72;
	} else if (tx[0] == 0x01) {
		in[0] = 0;
		in[1] = finger ? 0x21 : 0x20;
		if (finger) {
			in[4] = 0x81;
			in[5] = 0x40;
			in[6] = 0x01;
			in[7] = 0x40;
		}
		memcpy(in + bytes - 4, &reads, 4);      /* its time stamp */
	}
	for (size_t i = 0; i < bytes; i++) {
		crc ^= in[i];
		for (int b = 0; b < 8; b++) {
			crc = crc & 1 ? (uint16_t)(crc >> 1 ^ 0x8408) : (uint16_t)(crc >> 1);
		}
	}
	in[bytes] = (uint8_t)crc;
	in[bytes + 1] = (uint8_t)(crc >> 8);
	return NULL;
}

/* ---- the always-on core ---- */

static void
core_says(const void *bytes, uint32_t n, unsigned in_ms)
{
	CHECK(core.tail - core.head < 8);
	memcpy(core.out[core.tail % 8].bytes, bytes, n);
	core.out[core.tail % 8].n = n;
	core.out[core.tail % 8].at = test_now / 1000000 + in_ms;
	core.tail++;
}

static void
core_answers(uint32_t id, int32_t error, unsigned in_ms)
{
	uint8_t a[13] = { (uint8_t)id, (uint8_t)(id >> 8), (uint8_t)(id >> 16), (uint8_t)(id >> 24), (uint8_t)error,
		(uint8_t)((uint32_t)error >> 8), (uint8_t)((uint32_t)error >> 16), (uint8_t)((uint32_t)error >> 24), 2, 0, 0, 0, 0 };

	core_says(a, sizeof(a), in_ms);
}

static void
core_was_reset(void)
{
	uint8_t a[13] = { 9, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0 };

	core_says(a, sizeof(a), 1);
}

static void
core_starts(void)
{
	core.online = true;
	if (core.client != NULL) {
		core.client->online(core.client->ctx, true);
	}
}

const char *
hakios_lga_aoc_open(const struct lga_aoc_client *c, struct lga_aoc_port **port)
{
	CHECK(strcmp(c->service, "com.google.tbn_service") == 0);
	if (core.absent) {
		return "lga_aoc=5 is not on the command line";
	}
	client = *c;
	core.client = &client;
	*port = (struct lga_aoc_port *)&core;
	return NULL;
}

const char *
hakios_lga_aoc_send(struct lga_aoc_port *port, const void *bytes, uint32_t n, uint32_t wait_ms)
{
	const uint8_t *b = bytes;

	CHECK(port == (struct lga_aoc_port *)&core && !core.absent);
	if (!core.online) {
		return "the service is not there";
	}
	if (core.deaf) {
		test_tick(wait_ms * 1000000ull);
		return "no room";
	}
	CHECK(n == 8 && b[4] == 2 && b[5] == 0 && b[6] == 0 && b[7] == 0);
	core.asked++;
	uint32_t id = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
	CHECK(id != core.last_id);              /* or a late answer would be taken for the next question's */
	core.last_id = id;
	if (core.silent) {
		return NULL;
	}
	if (core.wrong_first > 0) {             /* an answer to another question, a yes without an end, a gesture: none is a yes */
		uint8_t gesture[40] = { 0 }, half[12] = { b[0], b[1], b[2], b[3], 0, 0, 0, 0, 2 };
		core.wrong_first--;
		gesture[0] = b[0];
		gesture[8] = 4;
		core_answers(id - 1, 0, 1);
		core_says(gesture, sizeof(gesture), 1);
		core_says(half, sizeof(half), 1);
		return NULL;
	}
	gave = core.error == 0;
	core_answers(id, core.error, core.late_ms + 1);
	return NULL;
}

const char *
hakios_lga_aoc_receive(struct lga_aoc_port *port, void *out, uint32_t room, uint32_t *n, uint32_t wait_ms)
{
	CHECK(port == (struct lga_aoc_port *)&core && !core.absent);
	*n = 0;
	for (uint32_t waited = 0;; waited++) {
		if (!core.online) {
			return "the service is not there";
		}
		if (core.head != core.tail && core.out[core.head % 8].at <= test_now / 1000000) {
			CHECK(core.out[core.head % 8].n <= room);
			*n = core.out[core.head % 8].n;
			memcpy(out, core.out[core.head++ % 8].bytes, *n);
			return NULL;
		}
		if (waited >= wait_ms) {
			return NULL;
		}
		test_tick(1000000);
	}
}

/* ---- the scenarios ---- */

static unsigned
said(const char *text)
{
	unsigned n = 0;

	for (const char *p = lines; (p = strstr(p, text)) != NULL; p++) {
		n++;
	}
	return n;
}

static void
at_finger(uint64_t ms)
{
	if (ms == 500) {
		finger = true;
	}
	if (ms == 5000) {
		finger = false;
	}
}

static void
at_start_1s(uint64_t ms)
{
	at_finger(ms);
	if (ms == 1000) {
		core_starts();
	}
}

static void no_core(void) { CHECK(core.asked == 0 && downs == 1 && ups == 1 && back == 0 && reads_last_second > 200); }
static void asked_once(void)
{
	CHECK(core.asked == 1 && back == 0 && reads_last_second > 200);
	CHECK(downs == 2 && ups == 2);          /* lifted while it was asked, and seen again */
	CHECK(said("the bus is the main CPU's\n") == 1);
}

/* the core takes the pads as it starts, and gives them back when it is asked */
static void
at_takes_and_gives(uint64_t ms)
{
	at_finger(ms);
	if (ms == 1000) {
		data_pad = CORES;
		core_starts();
	}
}
static void given_back(void)
{
	CHECK(core.asked == 1 && back == 1 && data_pad == SPI && reads_last_second > 200 && downs == 2 && ups == 2);
}

/* the core takes the pads and says no for a while */
static void
at_refuses(uint64_t ms)
{
	at_finger(ms);
	if (ms == 1000) {
		data_pad = CORES;
		core.error = -16;
		core_starts();
	}
	if (ms == 1100) {
		CHECK(downs == 1 && ups == 1);
	}
	if (ms == 3900) {
		CHECK(back == 0 && core.asked >= 3 && core.asked <= 8);
	}
	if (ms == 4000) {
		core.error = 0;
	}
}
static void at_last(void)
{
	CHECK(back == 1 && reads_last_second > 200 && downs == 2 && ups == 2);
	CHECK(said("every finger lifted") == 1);
	CHECK(said("error -16") == 1);
}

/* refused, but the pads are SPI's: the reading goes on, and the core is not pestered */
static void
at_only_says_no(uint64_t ms)
{
	core.error = -1;
	at_start_1s(ms);
}
static void goes_on(void) { CHECK(core.asked == 1 && back == 0 && reads_last_second > 200 && downs == 2); }

/* never an answer: three questions, half a second each, then on by the pads */
static void
at_silent(uint64_t ms)
{
	core.silent = true;
	at_start_1s(ms);
	if (ms == 2450) {
		CHECK(core.asked == 3 && downs == 1);
	}
}
static void three_times(void) { CHECK(core.asked == 3 && back == 0 && reads_last_second > 200 && downs == 2); }

/* never an answer and the pads are gone: nothing is sent on the bus, ever, and it is said once */
static void
at_silent_and_gone(uint64_t ms)
{
	core.silent = true;
	at_takes_and_gives(ms);
}
static void left_alone(void)
{
	CHECK(back == 0 && data_pad == CORES && reads_last_second == 0 && downs == 1 && ups == 1);
	CHECK(said("every finger lifted") == 1);
}

/* the pads go without a word, long after the start; then the core is asked, not only looked at */
static void
at_takes_later(uint64_t ms)
{
	at_start_1s(ms);
	if (ms == 3000) {
		data_pad = CORES;
	}
}
static void got_back(void) { CHECK(core.asked == 2 && back == 1 && reads_last_second > 200 && downs == 3 && ups == 3); }

/* no core at all and the pads gone: nothing done to them; and when they are back by themselves, on again */
static void
at_gone_alone(uint64_t ms)
{
	at_finger(ms);
	if (ms == 1000) {
		data_pad = CORES;
	}
	if (ms == 4000) {
		CHECK(downs == 1 && ups == 1 && back == 0);
		data_pad = SPI;
	}
}
static void on_again(void) { CHECK(core.asked == 0 && back == 0 && reads_last_second > 200 && downs == 2 && ups == 2); }

/* the core says it was reset, by its message and by its service coming up again: asked each time */
static void
at_resets(uint64_t ms)
{
	at_start_1s(ms);
	if (ms == 2000) {
		core_was_reset();
	}
	if (ms == 3000) {
		core.online = false;
		core.client->online(core.client->ctx, false);
		gave = false;
	}
	if (ms == 3500) {
		CHECK(core.asked == 2);
		data_pad = CORES;
		core_starts();
	}
}
static void asked_each_time(void) { CHECK(core.asked == 3 && back == 1 && reads_last_second > 200); }

/* a reset said between a question and its answer does not stand for the answer, and is not a reason to ask again */
static void
at_reset_in_between(uint64_t ms)
{
	if (ms == 1000) {
		core_was_reset();
		data_pad = CORES;
	}
	at_start_1s(ms);
}

/* what is not the answer is not taken for a yes */
static void
at_nonsense(uint64_t ms)
{
	core.late_ms = 30;
	if (ms == 1000) {
		core.wrong_first = 1;
		data_pad = CORES;
	}
	at_start_1s(ms);
}
static void second_time(void) { CHECK(core.asked == 2 && back == 1 && reads_last_second > 200); }

/* the core's gestures, unasked, are nothing to ask about */
static void
at_gestures(uint64_t ms)
{
	static const uint8_t gesture[64] = { 1, 0, 0, 0, 0, 0, 0, 0, 4 };

	at_start_1s(ms);
	if (ms == 2000 || ms == 2001) {
		core_says(gesture, sizeof(gesture), 1);
	}
}
static void not_asked_again(void) { CHECK(core.asked == 1 && core.head == core.tail); }

/* the service goes while it is asked: no long wait, and asked again when it is there */
static void
at_goes_away(uint64_t ms)
{
	core.late_ms = ms < 2000 ? 400 : 0;
	at_finger(ms);
	if (ms == 1000 || ms == 3000) {
		core.head = core.tail;
		core_starts();
	}
	if (ms == 1100) {
		core.online = false;
		core.client->online(core.client->ctx, false);
	}
	if (ms == 1500) {
		CHECK(downs == 2);
	}
}
static void asked_twice(void) { CHECK(core.asked == 2 && reads_last_second > 200); }

/* a core that takes no message */
static void
at_deaf(uint64_t ms)
{
	core.deaf = true;
	at_start_1s(ms);
}
static void by_the_pads(void) { CHECK(core.asked == 0 && back == 0 && reads_last_second > 200 && said("though no room") == 1); }

/* the event line is one of the core's pads: with the core off nothing is read there, nor on the bus */
static void core_is_off(void) { CHECK(reads == 0 && core.client == NULL && downs == 0 && said("its pads not touched") == 1); }

/* lga_touch=1 only looks */
static void only_a_look(void) { CHECK(reads == 7 && core.client == NULL && downs == 0); }

static const struct {
	const char *name;
	void (*at)(uint64_t);
	void (*verdict)(void);
	uint32_t touch;
	bool absent;
} all[] = {
	{ "no always-on core", at_finger, no_core, 3, true },
	{ "the core starts", at_start_1s, asked_once, 3, false },
	{ "it takes the pads and gives them back", at_takes_and_gives, given_back, 3, false },
	{ "it takes the pads and refuses for a while", at_refuses, at_last, 3, false },
	{ "it refuses, the pads are SPI's", at_only_says_no, goes_on, 3, false },
	{ "it never answers", at_silent, three_times, 3, false },
	{ "it never answers and has the pads", at_silent_and_gone, left_alone, 3, false },
	{ "it takes the pads later", at_takes_later, got_back, 3, false },
	{ "no core, the pads gone for a while", at_gone_alone, on_again, 3, true },
	{ "it is reset", at_resets, asked_each_time, 3, false },
	{ "it was reset while asked", at_reset_in_between, given_back, 3, false },
	{ "it talks nonsense", at_nonsense, second_time, 3, false },
	{ "it tells gestures", at_gestures, not_asked_again, 3, false },
	{ "it goes away while asked", at_goes_away, asked_twice, 3, false },
	{ "it takes no message", at_deaf, by_the_pads, 3, false },
	{ "a look", NULL, only_a_look, 1, false },
	{ "the core has no power", NULL, core_is_off, 3, false },
};

int
main(int argc, char **argv)
{
	unsigned failed = 0, n = 0;

	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		int status;

		if (argc > 1 && strcmp(argv[1], "alone") == 0 && !all[i].absent) {
			continue;               /* the driver without hakios.lga_touch_bus.c: nobody to ask */
		}
		n++;
		fflush(stdout);
		if (fork() == 0) {
			scenario = all[i].name;
			at = all[i].at;
			verdict = all[i].verdict;
			arg_touch = all[i].touch;
			core_power = all[i].verdict == core_is_off ? 1 : 3;
			core.absent = all[i].absent;
			end_ms = 10000;
			alarm(20);
			test_init();
			test_call(NULL, NULL);
			fail("the thread came back");
		}
		wait(&status);
		if (status != 0) {
			failed++;
			if (!WIFEXITED(status)) {
				printf("lga-touch-test: %s: died of signal %d\n", all[i].name, WTERMSIG(status));
			}
		}
	}
	printf("lga-touch-test: %u scenarios, %u failed\n", n, failed);
	return failed != 0;
}
