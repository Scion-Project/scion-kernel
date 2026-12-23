// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's always-on core (drivers/soc/lga/aoc) on a computer: the driver's files as they stand, on real threads,
 * against the made-up phone and firmware of tools/aoc_model.h; run by tools/lga-aoc-test.sh under the sanitizers. Every
 * scenario is a process of its own, for the driver runs once in a kernel's life.
 *
 * It shows the order, what is written where, that no table, counter or message of the firmware's makes this side read or
 * write outside the shared memory, and that a client survives a crash. It does not show that Google's firmware starts.
 */
#include "aoc_model.h"
#include "hakios.aoc_hwmgr.h"
#include "hakios.aoc_ipc.h"
#include "hakios.lga_aoc.h"

/* ---- the made-up firmware's services ---- */
static void
echoes(struct made_service *v, const uint8_t *m, uint32_t n)
{
	uint8_t back[4096];

	for (uint32_t i = 0; i < n; i++) {
		back[i] = (uint8_t)(m[i] ^ 0x20);
	}
	if (n > 1 && m[0] == 'B') {                     /* asked for more than fits a client's room */
		n = 200;
	}
	while (!model_says(v, back, n) && !M.stop) {
		usleep(50);
	}
	model_rings((v->flags & 0x10000000) != 0 ? (v->flags >> 8) & 0xff : v->flags & 0xff);
}
static struct made_service made[] = {
	{ .name = "echo", .flags = 3, .from_slots = 7, .from_size = 264, .to_slots = 5, .to_size = 72, .hears = echoes },
	{ .name = "stream", .flags = 0x00010000 | 4, .from_slots = 1, .from_size = 4099, .to_slots = 1, .to_size = 3001 },
	{ .name = "pushed", .flags = 0x01010000 | 5, .to_slots = 1, .to_size = 512 },
	{ .name = "elsewhere", .flags = 0x10000000 | 7 << 8 | 6, .from_slots = 4, .from_size = 64, .to_slots = 4, .to_size = 64, .hears = echoes },
	{ .name = "memory", .flags = 0x00020000 | 8, .from_slots = 1, .from_size = 64 },
	{ .name = "echo2", .flags = 3, .from_slots = 4, .from_size = 64, .to_slots = 4, .to_size = 64, .hears = echoes },
	{ .name = "crooked", .flags = 9, .from_slots = 0x1000, .from_size = 0x10000, .to_slots = 1, .to_size = 64 },
};
#define MADE (sizeof(made) / sizeof(made[0]))

/* ---- a client ---- */
struct seen {
	struct lga_aoc_port *port;
	_Atomic unsigned on, off, arrived;
	_Atomic bool wrong;
};
static void
online(void *ctx, bool on)
{
	struct seen *s = ctx;

	s->wrong |= on ? s->on != s->off : s->on != s->off + 1;
	(*(on ? &s->on : &s->off))++;
}
static void
arrived(void *ctx)
{
	struct seen *s = ctx;

	s->wrong |= s->on != s->off + 1;
	s->arrived++;
}
static bool IS(const char *why, const char *text) { return why != NULL && strstr(why, text) != NULL; }

/* ---- scenarios ---- */
static void
over(const char *text)
{
	CHECK(UNTIL(told("is over"), 120000), "it comes to an end");
	CHECK(told(text), text);
}

static void
no_argument(void)
{
	struct lga_aoc_client c = { "echo", NULL, NULL, NULL };
	struct lga_aoc_port *p;
	struct lga_aoc_about a;

	model_boots();
	IOSleep(5000);
	CHECK(said_n == 0 && M.opens == 0, "without lga_aoc= nothing is said and nothing is touched");
	CHECK(IS(hakios_lga_aoc_open(&c, &p), "lga_aoc=5") && p == NULL, "nor used");
	CHECK(!hakios_lga_aoc_about(&a), "nor does it run");
}
static void
untouched(void)
{
	CHECK(M.state == 0 && M.starts == 0 && !M.reset_written && M.reset == 0x15, "nothing is started or let go");
	for (int i = 0; i < 20; i++) {
		CHECK(M.bell[i].config == 0 && M.bell[i].handler == NULL, "no doorbell is touched");
	}
	CHECK(M.aoc[SHARED] == 0xa5 && M.aoc[0x20000] == 0xa5, "nor its memory");
}
static void
step_1(void)
{
	arg("lga_aoc", 1);
	M.rail[0] = false;
	model_boots();
	over("step 4 would stop: the sensors' supplies are off");
	CHECK(!told("state 0 (") && M.opens == 0, "nobody is asked");
	untouched();
}
static void
step_2(void)
{
	arg("lga_aoc", 2);
	model_boots();
	over("asked: state 0 (");
	CHECK(told("find what it needs"), "and all is there");
	CHECK(M.opens == 0, "no file is read");
	untouched();
}
static void
step_3(void)
{
	arg("lga_aoc", 3);
	model_boots();
	over("firmware made-up-1, 37701 bytes behind a header of 4096; its memory shared from 1c00000 on");
	untouched();
}
static void
step_4(void)
{
	struct lga_aoc_client c = { "echo", NULL, NULL, NULL };
	struct lga_aoc_port *p;
	struct lga_aoc_about a;

	arg("lga_aoc", 4);
	model_boots();
	CHECK(UNTIL(told("THE ALWAYS-ON CORE RUNS"), 90000), "it runs");
	CHECK(IS(hakios_lga_aoc_open(&c, &p), "lga_aoc=5"), "and is nobody's to use");
	CHECK(hakios_lga_aoc_about(&a) && a.firmware == 0x1234 && a.hardware == 0x50 && a.services == 5 && a.starts == 1 &&
	    a.crashes == 0 && a.clock_offset == 0x456789abcdefull && strcmp(a.firmware_name, "made-up-firmware") == 0, "what it says of itself");
	CHECK(told("service 6 crooked: data outside the shared memory") && told("service 4 memory: a kind of service") && told("2 left out"),
	    "two services are left out, with the reason");
	CHECK(told("its reset was 15 and is 0"), "the reset is let go and said");
}
static void
not_the_phone(void)
{
	arg("lga_aoc", 5);
	M.is_phone = false;
	model_boots();
	CHECK(UNTIL(told("this is not the phone"), 30000), "QEMU is not the phone");
	untouched();
}
static void
no_power(void)
{
	arg("lga_aoc", 5);
	M.power = 0;
	model_boots();
	over("has no power");
	untouched();
}
static void
no_supplies(void)
{
	arg("lga_aoc", 5);
	M.rail[1] = false;
	model_boots();
	over("are not switched on without lga_aoc_power=1");
	CHECK(!M.rail[1], "and it is still off");
	untouched();
}
static void
supplies(void)
{
	arg("lga_aoc", 4);
	arg("lga_aoc_power", 1);
	M.rail[0] = M.rail[1] = false;
	model_boots();
	CHECK(UNTIL(told("THE ALWAYS-ON CORE RUNS"), 90000), "with leave they are switched on, and it runs");
}
static void
running_before(void)
{
	arg("lga_aoc", 5);
	M.state = 2;
	model_boots();
	over("not the state it should be in");
	CHECK(M.aoc[SHARED] == 0xa5 && M.aoc[0x20000] == 0xa5 && !M.reset_written && M.shutdowns == 0, "one that runs is not written over");
}
static void
ram_of_the_kernel(void)
{
	arg("lga_aoc", 5);
	kernels_page = (uint64_t)AOC_MEMORY_PA + AOC_MEMORY_SIZE - PAGE_SIZE;
	model_boots();
	over("in use as this kernel's own");
	CHECK(M.aoc[SHARED] == 0xa5 && M.aoc[0x20000] == 0xa5 && M.starts == 0, "the kernel's memory is not written over");
}
static void
no_storage(void)
{
	arg("lga_aoc", 5);
	M.no_storage = true;
	model_boots();
	over("no firmware from the phone's own vendor partition");
	untouched();
}
static void
refused(void)
{
	struct lga_aoc_about a;

	arg("lga_aoc", 5);
	M.image_bad = true;
	model_boots();
	over("the security processor: authentication failed");
	CHECK(M.starts == 0 && M.unloads == 0 && told("taken down: it is empty"), "a refused image is never started");
	CHECK(!hakios_lga_aoc_about(&a) && M.bell[0].handler == NULL, "and everything is given back");
}
static void
start_refused(void)
{
	arg("lga_aoc", 5);
	M.start_refused = true;
	model_boots();
	over("the trusted service refuses");
	CHECK(M.unloads == 1 && M.state == 0, "an image that is not started is let go");
}
static void
silent(void)
{
	struct lga_aoc_about a;

	arg("lga_aoc", 5);
	arg("lga_aoc_restart", 3);
	M.silent = true;
	model_boots();
	over("it was told to start and never said anything");
	CHECK(told("the shared memory starts with a0cda7a 1c 15c 1001, a dump is not"), "what is there is said");
	CHECK(M.starts == 1 && M.shutdowns == 1 && M.unloads == 1 && M.state == 0, "it is taken down, and not tried again");
	CHECK(!hakios_lga_aoc_about(&a), "and does not run");
}
static void
stuck(void)
{
	struct lga_aoc_about a;

	arg("lga_aoc", 5);
	arg("lga_aoc_restart", 3);
	M.silent = M.keeps_running = true;
	model_boots();
	over("taken down: not the state it should be in");
	CHECK(hakios_lga_aoc_about(&a) && M.unloads == 0, "one that does not stop still counts as running: its pads may be its own");
}
static void
post_quantum(void)
{
	arg("lga_aoc", 4);
	make_file(2);
	model_boots();
	CHECK(UNTIL(told("THE ALWAYS-ON CORE RUNS"), 90000), "the longer header too");
	CHECK(told("header of 20480 with post-quantum signatures"), "and it is said");
}

static void
talk(void)
{
	struct seen e = { 0 }, s = { 0 }, w = { 0 }, x = { 0 }, n = { 0 };
	const struct lga_aoc_client ce = { "echo", online, arrived, &e }, cs = { "stream", online, arrived, &s },
	    cw = { "elsewhere", online, arrived, &w }, cx = { "pushed", online, arrived, &x }, cn = { "nowhere", online, arrived, &n },
	    long_name = { "a-name-that-is-longer-than-the-firmware-can-have", online, arrived, &n };
	struct lga_aoc_level l;
	uint8_t out[4200], in[4200];
	uint32_t got, total, k;
	struct lga_aoc_port *more[20];

	arg("lga_aoc", 5);
	CHECK(IS(hakios_lga_aoc_open(&ce, &e.port), "lga_aoc=5"), "before the kernel has read its arguments");
	model_boots();
	CHECK(IS(hakios_lga_aoc_open(&long_name, &n.port), "no service can have that name"), "a name too long");
	CHECK(hakios_lga_aoc_open(&ce, &e.port) == NULL && hakios_lga_aoc_open(&cn, &n.port) == NULL &&
	    hakios_lga_aoc_open(&cw, &w.port) == NULL && hakios_lga_aoc_open(&cx, &x.port) == NULL, "opened before it runs");
	CHECK(IS(hakios_lga_aoc_send(e.port, "x", 1, 0), "does not run"), "and nothing goes yet");
	CHECK(IS(hakios_lga_aoc_receive(e.port, in, 10, &got, 1000), "does not run") && got == 0, "or comes");
	CHECK(IS(hakios_lga_aoc_level(e.port, &l), "does not run") && IS(hakios_lga_aoc_discard(e.port), "does not run"), "or is counted");
	CHECK(UNTIL(e.on == 1 && w.on == 1 && x.on == 1, 90000), "online");
	CHECK(hakios_lga_aoc_open(&cs, &s.port) == NULL && UNTIL(s.on == 1, 500), "one opened later too, at once");

	/* the queue: messages of every length, over the end of the slots and of the counters */
	CHECK(hakios_lga_aoc_level(e.port, &l) == NULL && !l.ring && l.message_max == 64 && l.to_size == 5 && l.from_size == 7, "a queue's sizes");
	for (k = 0; k < 200; k++) {
		uint32_t len = 1 + k % 64;

		for (uint32_t i = 0; i < len; i++) {
			out[i] = (uint8_t)(i + k);
		}
		out[0] = 'A';
		CHECK(hakios_lga_aoc_send(e.port, out, len, 1000) == NULL, "sent");
		CHECK(hakios_lga_aoc_receive(e.port, in, sizeof(in), &got, 4000) == NULL && got == len, "and answered");
		for (uint32_t i = 0; i < got; i++) {
			if (in[i] != (out[i] ^ 0x20)) {
				CHECK(false, "with the right bytes");
				break;
			}
		}
	}
	CHECK(e.arrived >= 150 && M.rings[3] == 200, "each with its bell, both ways");
	CHECK(IS(hakios_lga_aoc_send(e.port, out, 65, 0), "more than the service takes") && IS(hakios_lga_aoc_send(e.port, out, 0, 0), "nothing to send"),
	    "a message too long, or none");
	CHECK(hakios_lga_aoc_send(e.port, "BB", 2, 0) == NULL, "a long answer asked for");
	CHECK(IS(hakios_lga_aoc_receive(e.port, in, 100, &got, 4000), "longer than there is room for") && got == 0, "is refused");
	CHECK(hakios_lga_aoc_receive(e.port, in, 100, &got, 100) == NULL && got == 0, "and gone");
	for (k = 0; k < 6; k++) {
		CHECK(hakios_lga_aoc_send(e.port, "AB", 2, 1000) == NULL, "six at once");
	}
	CHECK(UNTIL(hakios_lga_aoc_level(e.port, &l) == NULL && l.from_waiting == 6, 4000), "six wait");
	CHECK(hakios_lga_aoc_discard(e.port) == NULL && hakios_lga_aoc_receive(e.port, in, 100, &got, 0) == NULL && got == 0, "and are thrown away");

	/* a service that rings another bell than it hears */
	CHECK(hakios_lga_aoc_send(w.port, "Abc", 3, 0) == NULL && hakios_lga_aoc_receive(w.port, in, 60, &got, 4000) == NULL && got == 3 &&
	    memcmp(in, "aBC", 3) == 0, "two bells of one service");
	CHECK(UNTIL(w.arrived == 1, 1000) && M.rings[6] == 1 && M.rings[7] == 0, "each its own");

	/* the stream: whole or not at all, over its end */
	CHECK(hakios_lga_aoc_level(s.port, &l) == NULL && l.ring && l.to_size == 3001 && l.from_size == 4099 && l.message_max == 0, "a stream's sizes");
	uint8_t stamp_out = 0, stamp_in = 0, back_out = 0, back_in = 0;
	bool same = true;
	for (k = 0; k < 60; k++) {
		uint32_t len = 1 + k * 37 % 2900;

		for (uint32_t i = 0; i < len; i++) {
			out[i] = stamp_out++;
		}
		CHECK(hakios_lga_aoc_send(s.port, out, len, 0) == NULL, "a piece goes in whole");
		pthread_mutex_lock(&M.lock);
		CHECK(model_takes(&made[1], in, 4000) == len, "and arrives whole");
		pthread_mutex_unlock(&M.lock);
		for (uint32_t i = 0; i < len; i++) {
			same &= in[i] == stamp_in++;
		}
		for (uint32_t i = 0; i < len; i++) {
			out[i] = back_out++;
		}
		CHECK(model_says(&made[1], out, len), "the other way");
		for (total = 0; total < len; total += got) {
			CHECK(hakios_lga_aoc_receive(s.port, in, 777, &got, 0) == NULL && got != 0 && got <= 777, "in pieces");
			for (uint32_t i = 0; i < got; i++) {
				same &= in[i] == back_in++;
			}
			if (got == 0) {
				break;
			}
		}
	}
	CHECK(same, "every byte in its order");
	CHECK(M.rings[4] == 0, "a stream does not ring");
	CHECK(hakios_lga_aoc_send(s.port, out, 3000, 0) == NULL, "nearly full");
	CHECK(IS(hakios_lga_aoc_send(s.port, out, 2, 60), "does not take"), "two more do not go in, not even one of them");
	CHECK(hakios_lga_aoc_level(s.port, &l) == NULL && l.to_waiting == 3000, "it is as it was");
	CHECK(hakios_lga_aoc_send(x.port, out, 100, 0) == NULL && M.rings[5] == 1, "a pushed one rings");
	CHECK(IS(hakios_lga_aoc_receive(x.port, in, 10, &got, 0), "says nothing"), "a direction it does not have");

	/* counters that cannot be */
	*model_word(made[1].at + 56) = (*model_word(made[1].at + 56) + 9999) % 4099;    /* a firmware that did not wait */
	*model_word(made[1].at + 48) += 9999;
	CHECK(IS(hakios_lga_aoc_receive(s.port, in, 100, &got, 0), "some is lost") && got == 0, "more than fits is thrown away");
	CHECK(model_says(&made[1], "again", 5) && hakios_lga_aoc_receive(s.port, in, 100, &got, 0) == NULL && got == 5 &&
	    memcmp(in, "again", 5) == 0, "and it goes on");
	*model_word(made[1].at + 80) += 5;
	*model_word(made[1].at + 80) += 9999;
	CHECK(IS(hakios_lga_aoc_send(s.port, out, 1, 0), "make no sense"), "nothing is sent on counters that cannot be");

	CHECK(n.on == 0 && !e.wrong && !s.wrong && !w.wrong, "a service that is not there stays away; the rest in order");
	/* ports are given back, and there is an end to them */
	hakios_lga_aoc_close(n.port);
	hakios_lga_aoc_close(x.port);
	hakios_lga_aoc_close(w.port);
	for (k = 0; k < 14; k++) {
		CHECK(hakios_lga_aoc_open(&cn, &more[k]) == NULL, "sixteen in all");
	}
	CHECK(IS(hakios_lga_aoc_open(&cn, &more[k]), "every port"), "and no more");
	for (k = 0; k < 14; k++) {
		hakios_lga_aoc_close(more[k]);
	}
	k = w.arrived;
	CHECK(M.bad == 0 && w.arrived == k, "a closed port hears nothing");
}

static struct seen crash_e;
static struct { const char *_Atomic why; _Atomic bool done; } sleeper;
static void *
sleeps(__unused void *unused)
{
	uint8_t in[64];
	uint32_t got;

	sleeper.why = hakios_lga_aoc_receive(crash_e.port, in, sizeof(in), &got, 60000);
	sleeper.done = true;
	return NULL;
}
static void
crash_run(bool new_layout, unsigned restarts)
{
	const struct lga_aoc_client c = { "echo", online, arrived, &crash_e };
	struct lga_aoc_about a;
	pthread_t t;
	uint8_t in[64];
	uint32_t got;

	arg("lga_aoc", 5);
	if (restarts != 0) {
		arg("lga_aoc_restart", restarts);
	}
	model_boots();
	CHECK(hakios_lga_aoc_open(&c, &crash_e.port) == NULL && UNTIL(crash_e.on == 1, 90000), "it runs");
	pthread_create(&t, NULL, sleeps, NULL);
	IOSleep(200);
	model_crashes("a made-up reason\n", new_layout);
	CHECK(UNTIL(crash_e.off == 1, 5000), "offline");
	CHECK(UNTIL(sleeper.done, 1000) && IS(sleeper.why, "does not run"), "whoever waits is told at once");
	pthread_join(t, NULL);
	CHECK(UNTIL(told("its own words: a made-up reason"), 30000), "its own words");
	if (restarts == 0) {
		over("it is not started again");
		CHECK(!hakios_lga_aoc_about(&a) && a.crashes == 1 && a.starts == 1, "counted");
		CHECK(M.state == 0 && M.starts == 1 && M.shutdowns == 1 && M.unloads == 1, "taken down");
		return;
	}
	CHECK(UNTIL(crash_e.on == 2, 90000), "and again");
	CHECK(hakios_lga_aoc_send(crash_e.port, "Az", 2, 0) == NULL && hakios_lga_aoc_receive(crash_e.port, in, 64, &got, 4000) == NULL && got == 2 &&
	    in[1] == 'Z', "the same port goes on");
	CHECK(hakios_lga_aoc_about(&a) && a.crashes == 1 && a.starts == 2 && !crash_e.wrong, "counted");
	/* the second time a client says so */
	hakios_lga_aoc_unresponsive(crash_e.port, "no answer");
	CHECK(UNTIL(told("echo: no answer"), 90000), "a client's word is enough");
	over("it is not started again");
	CHECK(M.starts == 2 && M.unloads == 2, "as often as it may, and no more");
}
static void crash_once(void) { crash_run(false, 0); }
static void crash_again(void) { crash_run(true, 1); }
static void
magic_gone(void)
{
	arg("lga_aoc", 5);
	model_boots();
	CHECK(UNTIL(told("THE ALWAYS-ON CORE RUNS"), 90000), "it runs");
	*model_word(0) = 0;
	over("it is not started again");
	CHECK(told("its shared memory is gone") && told("its own words: none"), "noticed without a bell");
}
static void
no_interrupts(void)
{
	const struct lga_aoc_client c = { "echo", online, arrived, &crash_e };
	uint8_t in[64];
	uint32_t got;

	arg("lga_aoc", 5);
	M.no_interrupts = true;
	model_boots();
	CHECK(hakios_lga_aoc_open(&c, &crash_e.port) == NULL && UNTIL(crash_e.on == 1, 90000), "it runs without them");
	CHECK(hakios_lga_aoc_send(crash_e.port, "Az", 2, 0) == NULL && hakios_lga_aoc_receive(crash_e.port, in, 64, &got, 4000) == NULL && got == 2, "and talks");
	CHECK(UNTIL(crash_e.arrived == 1, 100) && told("without an interrupt: fffff"), "by looking");
}
static void
stuck_line(void)
{
	arg("lga_aoc", 5);
	model_boots();
	CHECK(UNTIL(told("THE ALWAYS-ON CORE RUNS"), 90000), "it runs");
	/* a line up with no event behind it */
	for (int i = 0; i < 1000 && !M.bell[2].masked; i++) {
		void (*handler)(void *, uint32_t) = M.bell[2].handler;

		if (handler != NULL) {
			handler(NULL, 34);
		}
	}
	CHECK(M.bell[2].masked && !M.bell[3].masked, "the line is held back, and no other");
}

/* ---- the headers alone ---- */
static void
images(void)
{
	struct aoc_image i;
	uint8_t *b;

	make_file(1);
	b = M.file + 4096;
	CHECK(aoc_image_read(M.file, M.file_size, &i) == NULL && i.shared == SHARED && i.body_size == BODY && aoc_image_header_at(&i) == SHARED - 4096, "a good one");
#define SPOIL(at, v, text) do { uint32_t was_ = get32(at); put32(at, v); \
	CHECK(IS(aoc_image_read(M.file, M.file_size, &i), text), text " (" #at ")"); put32(at, was_); } while (0)
	SPOIL(M.file, 0, "without a signature");
	SPOIL(M.file, 3, "does not know");
	SPOIL(b, 0xaabbccde, "no image");
	SPOIL(b + 24, BODY, "parts it does not have");
	SPOIL(b + 28, 0xfffff001, "parts it does not have");
	SPOIL(b + 32, 0xffffffff, "parts it does not have");
	SPOIL(b + 36, BODY, "parts it does not have");
	SPOIL(b + 48, 0x01616161, "not text");
	SPOIL(M.file + 2548, 0x8d201000, "another place");
	SPOIL(b + 12, 0x3000000, "does not fit");
	SPOIL(b + 12, 0x1c00800, "does not fit");
	SPOIL(b + 12, 0, "does not fit");
	SPOIL(b + 12, 0x9000, "does not fit");
	SPOIL(b + 12, 0xa000, "does not fit");          /* the body would reach into its header's place */
	put32(b + 12, 0xb000);
	CHECK(aoc_image_read(M.file, M.file_size, &i) == NULL, "just enough");
	put32(b + 4, 2);
	CHECK(aoc_image_read(M.file, M.file_size, &i) == NULL && !i.release, "not a release");
	memset(b + 48, 'v', 64);
	CHECK(IS(aoc_image_read(M.file, M.file_size, &i), "without an end"), "a version without an end");
	for (uint32_t n = 0; n < 4096 + 200; n += 13) {
		uint8_t *cut = malloc(n + 1);

		memcpy(cut, M.file, n);
		CHECK(aoc_image_read(cut, n, &i) != NULL, "a file cut off");
		free(cut);
	}
	CHECK(aoc_image_read(M.file, 0x3000001, &i) != NULL, "one longer than the memory");
}

/* tables of every kind of nonsense: nothing outside the shared memory may be touched (the sanitizers watch the block) */
static void
nonsense(void)
{
	enum { ROOM = 8192 };
	uint8_t *block = malloc(ROOM);
	struct aoc_ipc m = { block, ROOM };
	uint32_t seed = 1, good = 0;

	for (unsigned round = 0; round < 60000; round++) {
		struct aoc_control c;
		struct aoc_service s;
		uint8_t buffer[300];
		uint32_t n;
		bool done;

		for (uint32_t i = 0; i < 1024; i += 4) {
			seed = seed * 1103515245 + 12345;
			put32(block + i, round % 3 == 0 ? seed : (seed >> 16) % (round % 3 == 1 ? 9000 : 300));
		}
		put32(block, AOC_IPC_MAGIC);
		if (round % 2) {
			put32(block + 24, 1 + seed % 3);
			put32(block + 28, 92 + 4 * (seed % 4));
			put32(block + 32, 140);
		}
		if (aoc_ipc_control(&m, &c) != NULL) {
			continue;
		}
		for (uint32_t i = 0; i < c.services && i < 4; i++) {
			if (round % 2) {
				uint32_t at = 140 + i * c.stride;

				strcpy((char *)block + at, "name");
				put32(block + at + 32, (seed >> 7) % 20 | (seed >> 13) % 2 << 16);
				if ((seed >> 13) % 2) {
					put32(block + at + 44, 1);
					put32(block + at + 72, 1);
				}
			}
			if (aoc_ipc_service(&m, &c, i, &s) != NULL) {
				continue;
			}
			good++;
			for (int again = 0; again < 3; again++) {
				(void)aoc_way_send(&m, &s.to, buffer, 1 + seed % 200, &done);
				if (aoc_way_receive(&m, &s.from, buffer, sizeof(buffer), &n) != NULL && n != 0) {
					CHECK(false, "a failure with bytes");
				}
				if (n > sizeof(buffer)) {
					CHECK(false, "more than there was room for");
				}
				aoc_way_drop(&m, &s.from);
			}
		}
	}
	CHECK(good > 500, "enough of them were good enough to be used");
	for (uint32_t at = 0; at < ROOM + 40; at += 4) {
		char text[AOC_CRASH_TEXT];

		memset(block, 0xff, ROOM);
		if (at + 12 <= ROOM) {
			memcpy(block + at, "AOCDUMP", 8);
			put32(block + at + 8, 1);
		}
		aoc_crash_text(&m, at, text);
		CHECK(text[0] == 0, "a dump that is not one");
	}
	free(block);
}

static void
one_table(void)
{
	uint8_t block[1024];
	struct aoc_ipc m = { block, sizeof(block) };
	struct aoc_control c;
	struct aoc_service s;

#define FRESH() do { memset(block, 0, sizeof(block)); put32(block, AOC_IPC_MAGIC); put32(block + 24, 1); put32(block + 28, 92); \
	put32(block + 32, 140); strcpy((char *)block + 140, "one"); put32(block + 172, 4); put32(block + 176, 512); \
	put32(block + 180, 64); put32(block + 184, 2); } while (0)
#define TABLE(at, v, text) do { const char *w_; FRESH(); put32(block + (at), v); w_ = aoc_ipc_control(&m, &c); \
	w_ = w_ != NULL ? w_ : aoc_ipc_service(&m, &c, 0, &s); CHECK(IS(w_, text), text " (" #at ")"); } while (0)
	FRESH();
	CHECK(aoc_ipc_control(&m, &c) == NULL && aoc_ipc_service(&m, &c, 0, &s) == NULL && s.bell_out == 4 && s.bell_in == 4, "a good table");
	{
		uint8_t to[300];
		uint32_t n = 7;

		for (uint32_t said = 56; said <= 57; said++) {  /* a slot of 64 bytes, its header 8 of them */
			put32(block + s.from.counters + AOC_SENT, said - 55);
			put32(block + s.from.data + (said - 56) * 64, said);
			CHECK((aoc_way_receive(&m, &s.from, to, sizeof(to), &n) == NULL) == (said == 56) && n == (said == 56 ? 56 : 0),
			    "a message as long as its slot, and one longer");
		}
	}
	FRESH();
	CHECK(IS(aoc_ipc_service(&m, &c, 1, &s), "no such service"), "one after the last");
	put32(block + 172, 3u << 19 | 4);
	CHECK(aoc_ipc_service(&m, &c, 0, &s) == NULL && s.bell_out == 3, "a bell in the older place");
	TABLE(0, 0, "not running");
	TABLE(24, 0, "a number of services");
	TABLE(24, 201, "a number of services");
	TABLE(28, 88, "services outside");
	TABLE(28, 93, "services outside");
	TABLE(32, 136, "services outside");
	TABLE(32, 936, "services outside");
	TABLE(32, 0xfffffffc, "services outside");
	TABLE(140, 0, "without a letter");
	TABLE(140, 0x00610a61, "not text");
	TABLE(172, 20, "a doorbell there is not");
	TABLE(172, 0x10000000 | 2 << 8 | 20, "a doorbell there is not");
	TABLE(172, 0x10000000 | 20 << 8, "a doorbell there is not");
	TABLE(172, 2 << 16, "a kind of service");
	TABLE(176, 136, "data outside");
	TABLE(176, 900, "data outside");
	TABLE(176, 514, "slots that cannot be");
	TABLE(180, 8, "slots that cannot be");
	TABLE(180, 66, "slots that cannot be");
	TABLE(180, 0x80000000, "data outside");
	TABLE(184, 0, "without a direction");
	TABLE(184, 0x10001, "slots that cannot be");
	FRESH();
	put32(block + 172, 1 << 16);
	CHECK(IS(aoc_ipc_service(&m, &c, 0, &s), "slots that cannot be"), "a stream of two slots");
	FRESH();
	memset(block + 140, 'n', 32);
	CHECK(IS(aoc_ipc_service(&m, &c, 0, &s), "without an end"), "a name without an end");
}

static void
answers(void)
{
	uint32_t m[2], state, good[3] = { 0x80000001, 0, 2 }, let_go[2] = { 0x80000002, 0 };

	CHECK(aoc_hwmgr_ask(AOC_ASK_STATE, m) == 8 && m[0] == 1 && m[1] == 0, "state");
	CHECK(aoc_hwmgr_ask(AOC_ASK_START, m) == 8 && m[0] == 1 && m[1] == 1, "start");
	CHECK(aoc_hwmgr_ask(AOC_ASK_SHUTDOWN, m) == 8 && m[0] == 1 && m[1] == 4, "shut down");
	CHECK(aoc_hwmgr_ask(AOC_ASK_UNLOAD, m) == 4 && m[0] == 2, "let go");
	for (int i = 4; i < 300; i++) {
		CHECK(aoc_hwmgr_ask((enum aoc_ask)i, m) == 0, "nothing else");
	}
	CHECK(aoc_hwmgr_answer(AOC_ASK_START, good, 12, &state) == NULL && state == 2, "an answer");
	CHECK(aoc_hwmgr_answer(AOC_ASK_START, good, 8, &state) != NULL && aoc_hwmgr_answer(AOC_ASK_START, good, 4, &state) != NULL, "cut off");
	CHECK(aoc_hwmgr_answer(AOC_ASK_UNLOAD, good, 8, &state) != NULL, "to something else");
	CHECK(aoc_hwmgr_answer(AOC_ASK_UNLOAD, let_go, 8, &state) == NULL && state == 0, "let go");
	good[2] = 3;
	CHECK(aoc_hwmgr_answer(AOC_ASK_START, good, 12, &state) != NULL, "a state without a name");
	good[2] = 2;
	good[1] = 7;
	CHECK(aoc_hwmgr_answer(AOC_ASK_START, good, 12, &state) != NULL && state == 0 && aoc_hwmgr_answer(AOC_ASK_START, good, 8, &state) != NULL, "an error");
}

static const struct scenario scenarios[] = {
	{ "images", images }, { "nonsense", nonsense }, { "one table", one_table }, { "answers", answers },
	{ "no argument", no_argument }, { "step 1", step_1 }, { "step 2", step_2 }, { "step 3", step_3 }, { "step 4", step_4 },
	{ "not the phone", not_the_phone }, { "no power", no_power }, { "no supplies", no_supplies }, { "supplies", supplies },
	{ "running before", running_before }, { "the kernel's memory", ram_of_the_kernel }, { "no storage", no_storage },
	{ "refused", refused }, { "start refused", start_refused }, { "silent", silent }, { "stuck", stuck },
	{ "post-quantum", post_quantum }, { "talk", talk }, { "crash", crash_once }, { "crash and start", crash_again },
	{ "magic gone", magic_gone }, { "no interrupts", no_interrupts }, { "stuck line", stuck_line },
};
int
main(int argc, char **argv)
{
	return model_scenarios(argc, argv, "lga_aoc_test", scenarios, sizeof(scenarios) / sizeof(scenarios[0]), made, MADE);
}
