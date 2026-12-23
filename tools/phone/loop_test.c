/* SPDX-License-Identifier: MIT-0 */
/*
 * loop_test.c: scion-phoned's loop (userland/src/phone/phone_loop.c) with real sockets on this machine: programs that say half a
 * line, too much, that do not read or go away, and a device that is a socket too (whole messages). usage: tools/phone-test.sh
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include "phone_loop.h"

/* the kernel's device: whole messages, one read each. macOS has no SOCK_SEQPACKET here; its datagrams between two are the same but for the end */
#ifdef __APPLE__
#define ONE_BY_ONE      SOCK_DGRAM
#else
#define ONE_BY_ONE      SOCK_SEQPACKET
#endif

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { fprintf(stderr, "loop_test: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static struct phone_loop loop;
static struct phone_service service;
static struct phone_state state = { .power = PHONE_RADIO_ON, .pin_tries = -1, .puk_tries = -1, .bars = 3 };
static struct phone_call call;
static uint8_t may = PHONE_FOR_CALLS;
static uint64_t clock_ms = 1000;
static unsigned here, gone, messages, woken, tones, ticks;
static uint32_t last_n;
static char dialled[PHONE_NUMBER], path[300];
static int device;                      /* the modem's end */

static uint64_t t_now(void) { return clock_ms++; }
static int64_t t_wall(void) { return 1790000000; }
static uint8_t t_may(int fd) { CHECK(fd >= 0); return may; }
static void t_woken(struct phone_loop *l) { CHECK(l == &loop); woken++; }

static void m_heard(void *b, const uint8_t *m, uint32_t n, uint64_t t) { (void)b; (void)t; CHECK(m[0] != 0xff); messages++; last_n = n; }
static void m_modem(void *b, bool h, uint64_t t) { (void)b; (void)t; here += h; gone += !h; }
static void m_tick(void *b, uint64_t t) { (void)b; (void)t; ticks++; }
static enum phone_result m_radio(void *b, bool on, uint64_t t) { (void)b; (void)on; (void)t; return PHONE_OK; }
static enum phone_result m_pin(void *b, const char *d, uint64_t t) { (void)b; (void)d; (void)t; return PHONE_OK; }
static enum phone_result m_dial(void *b, const char *d, uint8_t *id, uint64_t t) { (void)b; (void)t; strcpy(dialled, d); *id = 5; return PHONE_OK; }
static enum phone_result m_id(void *b, uint8_t id, uint64_t t) { (void)b; (void)id; (void)t; return PHONE_NOT_NOW; }
static enum phone_result m_tone(void *b, uint8_t id, char d, uint64_t t) { (void)b; (void)id; (void)d; (void)t; tones++; return PHONE_OK; }
static enum phone_result m_mute(void *b, bool on, uint64_t t) { (void)b; (void)on; (void)t; return PHONE_REFUSED; }
static enum phone_result m_send(void *b, uint32_t g, const uint8_t *p, uint32_t n, uint64_t t) { (void)b; (void)g; (void)p; (void)n; (void)t; return PHONE_OK; }
static const struct phone_state *m_state(void *b) { (void)b; return &state; }
static const struct phone_call *m_call(void *b, unsigned i) { (void)b; return i == 0 && call.id != 0 ? &call : NULL; }
static const struct phone_backend back = { .name = "made up", .heard = m_heard, .modem = m_modem, .tick = m_tick, .radio = m_radio, .pin = m_pin,
	.dial = m_dial, .answer = m_id, .hang_up = m_id, .tone = m_tone, .mute = m_mute, .send_text = m_send, .state = m_state, .call = m_call };

static bool h_write(void *a, const uint8_t *m, uint32_t n) { return phone_loop_write(a, m, n); }
static void h_line(void *a, uint32_t c, const char *line) { phone_loop_line(a, c, line); }
static uint32_t h_keep(void *a, const uint8_t *p, uint32_t n) { (void)a; (void)p; (void)n; return 0; }
static void h_forget(void *a, uint32_t id) { (void)a; (void)id; }
static void h_notice(void *a, enum phone_notice w, int t) { (void)a; (void)w; (void)t; }
static void h_log(void *a, const char *line) { (void)a; (void)line; }

static void
around(unsigned n)
{
	while (n-- != 0) {
		CHECK(phone_loop_once(&loop));
	}
}

/* a program comes */
static int
come(void)
{
	struct sockaddr_un at = { .sun_family = AF_UNIX };
	int fd = socket(AF_UNIX, SOCK_STREAM, 0), room = 1 << 18;

	strcpy(at.sun_path, path);
	CHECK(setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &room, sizeof(room)) == 0);    /* (macOS gives 8 KiB by itself) */
	CHECK(connect(fd, (struct sockaddr *)&at, sizeof(at)) == 0);
	CHECK(fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
	around(1);
	return fd;
}

static void say(int fd, const char *text) { CHECK(send(fd, text, strlen(text), 0) == (ssize_t)strlen(text)); around(1); }

/* what it has been told; NULL: it was thrown out */
static const char *
told(int fd)
{
	static char text[4096];
	ssize_t n = recv(fd, text, sizeof(text) - 1, 0);

	if (n == 0 || (n < 0 && errno != EAGAIN)) {
		return NULL;
	}
	text[n < 0 ? 0 : n] = 0;
	return text;
}

static unsigned
inside(void)
{
	unsigned n = 0;

	for (unsigned i = 0; i < PHONE_CLIENTS; i++) {
		n += loop.client[i].fd >= 0;
	}
	return n;
}

static void
programs(void)
{
	static char big[PHONE_IN + 100];
	int a, b, many[PHONE_CLIENTS + 1];
	struct stat st;

	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0666);
	/* one nobody knows */
	may = 0;
	a = come();
	CHECK(told(a) == NULL && inside() == 0);
	close(a);
	may = PHONE_FOR_CALLS;

	/* half a line, the other half with the next line; two in one */
	a = come();
	CHECK(inside() == 1 && strcmp(told(a), "") == 0);
	say(a, "H ca");
	CHECK(strcmp(told(a), "") == 0);
	say(a, "lls\nD +353");
	CHECK(strncmp(told(a), "S 3 0 0 0 3 ", 12) == 0 && dialled[0] == 0);
	say(a, "1\nT 5 1\nT 5 2\n");
	CHECK(strcmp(dialled, "+3531") == 0 && tones == 2 && strcmp(told(a), "F D ok 5\n") == 0);
	say(a, "D +35312345678\n");
	CHECK(strcmp(dialled, "+35312345678") == 0 && strcmp(told(a), "F D ok 5\n") == 0);
	/* nothing of a number is left in the daemon's memory for the line */
	for (unsigned i = 0; i < PHONE_CLIENTS; i++) {
		CHECK(memmem(loop.client[i].in, PHONE_IN, "+353", 4) == NULL);
		CHECK(loop.client[i].out == NULL || memmem(loop.client[i].out, loop.client[i].out_room, "ok", 2) == NULL);
	}

	/* a second one: each hears its own answers, and going away is noticed */
	b = come();
	say(b, "H calls\n");
	(void)told(b);
	say(b, "U 1\n");
	CHECK(strcmp(told(b), "F U refused\n") == 0 && strcmp(told(a), "") == 0);
	close(b);
	around(2);
	CHECK(inside() == 1 && phone_service_host(&service).arg == &service);

	/* one that never ends its line is thrown out, the other stays */
	b = come();
	memset(big, 'x', sizeof(big));
	CHECK(send(b, big, sizeof(big), 0) == sizeof(big));
	around(3);
	CHECK(told(b) == NULL && inside() == 1);
	close(b);

	/* one that does not read for a while loses nothing, and another one is not kept waiting */
	b = come();
	memset(big, 'a', 1000);
	big[1000] = 0;
	for (unsigned i = 0; i < 700; i++) {
		phone_loop_line(&loop, 0, big);
	}
	CHECK(loop.client[0].out_n > 100000 && !loop.client[0].dead);
	say(b, "H calls\n");
	CHECK(strncmp(told(b), "S ", 2) == 0);
	for (size_t got = 0; got < 700 * 1001;) {
		const char *t = told(a);

		CHECK(t != NULL && strspn(t, "a\n") == strlen(t));
		got += strlen(t);
		if (t[0] == 0) {
			around(1);
		}
		CHECK(got <= 700 * 1001);
	}
	CHECK(loop.client[0].out_n == 0 && memmem(loop.client[0].out, loop.client[0].out_room, "aa", 2) == NULL);
	/* ... and one that never reads is thrown out */
	for (unsigned i = 0; i < 2000; i++) {
		phone_loop_line(&loop, 0, big);
	}
	CHECK(loop.client[0].dead && loop.client[0].out_n <= PHONE_OUT);
	around(1);
	CHECK(inside() == 1);
	close(a);
	close(b);
	around(2);
	CHECK(inside() == 0);

	/* more than there is room for */
	for (unsigned i = 0; i <= PHONE_CLIENTS; i++) {
		many[i] = come();
	}
	CHECK(inside() == PHONE_CLIENTS && told(many[PHONE_CLIENTS]) == NULL && told(many[0]) != NULL);
	for (unsigned i = 0; i <= PHONE_CLIENTS; i++) {
		close(many[i]);
	}
	around(2);
	CHECK(inside() == 0);
}

static void
modem(void)
{
	static const uint8_t is_here[8] = { 0xff, 1, 0, 0, 8 }, is_gone[8] = { 0xff, 0, 0, 0, 8 };
	uint8_t m[300] = { 2 }, back_there[400];

	/* before it says that it is there it says nothing */
	CHECK(send(device, m, 20, 0) == 20);
	around(1);
	CHECK(messages == 0);
	CHECK(send(device, is_gone, 8, 0) == 8);
	around(1);
	CHECK(here == 0 && gone == 0);
	CHECK(send(device, is_here, 8, 0) == 8 && send(device, m, 300, 0) == 300 && send(device, m, 8, 0) == 8);
	around(1);
	CHECK(here == 1 && gone == 0 && messages == 2 && last_n == 8);
	/* it started over and only the end of that was seen: the client has to begin again */
	CHECK(send(device, is_here, 8, 0) == 8);
	around(1);
	CHECK(here == 2 && gone == 1);
	CHECK(send(device, is_gone, 8, 0) == 8 && send(device, m, 20, 0) == 20);
	around(1);
	CHECK(here == 2 && gone == 2 && messages == 2);
	/* the other way: whole, or not at all */
	CHECK(phone_loop_write(&loop, m, 300) && recv(device, back_there, sizeof(back_there), 0) == 300);
	while (phone_loop_write(&loop, m, 300)) {
	}
	CHECK(errno == EAGAIN || errno == ENOBUFS);
}

int
main(int argc, char **argv)
{
	static const struct phone_service_host the_host = { .arg = &loop, .write = h_write, .line = h_line, .keep = h_keep, .forget = h_forget,
		.notice = h_notice, .log = h_log };
	char longer[200];
	int pair[2], bell[2], door;
	unsigned was;

	CHECK(argc == 2);
	signal(SIGPIPE, SIG_IGN);
	snprintf(path, sizeof(path), "%s/s", argv[1]);
	memset(longer, 'a', sizeof(longer) - 1);
	longer[sizeof(longer) - 1] = 0;
	CHECK(phone_loop_door(longer) == -1 && errno == ENAMETOOLONG);
	CHECK((door = phone_loop_door(path)) >= 0);
	close(door);
	CHECK((door = phone_loop_door(path)) >= 0);     /* the one of a daemon that crashed is in the way */
	CHECK(socketpair(AF_UNIX, ONE_BY_ONE, 0, pair) == 0 && pipe(bell) == 0);
	device = pair[1];
	phone_service_init(&service, &back, NULL, &the_host);
	phone_loop_init(&loop, &service, &back, NULL, pair[0], door);
	loop.busy_ms = loop.idle_ms = 5;
	loop.now = t_now;
	loop.wall = t_wall;
	loop.may = t_may;
	loop.woken = t_woken;
	loop.wake = bell[0];
	programs();
	modem();
	CHECK(write(bell[1], "x", 1) == 1);
	was = ticks;
	around(1);
	CHECK(woken == 1 && ticks == was + 1);
	close(device);
	CHECK(!phone_loop_once(&loop));
	printf("loop_test: %u checks, PASS\n", checks);
	return 0;
}
