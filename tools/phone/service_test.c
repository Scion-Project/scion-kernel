/* SPDX-License-Identifier: MIT-0 */
/*
 * service_test.c: scion-phoned's inside (userland/src/phone/phone_service.c, phone_texts.c, phone_store.c) on this machine, between
 * made-up programs and a made-up back end; the texts are kept in real files in a folder of the test's own. usage: tools/phone-test.sh
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "phone_service.h"
#include "phone_store.h"

static unsigned checks;
static struct phone_service service;
static struct phone_store store;
static struct phone_host up;
static char dir[200];
static uint64_t now;
static int64_t wall;

/* what the programs were told, client by client, and the daemon */
static char *heard[PHONE_CLIENTS];
static struct {
	uint32_t kept, notices;
	enum phone_notice notice;
	int tries;
	bool full;
	char log[100000];
} host;

/* the back end */
static struct {
	struct phone_state s;
	struct phone_call c[3];
	enum phone_result dial, send, other;
	char dialled[PHONE_NUMBER], pin[16], asked[200];
	uint32_t sends, tag, n;
	uint8_t tpdu[SMS_TPDU];
	bool at_once;
} modem;

#define CHECK(x) do { checks++; if (!(x)) { fprintf(stderr, "service_test: line %d: %s\n%s\n%s\n", __LINE__, #x, heard[1], host.log); exit(1); } } while (0)

static void host_line(void *a, uint32_t client, const char *line) { (void)a; strcat(strcat(heard[client], line), "\n"); CHECK(strlen(line) < PHONE_LINE); }
static bool host_write(void *a, const uint8_t *m, uint32_t n) { (void)a; (void)m; return n != 0; }
static uint32_t
host_keep(void *a, const uint8_t *p, uint32_t n)
{
	(void)a;
	host.kept++;
	CHECK(n <= PHONE_TPDU + 13);
	return host.full ? 0 : phone_store_put(&store, p, n);
}

static void host_forget(void *a, uint32_t id) { (void)a; CHECK(phone_store_drop(&store, id)); }
static void host_notice(void *a, enum phone_notice what, int tries) { (void)a; host.notices++; host.notice = what; host.tries = tries; }
static void host_log(void *a, const char *line) { (void)a; strcat(strcat(host.log, line), "\n"); }

static const struct phone_service_host the_host = { .write = host_write, .line = host_line, .keep = host_keep, .forget = host_forget,
	.notice = host_notice, .log = host_log };

static void note(const char *what, uint32_t v) { snprintf(modem.asked + strlen(modem.asked), 40, "%s%u ", what, v); }
static void m_heard(void *b, const uint8_t *m, uint32_t n, uint64_t t) { (void)b; (void)m; (void)n; (void)t; }
static void m_modem(void *b, bool here, uint64_t t) { (void)b; (void)here; (void)t; }
static void m_tick(void *b, uint64_t t) { (void)b; (void)t; }
static enum phone_result m_radio(void *b, bool on, uint64_t t) { (void)b; (void)t; note("radio", on); return modem.other; }
static enum phone_result m_pin(void *b, const char *d, uint64_t t) { (void)b; (void)t; snprintf(modem.pin, sizeof(modem.pin), "%s", d); return modem.other; }
static enum phone_result m_answer(void *b, uint8_t id, uint64_t t) { (void)b; (void)t; note("answer", id); return modem.other; }
static enum phone_result m_hang_up(void *b, uint8_t id, uint64_t t) { (void)b; (void)t; note("end", id); return modem.other; }
static enum phone_result m_mute(void *b, bool on, uint64_t t) { (void)b; (void)t; note("mute", on); return modem.other; }
static const struct phone_state *m_state(void *b) { (void)b; return &modem.s; }

static enum phone_result
m_dial(void *b, const char *number, uint8_t *id, uint64_t t)
{
	(void)b;
	(void)t;
	snprintf(modem.dialled, sizeof(modem.dialled), "%s", number);
	*id = 9;
	return modem.dial;
}

static enum phone_result
m_tone(void *b, uint8_t id, char digit, uint64_t t)
{
	(void)b;
	(void)t;
	note("tone", id);
	note("of", (uint32_t)digit);
	return modem.other;
}

static enum phone_result
m_send(void *b, uint32_t tag, const uint8_t *tpdu, uint32_t n, uint64_t t)
{
	(void)b;
	(void)t;
	if (modem.send == PHONE_OK) {
		modem.sends++;
		modem.tag = tag;
		modem.n = n;
		memcpy(modem.tpdu, tpdu, n);
		if (modem.at_once) {
			up.text_sent(up.arg, tag, PHONE_OK, 0, (uint8_t)modem.sends);
		}
	}
	return modem.send;
}

static const struct phone_call *
m_call(void *b, unsigned i)
{
	(void)b;
	for (unsigned k = 0; k < 3; k++) {
		if (modem.c[k].id != 0 && i-- == 0) {
			return &modem.c[k];
		}
	}
	return NULL;
}

static const struct phone_backend back = { .name = "made up", .heard = m_heard, .modem = m_modem, .tick = m_tick, .radio = m_radio, .pin = m_pin,
	.dial = m_dial, .answer = m_answer, .hang_up = m_hang_up, .tone = m_tone, .mute = m_mute, .send_text = m_send, .state = m_state, .call = m_call };

static void
tick(uint32_t ms)
{
	for (uint32_t i = 0; i < ms; i += 100) {
		now += 100;
		wall = 1790000000 + (int64_t)(now / 1000);
		phone_service_tick(&service, now, wall);
	}
}

static unsigned
files(void)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	unsigned n = 0;

	while ((e = readdir(d)) != NULL) {
		n += e->d_name[0] != '.' && strcmp(e->d_name, "last") != 0;
	}
	closedir(d);
	return n;
}

static void
quiet(void)
{
	for (uint32_t i = 0; i < PHONE_CLIENTS; i++) {
		heard[i][0] = 0;
	}
	modem.asked[0] = 0;
}

/* the daemon starts (again): what it kept is still there */
static void
start(void)
{
	uint8_t pdu[PHONE_TPDU + 13];
	uint32_t id = 0, n;
	int64_t arrived;

	memset(&modem, 0, sizeof(modem));
	memset(&host, 0, sizeof(host));
	modem.s.pin_tries = modem.s.puk_tries = modem.s.bars = -1;
	phone_service_init(&service, &back, NULL, &the_host);
	up = phone_service_host(&service);
	CHECK(phone_store_open(&store, dir));
	for (;;) {
		n = sizeof(pdu);
		if ((id = phone_store_next(&store, id, pdu, &n, &arrived)) == 0) {
			break;
		}
		phone_service_kept(&service, id, pdu, n, arrived);
	}
	tick(100);
	quiet();
}

static void
comes(uint32_t client, uint8_t may, const char *hello)
{
	phone_service_client(&service, client, may);
	phone_service_line(&service, client, hello, now);
}

static void
says(uint32_t client, const char *line)
{
	phone_service_line(&service, client, line, now);
}

static uint32_t
bytes(const char *hex, uint8_t *out)
{
	uint32_t n = 0;

	for (; hex[0] != 0; hex += 2) {
		unsigned v;

		sscanf(hex, "%2x", &v);
		out[n++] = (uint8_t)v;
	}
	return n;
}

static bool
text_in(const char *hex)
{
	uint8_t b[256];
	uint32_t n = bytes(hex, b);

	return up.text(up.arg, b, n);
}

static void
test_who(void)
{
	start();
	/* a program is only what it may be, and does only what belongs to that */
	comes(0, PHONE_FOR_TEXTS, "H calls");
	CHECK(heard[0][0] == 0);
	says(0, "D 5550100");
	says(0, "O 1");
	CHECK(heard[0][0] == 0 && modem.dialled[0] == 0 && modem.asked[0] == 0);
	says(0, "H texts");
	CHECK(strcmp(heard[0], "S 0 0 0 0 -1 0 -1 -1 0 0 0 - -\n") == 0);
	quiet();
	says(0, "H texts");
	says(0, "D 5550100");
	says(0, "A 1");
	says(0, "O 0");
	says(0, "P 4711");
	CHECK(heard[0][0] == 0 && modem.dialled[0] == 0 && modem.pin[0] == 0 && modem.asked[0] == 0);
	comes(1, PHONE_FOR_CALLS, "H calls");
	quiet();
	says(1, "X 1 5550100 61");
	says(1, "K 1");
	says(1, "P 4711");
	tick(500);
	CHECK(heard[1][0] == 0 && modem.sends == 0 && modem.pin[0] == 0);
	comes(2, 0, "H tool");
	CHECK(heard[2][0] == 0);
	/* the state is for everybody */
	modem.s = (struct phone_state){ .power = PHONE_RADIO_ON, .sim = PHONE_SIM_READY, .reg = PHONE_REG_HOME, .tech = PHONE_TECH_LTE, .bars = 3, .dbm = -101,
		.pin_tries = 3, .puk_tries = 10, .voice = true, .sms = true, .oper = "00101", .network = "Net" };
	up.state(up.arg, &modem.s);
	CHECK(strcmp(heard[0], "S 3 6 3 3 3 -101 3 10 1 1 0 00101 4e6574\n") == 0 && strcmp(heard[0], heard[1]) == 0 && heard[2][0] == 0);
	/* lines that are none */
	quiet();
	says(1, "");
	says(1, "D");
	says(1, "D ");
	says(1, "A x");
	says(1, "A 256");
	says(1, "A -1");
	says(1, "E 1 2 3 4");
	says(1, "Z 1");
	says(1, "T 1");
	says(1, "T 1 55");
	says(1, "U 2");
	CHECK(modem.asked[0] == 0);
}

/* what does not work is said before anybody needs it, once */
static void
test_warned(void)
{
	start();
	modem.s.power = PHONE_RADIO_OFF;
	up.state(up.arg, &modem.s);
	CHECK(host.notices == 0);
	modem.s.power = PHONE_RADIO_ON;
	up.state(up.arg, &modem.s);
	CHECK(host.notices == 1 && host.notice == PHONE_SAY_NO_EMERGENCY);
	modem.s.power = PHONE_NO_MODEM;
	up.state(up.arg, &modem.s);
	modem.s.power = PHONE_RADIO_ON;
	up.state(up.arg, &modem.s);
	CHECK(host.notices == 1);
}

static void
test_calls(void)
{
	start();
	comes(1, PHONE_FOR_CALLS, "H calls");
	quiet();
	says(1, "D +15550100");
	CHECK(strcmp(modem.dialled, "+15550100") == 0 && strcmp(heard[1], "F D ok 9\n") == 0);
	quiet();
	modem.c[0] = (struct phone_call){ .id = 9, .state = PHONE_CALL_DIALING, .outgoing = true, .number = "+15550100" };
	up.call(up.arg, &modem.c[0]);
	CHECK(strcmp(heard[1], "C 9 0 1 0 +15550100\n") == 0);
	modem.dial = PHONE_NOT_NOW;
	quiet();
	says(1, "D 5550101");
	CHECK(strcmp(heard[1], "F D not-now 0\n") == 0 && host.notices == 0);
	modem.dial = PHONE_EMERGENCY;
	quiet();
	says(1, "D 112");
	CHECK(strcmp(heard[1], "F D emergency 0\n") == 0 && host.notices == 1 && host.notice == PHONE_SAY_NO_EMERGENCY);
	quiet();
	says(1, "A 9");
	says(1, "T 9 #");
	says(1, "U 1");
	CHECK(strcmp(modem.asked, "answer9 tone9 of35 mute1 ") == 0 && heard[1][0] == 0);
	modem.other = PHONE_NOT_NOW;
	says(1, "E 9");
	CHECK(strcmp(heard[1], "F E not-now\n") == 0);
	modem.other = PHONE_OK;

	/* the program that shows the call crashes and comes back: the call goes on, and it is told of it */
	modem.c[0].state = PHONE_CALL_ACTIVE;
	quiet();
	phone_service_gone(&service, 1, now);
	tick(10000);
	comes(1, PHONE_FOR_CALLS, "H calls");
	CHECK(modem.asked[0] == 0 && strstr(heard[1], "\nC 9 4 1 0 +15550100\n") != NULL);
	tick(60000);
	CHECK(modem.asked[0] == 0);
	/* it does not come back: nobody can end the call, so it is ended */
	phone_service_gone(&service, 1, now);
	tick(14000);
	CHECK(modem.asked[0] == 0);
	tick(2000);
	CHECK(strcmp(modem.asked, "end9 ") == 0);
	/* one that only rings is left to ring */
	modem.c[0].state = PHONE_CALL_INCOMING;
	quiet();
	tick(60000);
	CHECK(modem.asked[0] == 0);

	modem.s.power = PHONE_RADIO_ON;
	modem.c[0].state = PHONE_CALL_ENDED;
	modem.c[0].end = PHONE_END_LOST;
	host.notices = 0;
	up.call(up.arg, &modem.c[0]);
	CHECK(host.notices == 1 && host.notice == PHONE_SAY_RADIO_OFF);
	modem.s.power = PHONE_NO_MODEM;
	up.call(up.arg, &modem.c[0]);
	CHECK(host.notices == 1);
}

static void
test_pin(void)
{
	start();
	comes(2, PHONE_FOR_TOOL, "H tool");
	comes(1, PHONE_FOR_CALLS, "H calls");
	quiet();
	modem.s.sim = PHONE_SIM_PIN;
	modem.s.pin_tries = 3;
	up.state(up.arg, &modem.s);
	up.state(up.arg, &modem.s);
	CHECK(host.notices == 1 && host.notice == PHONE_SAY_PIN && host.tries == 3);
	quiet();
	says(2, "P 0815");
	CHECK(strcmp(modem.pin, "0815") == 0 && heard[2][0] == 0);
	up.pin(up.arg, PHONE_WRONG_PIN);
	CHECK(strcmp(heard[2], "F P wrong-pin\n") == 0 && heard[1][0] == 0);
	modem.s.pin_tries = 2;
	up.state(up.arg, &modem.s);
	CHECK(host.notices == 2 && host.notice == PHONE_SAY_PIN_WRONG && host.tries == 2);
	quiet();
	CHECK(phone_service_pin(&service, "4711", now) == PHONE_OK && strcmp(modem.pin, "4711") == 0);
	up.pin(up.arg, PHONE_OK);
	CHECK(heard[2][0] == 0);
	modem.other = PHONE_BAD;
	says(2, "P 47");
	CHECK(strcmp(heard[2], "F P bad\n") == 0);
	modem.s.sim = PHONE_SIM_PUK;
	up.state(up.arg, &modem.s);
	CHECK(host.notices == 3 && host.notice == PHONE_SAY_PUK);
	quiet();
	modem.other = PHONE_REFUSED;
	says(2, "O 1");
	CHECK(strcmp(modem.asked, "radio1 ") == 0 && strcmp(heard[2], "F O refused\n") == 0);
	CHECK(strstr(host.log, "4711") == NULL && strstr(host.log, "0815") == NULL && strstr((const char *)service.out, "815") == NULL);
	for (size_t i = 0; i < 20; i++) {
		CHECK(service.out[i] == 0);
	}
}

#define HELLO "07912120550521f3000b912120550521f300006290222143650005e8329bfd06"
/* "AB", "CD", "EF": the three parts of one text, and one part of another sender's with the same number */
#define PART1 "004004812143000862902221436500" "0a" "050003a50301" "00410042"
#define PART2 "004004812143000862902221436500" "0a" "050003a50302" "00430044"
#define PART3 "004004812143000862902221436500" "0a" "050003a50303" "00450046"
#define OTHER "004004815678000862902221436500" "0a" "050003a50302" "005a005a"

static void
test_texts_in(void)
{
	uint32_t id;
	char line[60];

	start();
	CHECK(files() == 0);
	/* nobody there: kept, and handed over when somebody comes, even after a new start */
	CHECK(text_in(HELLO) && files() == 1);
	start();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	CHECK(sscanf(strstr(heard[1], "M "), "M %u 1790080496 2b3132303235353530313233 %59s", &id, line) == 2 && strcmp(line, "68656c6c6f") == 0);
	CHECK(files() == 1);
	/* it goes away before it has taken it: handed over again */
	phone_service_gone(&service, 1, now);
	quiet();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	CHECK(strstr(heard[1], "M ") != NULL);
	quiet();
	tick(200000);
	CHECK(heard[1][0] == 0);                         /* (once, not every minute) */
	snprintf(line, sizeof(line), "K %u", id + 1);
	says(1, line);
	CHECK(files() == 1);
	snprintf(line, sizeof(line), "K %u", id);
	says(1, line);
	CHECK(files() == 0);
	/* the same again, because our word was lost on the air: taken, not shown twice */
	quiet();
	CHECK(text_in(HELLO) && heard[1][0] == 0 && files() == 0);

	/* parts in any order, another sender's between them */
	CHECK(text_in(PART3) && text_in(OTHER) && text_in(PART1) && heard[1][0] == 0 && files() == 3);
	CHECK(text_in(PART2));
	CHECK(sscanf(heard[1], "M %u 1790080496 31323334 %59s", &id, line) == 2 && strcmp(line, "414243444546") == 0);
	snprintf(line, sizeof(line), "K %u", id);
	says(1, line);
	CHECK(files() == 1);
	/* the other one's rest never comes: after half a day it is shown as it is */
	quiet();
	tick(3600000);
	CHECK(heard[1][0] == 0);
	now += 12 * 3600000;
	tick(61000);
	CHECK(sscanf(heard[1], "M %u 1790080496 36353837 %59s", &id, line) == 2 && strcmp(line, "282e2e2e295a5a282e2e2e29") == 0);
	snprintf(line, sizeof(line), "K %u", id);
	says(1, line);
	CHECK(files() == 0);

	/* what no text is, and what cannot be read */
	quiet();
	CHECK(text_in("004004812143" "0008629022214365000b" "0605040b8423f0" "00410042") && files() == 0 && heard[1][0] == 0);
	CHECK(text_in("0000048121434000629022214365" "0005e8329bfd06") && files() == 0 && heard[1][0] == 0);
	CHECK(text_in("0000048121430000629022214365" "00a0e8329bfd06") && files() == 1 && strstr(heard[1], " 31323334 28") != NULL);
	says(1, "K 0");

	/* the storage is full: not taken; and no place for more */
	host.full = true;
	CHECK(!text_in("000004812143000062902221436500" "0161"));
	host.full = false;
	CHECK(text_in("000004812143000062902221436500" "0161"));
	for (unsigned i = 0; i < 100; i++) {
		char hex[80];

		snprintf(hex, sizeof(hex), "0000048121430000629022%02u43650001%02x", 10 + i % 40, 0x20 + i);
		CHECK(text_in(hex) == (i < PHONE_WAITING - 2));
	}
	CHECK(files() == PHONE_WAITING);
	start();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	for (char *m = strstr(heard[1], "M "); m != NULL; m = strstr(m + 1, "\nM ")) {
		snprintf(line, sizeof(line), "K %u", (unsigned)atoi(m[0] == 'M' ? m + 2 : m + 3));
		says(1, line);
	}
	CHECK(files() == 0);
	CHECK(strstr(host.log, "1234") == NULL && strstr(host.log, "hello") == NULL);
}

/* the number of the only text that was handed over */
static uint32_t
number_heard(void)
{
	const char *m = strstr(heard[1], "M ");

	CHECK(m != NULL && strstr(m + 1, "\nM ") == NULL);
	return (uint32_t)strtoul(m + 2, NULL, 10);
}

/* Messages goes on while the daemon starts anew, and knows by its number what it was given: a new text never has an old one's */
static void
test_numbers(void)
{
	uint32_t before = 0;
	char line[300];
	FILE *f;

	for (unsigned i = 0; i < 4; i++) {
		uint32_t id;

		start();
		comes(1, PHONE_FOR_TEXTS, "H texts");
		quiet();
		snprintf(line, sizeof(line), "0000048121430000629022214365000161%s", "");
		line[31] = (char)('1' + i);
		CHECK(text_in(line));
		id = number_heard();
		CHECK(id > before);
		before = id;
		snprintf(line, sizeof(line), "K %u", id);
		says(1, line);
		CHECK(files() == 0);
		if (i == 2) {                           /* the note of the highest one is damaged: far over it, not from 1 */
			snprintf(line, sizeof(line), "%s/last", dir);
			f = fopen(line, "w");
			CHECK(f != NULL && fputs("00", f) >= 0 && fclose(f) == 0);
		}
	}
	/* the folder cannot be used: nothing is kept, so nothing is acknowledged */
	snprintf(line, sizeof(line), "%s-link", dir);
	CHECK(symlink(dir, line) == 0);
	CHECK(!phone_store_open(&store, line) && !text_in(HELLO) && files() == 0 && strstr(host.log, "COULD NOT BE KEPT") != NULL);
	CHECK(!phone_store_drop(&store, before));
}

/* parts that never become a text do not shut out the others */
static void
test_flood(void)
{
	char hex[100], line[40];
	uint32_t before;

	start();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	before = store.last;
	for (unsigned i = 0; i < PHONE_WAITING; i++) {
		snprintf(hex, sizeof(hex), "0040048121430008629022214365000a050003%02x030100410042", i);
		CHECK(text_in(hex));
	}
	quiet();
	CHECK(!text_in(HELLO) && files() == PHONE_WAITING);
	CHECK(number_heard() == before + 1);            /* (the oldest) */
	snprintf(line, sizeof(line), "K %u", before + 1);
	says(1, line);
	quiet();
	CHECK(text_in(HELLO) && files() == PHONE_WAITING && strstr(heard[1], " 68656c6c6f") != NULL);
	(void)number_heard();
	/* nobody there who could be shown one: refused, and nothing thrown away */
	phone_service_gone(&service, 1, now);
	quiet();
	CHECK(!text_in("000004812143000062902221436500" "0161") && files() == PHONE_WAITING);
	comes(1, PHONE_FOR_TEXTS, "H texts");
	now += 13 * 3600000;
	tick(61000);
	for (char *m = strstr(heard[1], "M "); m != NULL; m = strstr(m + 1, "\nM ")) {
		snprintf(line, sizeof(line), "K %u", (unsigned)atoi(m[0] == 'M' ? m + 2 : m + 3));
		says(1, line);
	}
	CHECK(files() == 0);
}

/* the modem says more bytes than a text can have (189 with the centre's address): what is over is no text's, the rest is read */
static void
test_too_long(void)
{
	uint8_t b[255] = { 0 };
	char line[40];

	start();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	for (unsigned i = 0; i < 2; i++) {                      /* (the second: nothing in it can be read, and that is said) */
		if (i == 0) {
			(void)bytes(HELLO, b);
		} else {
			memset(b, 0xff, sizeof(b));
		}
		quiet();
		CHECK(up.text(up.arg, b, 200 + 55 * i) && files() == 1);
		CHECK(strstr(heard[1], i == 0 ? " 68656c6c6f" : " 2841206d657373616765") != NULL);
		snprintf(line, sizeof(line), "K %u", number_heard());
		quiet();
		CHECK(up.text(up.arg, b, 200 + 55 * i) && files() == 1 && heard[1][0] == 0);       /* (said again: shown once) */
		says(1, line);
		CHECK(files() == 0);
	}
}

/* a text nobody takes: the user is told that there is one, once, and not for one that is taken */
static void
test_unseen(void)
{
	start();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	quiet();
	CHECK(text_in(HELLO));
	tick(170000);
	CHECK(host.notices == 0);
	tick(20000);
	CHECK(host.notices == 1 && host.notice == PHONE_SAY_TEXTS_WAIT);
	tick(400000);
	CHECK(host.notices == 1);
	start();                                        /* (nobody there at all) */
	tick(190000);
	CHECK(host.notices == 1 && host.notice == PHONE_SAY_TEXTS_WAIT);
	start();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	quiet();
	phone_service_gone(&service, 1, now);
	comes(1, PHONE_FOR_TEXTS, "H texts");
	{
		char line[40];

		snprintf(line, sizeof(line), "K %u", number_heard());
		says(1, line);
	}
	/* one part of three, and Messages is there: that is not yet a text */
	CHECK(files() == 0 && text_in(PART1));
	tick(400000);
	CHECK(host.notices == 0);
	now += 13 * 3600000;
	quiet();
	tick(61000);
	{
		char line[40];

		snprintf(line, sizeof(line), "K %u", number_heard());
		says(1, line);
	}
	CHECK(files() == 0);
}

static void
report(uint8_t reference, const char *to, uint8_t status)
{
	char hex[100];

	snprintf(hex, sizeof(hex), "0002%02x%s6290222143650062902221436500%02x", reference, to, status);
	CHECK(text_in(hex));
}

static void
test_texts_out(void)
{
	char line[2000] = "X 8 5550100 ";

	start();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	quiet();
	says(1, "X 7 5550100 6869");
	tick(100);
	CHECK(modem.sends == 1 && heard[1][0] == 0);
	says(1, "X 17 5550100 6869");
	tick(1000);
	CHECK(modem.sends == 1);                         /* (one after the other) */
	up.text_sent(up.arg, modem.tag, PHONE_OK, 0, 0x31);
	CHECK(strcmp(heard[1], "R 7 ok 0\n") == 0);
	tick(100);
	CHECK(modem.sends == 2);
	up.text_sent(up.arg, modem.tag, PHONE_REFUSED, 38, 0);
	CHECK(strcmp(heard[1], "R 7 ok 0\nR 17 no 38\n") == 0);
	quiet();
	report(0x31, "0791" "550501f0", 0x30);          /* (still tried) */
	CHECK(heard[1][0] == 0);
	report(0x32, "0791" "550501f0", 0);
	report(0x31, "0791" "550502f0", 0);             /* (another number, another person) */
	CHECK(heard[1][0] == 0);
	report(0x31, "0791" "550501f0", 0);
	CHECK(strcmp(heard[1], "V 7 ok\n") == 0);
	report(0x31, "0791" "550501f0", 0);
	CHECK(strcmp(heard[1], "V 7 ok\n") == 0);

	/* a long one: each part when the one before is there; its arrival when all have */
	quiet();
	for (unsigned i = 0; i < 400; i++) {
		strcat(line, "61");
	}
	says(1, line);
	for (uint8_t part = 1; part <= 3; part++) {
		tick(200);
		CHECK(modem.sends == 2u + part && (modem.tpdu[0] & 0x40) != 0 && modem.tpdu[1 + 1 + 1 + 1 + 4 + 2 + 1 + 5] == part && heard[1][0] == 0);
		up.text_sent(up.arg, modem.tag, PHONE_OK, 0, (uint8_t)(0x40 + part));
	}
	CHECK(strcmp(heard[1], "R 8 ok 0\n") == 0);
	quiet();
	report(0x41, "0791" "550501f0", 0);
	report(0x43, "0791" "550501f0", 0);
	CHECK(heard[1][0] == 0);
	report(0x42, "0791" "550501f0", 0x46);
	CHECK(strcmp(heard[1], "V 8 no\n") == 0);

	/* the answer lost in the middle of a long one: not sent again, not sent on */
	quiet();
	says(1, line);
	tick(200);
	up.text_sent(up.arg, modem.tag, PHONE_UNCERTAIN, 0, 0);
	tick(600000);
	CHECK(strcmp(heard[1], "R 8 unknown 0\n") == 0 && modem.sends == 6);

	/* no service: it waits, and goes when there is some; or has failed after five minutes */
	quiet();
	modem.send = PHONE_NOT_NOW;
	says(1, "X 9 5550100 6869");
	tick(200000);
	CHECK(heard[1][0] == 0);
	modem.send = PHONE_OK;
	modem.at_once = true;                            /* (and its end is said before the asking returns) */
	tick(100);
	CHECK(strcmp(heard[1], "R 9 ok 0\n") == 0 && modem.sends == 7);
	modem.at_once = false;
	quiet();
	modem.send = PHONE_NOT_NOW;
	says(1, "X 10 5550100 6869");
	tick(301000);
	CHECK(strcmp(heard[1], "R 10 no 0\n") == 0);
	modem.send = PHONE_OK;
	tick(1000);
	CHECK(modem.sends == 7);

	/* what cannot be sent */
	quiet();
	says(1, "X 1 *21# 6869");
	says(1, "X 2 5550100 686");
	says(1, "X 3 5550100 6x");
	says(1, "X 4 5550100 00");
	says(1, "X 5 5550100 -");
	says(1, "X 6 5550100 ff");
	CHECK(strcmp(heard[1], "R 1 no 0\nR 2 no 0\nR 3 no 0\nR 4 no 0\nR 5 no 0\nR 6 no 0\n") == 0);
	/* nor to an emergency number: said in a window */
	quiet();
	CHECK(host.notices == 0);
	says(1, "X 11 112 6869");
	says(1, "X 12 +190 6869");
	tick(1000);
	CHECK(strcmp(heard[1], "R 11 no 0\nR 12 no 0\n") == 0 && host.notices == 2 && host.notice == PHONE_SAY_NO_EMERGENCY && modem.sends == 7);
	quiet();
	for (unsigned i = 0; i < 9; i++) {
		says(1, "X 20 5550100 6869");
	}
	CHECK(strcmp(heard[1], "R 20 no 0\n") == 0);

	/* the program goes away: its texts still go, and nobody else hears about them */
	phone_service_gone(&service, 1, now);
	quiet();
	comes(1, PHONE_FOR_TEXTS, "H texts");
	quiet();
	modem.at_once = true;
	tick(2000);
	CHECK(modem.sends == 15 && heard[1][0] == 0);
	CHECK(strstr(host.log, "5550100") == NULL);
}

static void
test_store(void)
{
	uint8_t b[200] = { 1, 2, 3 };
	uint32_t n = sizeof(b), id;
	int64_t t;
	char path[300];
	struct stat st;
	FILE *f;

	CHECK(stat(dir, &st) == 0 && (st.st_mode & 0777) == 0700);
	CHECK((id = phone_store_put(&store, b, 3)) != 0);
	snprintf(path, sizeof(path), "%s/%010u.pdu", dir, id);
	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
	/* half a file from a crash, somebody's notes, a file too long, a link: none is a text */
	snprintf(path, sizeof(path), "%s/unfinished", dir);
	f = fopen(path, "w");
	CHECK(f != NULL && fclose(f) == 0);
	snprintf(path, sizeof(path), "%s/notes.pdu", dir);
	f = fopen(path, "w");
	CHECK(f != NULL && fclose(f) == 0);
	snprintf(path, sizeof(path), "%s/%010u.pdu", dir, id + 5);
	f = fopen(path, "w");
	CHECK(f != NULL && fwrite(b, 1, 200, f) == 200 && fwrite(b, 1, 200, f) == 200 && fclose(f) == 0);
	snprintf(path, sizeof(path), "%s/%010u.pdu", dir, id + 6);
	{
		char small[300];

		snprintf(small, sizeof(small), "%s-small", dir);
		f = fopen(small, "w");
		CHECK(f != NULL && fwrite("abc", 1, 3, f) == 3 && fclose(f) == 0);
		CHECK(symlink(small, path) == 0);
	}
	CHECK(phone_store_open(&store, dir) && store.last == id + 6);
	snprintf(path, sizeof(path), "%s/unfinished", dir);
	CHECK(stat(path, &st) != 0);
	CHECK(phone_store_next(&store, 0, b, &n, &t) == id && n == 3);
	n = sizeof(b);
	CHECK(phone_store_next(&store, id, b, &n, &t) == 0);
	CHECK(phone_store_put(&store, b, 3) == id + 7 && phone_store_put(&store, b, 0) == 0);
	CHECK(files() == 5 && phone_store_drop(&store, id) && phone_store_drop(&store, id + 7) && !phone_store_drop(&store, id));
	CHECK(!phone_store_open(&store, "/etc/passwd") && !phone_store_open(&store, "/nowhere/at/all"));
}

int
main(int argc, char **argv)
{
	CHECK(argc == 2);
	snprintf(dir, sizeof(dir), "%s/texts", argv[1]);
	for (uint32_t i = 0; i < PHONE_CLIENTS; i++) {
		heard[i] = calloc(1, 1 << 20);
	}
	test_who();
	test_warned();
	test_calls();
	test_pin();
	test_texts_in();
	test_numbers();
	test_flood();
	test_too_long();
	test_unseen();
	test_texts_out();
	test_store();
	for (uint32_t i = 0; i < PHONE_CLIENTS; i++) {
		free(heard[i]);
	}
	printf("service_test: %u checks\n", checks);
	return 0;
}
