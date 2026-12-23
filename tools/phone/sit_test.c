/* SPDX-License-Identifier: MIT-0 */
/*
 * sit_test.c: the SIT client (userland/src/phone/sit_*.c) against the made-up modem (modem.c), on this machine: the start, the
 * PIN, calls, texts, data, a modem that loses, delays, shortens and refuses, one that starts over in the middle, and one whose
 * messages are damaged at random. usage: tools/phone-test.sh. It says nothing about a real modem or network.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "modem.h"
#include "sit_internal.h"

#define CALLER   "+15550100123"
#define CALLED   "+15550100999"
#define PIN      "4711"

static struct modem modem;
static struct sit_client client;
static uint64_t now;
static unsigned checks;
static const char *scenario;

/* what the client's host was told */
static struct {
	struct phone_call last, ended;
	unsigned calls_said, ends, texts, sent, pins, states;
	uint8_t text[200];
	uint32_t text_n, cause, tag;
	uint8_t reference;
	enum phone_result sent_result, pin_result;
	bool disk_full, deaf;
	char log[1 << 20];
	size_t log_n;
	uint32_t sum;                           /* of what is durable when the text is acknowledged */
} host;

#define CHECK(x) do { checks++; if (!(x)) { \
	fprintf(stderr, "sit_test: %s: line %d: %s\n%s\nthe modem: %s\n", scenario, __LINE__, #x, \
	    host.log + (host.log_n > 1500 ? host.log_n - 1500 : 0), modem.wrong); exit(1); } } while (0)

static bool
host_write(void *arg, const uint8_t *message, uint32_t n)
{
	uint8_t *copy;

	(void)arg;
	if (host.deaf) {
		return false;
	}
	copy = malloc(n);
	memcpy(copy, message, n);
	modem_hear(&modem, copy, n, now);
	free(copy);
	return true;
}

static void
host_state(void *arg, const struct phone_state *s)
{
	static uint32_t gen;

	(void)arg;
	host.states++;
	CHECK(s->gen != gen);
	gen = s->gen;
}

static void
host_call(void *arg, const struct phone_call *c)
{
	(void)arg;
	CHECK(c->id != 0);
	host.calls_said++;
	host.last = *c;
	if (c->state == PHONE_CALL_ENDED) {
		CHECK(c->end != PHONE_END_NONE);
		host.ends++;
		host.ended = *c;
	}
}

static bool
host_text(void *arg, const uint8_t *pdu, uint32_t n)
{
	(void)arg;
	if (host.disk_full) {
		return false;
	}
	CHECK(modem.acks == host.texts);           /* (not acknowledged before it is kept) */
	CHECK(n <= sizeof(host.text));
	memcpy(host.text, pdu, n);
	host.text_n = n;
	host.texts++;
	return true;
}

static void
host_sent(void *arg, uint32_t tag, enum phone_result r, uint32_t cause, uint8_t reference)
{
	(void)arg;
	host.sent++;
	host.tag = tag;
	host.sent_result = r;
	host.cause = cause;
	host.reference = reference;
}

static void
host_pin(void *arg, enum phone_result r)
{
	(void)arg;
	host.pins++;
	host.pin_result = r;
}

static void
host_log(void *arg, const char *line)
{
	(void)arg;
	host.log_n += (size_t)snprintf(host.log + host.log_n, sizeof(host.log) - host.log_n, "%6u.%u %s\n", (unsigned)(now / 1000),
	    (unsigned)(now / 100 % 10), line);
	/* (each line looked at without its time, which may well have a PIN's digits in it) */
	CHECK(strstr(line, "5550100") == NULL && strstr(line, PIN) == NULL && strstr(line, "0815") == NULL && strstr(line, "CARD-S-OWN") == NULL);
	CHECK(strstr(line, "subscriber@") == NULL && strstr(line, "192.0.2") == NULL && strstr(line, "c000020a") == NULL);
	CHECK(host.log_n < sizeof(host.log) - 1000);
}

static const struct phone_host the_host = {
	.write = host_write, .state = host_state, .call = host_call, .text = host_text, .text_sent = host_sent, .pin = host_pin, .log = host_log,
};

/* every message in a piece of memory of its own size: a read past its end is caught */
static void
hears(const uint8_t *b, uint32_t n)
{
	uint8_t *copy = malloc(n != 0 ? n : 1);

	memcpy(copy, b, n);
	sit_backend.heard(&client, copy, n, now);
	free(copy);
}

static uint32_t damage;                         /* one message in so many is damaged, 0 none */
static uint32_t dice = 1;

static uint32_t
roll(uint32_t sides)
{
	dice = dice * 1103515245u + 12345u;
	return (dice >> 8) % sides;
}

static void
damaged(uint8_t *b, uint32_t *n)
{
	switch (roll(5)) {
	case 0: *n = roll(*n + 1); break;               /* cut off, its length as it was */
	case 1:                                         /* cut off, and it says so */
		*n = 8 + roll(*n - 7);
		b[4] = (uint8_t)*n;
		b[5] = (uint8_t)(*n >> 8);
		break;
	case 2: b[4 + roll(2)] = (uint8_t)roll(256); break;
	case 3: b[2 + roll(2)] = (uint8_t)roll(16); break;
	default:
		for (uint32_t i = 1 + roll(12); i > 0; i--) {
			b[8 + roll(*n - 8 + (*n == 8))] = (uint8_t)roll(256);
		}
		break;
	}
}

static void
run(uint32_t ms)
{
	uint64_t end = now + ms;
	uint8_t b[1400];
	uint32_t n;

	while (now < end) {
		now += 20;
		while ((n = modem_next(&modem, b, now)) != 0) {
			if (damage != 0 && roll(damage) == 0) {
				damaged(b, &n);
			}
			hears(b, n);
		}
		if (now % 100 == 0) {
			sit_backend.tick(&client, now);
		}
	}
}

static const struct phone_state *
state(void)
{
	return sit_backend.state(&client);
}

static void
look_at(void)
{
	CHECK(modem.wrong[0] == 0);
	for (size_t i = 0; i < sizeof(client.question); i++) {
		CHECK(client.question[i] == 0);         /* (no PIN, number or text stays in memory) */
	}
}

static struct sit_config config;

static void
begin(const char *name)
{
	scenario = name;
	memset(&host, 0, sizeof(host));
	damage = 0;
	now += 1000000;
	modem = (struct modem){ .card = 1, .app = 5, .tries = 3, .home = 1, .tech = 14, .ims_works = true, .servers = true, .rings_there = true };
	config = (struct sit_config){ .radio = true, .apn = "internet.test", .ip = SIT_IP4, .ims = true, .ims_apn = "ims", .ims_ip = SIT_IP46,
		.calls = true };
}

static void
power_on(void)
{
	sit_client_init(&client, &config, &the_host);
	modem_power_on(&modem, now);
	sit_backend.modem(&client, true, now);
}

static void
begin_ready(const char *name)
{
	begin(name);
	power_on();
	run(30000);
	CHECK(state()->voice && state()->sms && state()->data.up);
}

/* ---- the start ---- */

static void
test_start(void)
{
	begin("the start");
	power_on();
	CHECK(state()->power == PHONE_STARTING);
	run(30000);
	CHECK(state()->power == PHONE_RADIO_ON && state()->sim == PHONE_SIM_READY && state()->reg == PHONE_REG_HOME);
	CHECK(state()->tech == PHONE_TECH_LTE && state()->dbm == -95 && state()->bars == 4);
	CHECK(strcmp(state()->oper, "00101") == 0 && strcmp(state()->network, "Test Network") == 0);
	CHECK(state()->data.up && state()->data.has4 && !state()->data.has6 && memcmp(state()->data.ip4, "\xc0\x00\x02\x0a", 4) == 0);
	CHECK(memcmp(state()->data.dns4[1], "\xc6\x33\x64\x02", 4) == 0 && state()->data.mtu == 1420);
	CHECK(state()->voice && state()->sms && state()->ims_error == 0);
	CHECK(modem.asked[0x800] == 1 && modem.asked[0x600] == 2 && modem.asked[0x748] == 1);
	CHECK(client.late == 0 && client.lost == 0 && client.broken == 0 && client.strays == 0);
	look_at();
	/* and it stays so, and is quiet about it */
	{
		unsigned before = host.states;

		run(300000);
		CHECK(host.states == before && modem.asked[0x600] == 2 && modem.asked[0x800] == 1);
	}
	sit_backend.modem(&client, false, now);
	CHECK(state()->power == PHONE_NO_MODEM && !state()->data.up && !state()->voice && state()->reg == PHONE_REG_NONE && state()->bars == -1);
	look_at();
}

static void
test_switches(void)
{
	begin("no radio wanted");
	config.radio = false;
	power_on();
	run(60000);
	CHECK(state()->sim == PHONE_SIM_READY && state()->power == PHONE_RADIO_OFF && modem.asked[0x800] == 0 && modem.asked[0x603] == 0);
	CHECK(sit_backend.radio(&client, true, now) == PHONE_REFUSED);
	run(5000);
	CHECK(modem.asked[0x800] == 0);
	modem.radio = true;                             /* it is on all the same: switched off */
	modem_say(&modem, 0x0802, "\2\0\0\0", 4, 1);
	run(3000);
	CHECK(!modem.radio && state()->power == PHONE_RADIO_OFF);
	look_at();

	begin("no data and no IMS wanted, circuit calls there");
	config.apn[0] = 0;
	config.ims = false;
	modem.circuit = true;
	power_on();
	run(30000);
	CHECK(state()->reg == PHONE_REG_HOME && !state()->data.up && modem.asked[0x600] == 0 && modem.asked[0xd39] == 0 && modem.asked[0x603] == 0);
	CHECK(state()->voice && state()->sms);
	look_at();

	begin("calls not wanted");
	config.calls = false;
	power_on();
	run(30000);
	CHECK(!state()->voice && state()->sms);
	{
		uint8_t id;

		CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_NOT_NOW);
	}
	modem_ring(&modem, 9, CALLER, true);
	run(2000);
	CHECK(host.calls_said == 0 && modem.asked[0xd03] == 0);
	look_at();

	begin("abroad: calls, no data");
	modem.home = 5;
	power_on();
	run(30000);
	CHECK(state()->reg == PHONE_REG_ROAMING && !state()->data.up && state()->voice);
	look_at();
	begin("abroad with data");
	modem.home = 5;
	config.abroad = true;
	power_on();
	run(30000);
	CHECK(state()->reg == PHONE_REG_ROAMING && state()->data.up);
	look_at();

	begin("5G wanted");
	config.nr = modem.may_5g = true;
	modem.tech = 22;
	power_on();
	run(30000);
	CHECK(state()->tech == PHONE_TECH_5G && state()->dbm == -95 && state()->bars == 4 && state()->voice && state()->data.up);
	look_at();

	begin("a name that is none");
	strcpy(config.apn, "in ternet");
	power_on();
	run(30000);
	CHECK(!state()->data.up && modem.asked[0x603] == 1 && modem.asked[0x613] == 0 && state()->voice);
	look_at();

	begin("the user switches the radio off and on");
	power_on();
	run(30000);
	CHECK(sit_backend.radio(&client, false, now) == PHONE_OK);
	run(3000);
	CHECK(!modem.radio && state()->power == PHONE_RADIO_OFF && !state()->data.up && !state()->voice && state()->bars == -1);
	run(60000);
	CHECK(!modem.radio);
	CHECK(sit_backend.radio(&client, true, now) == PHONE_OK);
	while (state()->power != PHONE_RADIO_ON) {
		run(100);
	}
	CHECK(!state()->voice);                         /* (what was registered before is not now) */
	run(60000);
	CHECK(modem.radio && state()->data.up && state()->voice);
	look_at();
}

static void
test_card(void)
{
	begin("no card");
	modem.card = 0;
	power_on();
	run(30000);
	CHECK(state()->sim == PHONE_SIM_NONE && modem.asked[0x800] == 0);
	modem.card = 1;
	modem_say(&modem, 0x0210, NULL, 0, 1);
	run(30000);
	CHECK(state()->sim == PHONE_SIM_READY && state()->voice);
	look_at();

	begin("a PIN");
	strcpy(modem.pin, PIN);
	power_on();
	run(10000);
	CHECK(state()->sim == PHONE_SIM_PIN && state()->pin_tries == 3 && modem.asked[0x800] == 0 && modem.asked[0x201] == 0);
	CHECK(sit_backend.pin(&client, "471", now) == PHONE_BAD && sit_backend.pin(&client, "47a1", now) == PHONE_BAD);
	CHECK(sit_backend.pin(&client, "471147114", now) == PHONE_BAD && modem.asked[0x201] == 0);
	CHECK(sit_backend.pin(&client, "0815", now) == PHONE_OK);
	CHECK(sit_backend.pin(&client, "0815", now) == PHONE_NOT_NOW);
	run(2000);
	CHECK(host.pins == 1 && host.pin_result == PHONE_WRONG_PIN && state()->pin_tries == 2 && state()->sim == PHONE_SIM_PIN);
	run(120000);
	CHECK(modem.asked[0x201] == 1 && modem.tries == 2);
	CHECK(sit_backend.pin(&client, PIN, now) == PHONE_OK);
	run(30000);
	CHECK(host.pins == 2 && host.pin_result == PHONE_OK && state()->sim == PHONE_SIM_READY && state()->voice);
	CHECK(sit_backend.pin(&client, PIN, now) == PHONE_NOT_NOW);
	look_at();

	begin("a PIN whose answer is lost");
	strcpy(modem.pin, PIN);
	modem.faults[0] = (struct fault){ LOSE, 0x0201, 0, 1 };
	power_on();
	run(10000);
	CHECK(sit_backend.pin(&client, "0815", now) == PHONE_OK);
	run(120000);
	CHECK(modem.asked[0x201] == 1 && host.pins == 1 && host.pin_result == PHONE_UNCERTAIN && state()->pin_tries == 2);
	look_at();

	begin("three wrong PINs");
	strcpy(modem.pin, PIN);
	power_on();
	run(10000);
	for (unsigned i = 0; i < 5; i++) {
		(void)sit_backend.pin(&client, "0815", now);
		run(3000);
	}
	CHECK(modem.asked[0x201] == 3 && state()->sim == PHONE_SIM_PUK && state()->puk_tries == 10);
	look_at();

	begin("an operator's lock");
	modem.app = 4;
	power_on();
	run(20000);
	CHECK(state()->sim == PHONE_SIM_REFUSED && modem.asked[0x800] == 0);
	look_at();
}

/* ---- the network ---- */

static void
test_network(void)
{
	begin("refused by the network");
	modem.home = 3;
	power_on();
	run(60000);
	CHECK(state()->reg == PHONE_REG_DENIED && !state()->voice && !state()->sms && state()->bars == -1 && modem.asked[0x600] == 0);
	look_at();

	begin("lost and found again");
	power_on();
	run(30000);
	modem.data[1] = modem.data[2] = false;
	modem_say(&modem, 0x0604, "\0", 1, 1);
	modem_network(&modem, 2);
	run(10000);
	CHECK(state()->reg == PHONE_REG_SEARCHING && state()->bars == -1 && !state()->data.up);
	modem_network(&modem, 1);
	run(60000);
	CHECK(state()->reg == PHONE_REG_HOME && state()->data.up && state()->voice && state()->bars == 4);
	look_at();

	begin("the internet context drops");
	power_on();
	run(30000);
	modem_drop_context(&modem, 1);
	run(1000);
	CHECK(!state()->data.up && state()->voice);
	run(20000);
	CHECK(state()->data.up && modem.asked[0x600] == 3);
	look_at();

	begin("the IMS context drops");
	power_on();
	run(30000);
	modem_drop_context(&modem, 2);
	run(500);
	CHECK(state()->data.up && !state()->voice);
	run(20000);
	CHECK(state()->voice && modem.asked[0x600] == 3);
	look_at();

	begin("no server for calls");
	modem.servers = false;
	power_on();
	run(600000);
	CHECK(state()->data.up && !state()->voice && state()->sms && modem.asked[0xd08] == 0);
	look_at();

	begin("data refused for good");
	modem.faults[0] = (struct fault){ REFUSE, 0x0600, 33, 1000 };
	power_on();
	run(3600000);
	CHECK(!state()->data.up && state()->data_error == 33 && modem.asked[0x600] == 10);
	look_at();

	begin("data refused at first");
	modem.faults[0] = (struct fault){ REFUSE, 0x0600, 33, 3 };
	power_on();
	run(300000);
	CHECK(state()->data.up && state()->voice && state()->data_error == 0);
	look_at();

	begin("the answer about data is lost: seen in the list");
	modem.faults[0] = (struct fault){ LOSE, 0x0600, 0, 1 };
	modem.keeps_quiet = 0x0604;
	power_on();
	run(90000);
	CHECK(state()->data.up && state()->voice && modem.asked[0x600] == 2);
	look_at();

	begin("a context that is said to be there and is not");
	modem.faults[0] = (struct fault){ BUT_DO_NOT, 0x0600, 0, 1 };
	power_on();
	run(90000);
	CHECK(state()->data.up && modem.data[1]);
	look_at();

	begin("the radio refuses at first");
	modem.faults[0] = (struct fault){ REFUSE, 0x0800, 2, 2 };
	power_on();
	run(20000);
	CHECK(state()->power == PHONE_RADIO_OFF);
	run(80000);
	CHECK(state()->voice && modem.asked[0x800] == 3);
	look_at();
}

/* every question of the start and of the looks: lost, late, short, refused, longer than it says. It may be slower, never stuck,
 * and never harmful */
static void
test_faults(void)
{
	static const uint16_t what[] = { 0x0000, 0x0200, 0x0600, 0x0602, 0x0603, 0x0613, 0x0625, 0x0700, 0x0701, 0x0702, 0x0710, 0x0748, 0x0800,
		0x0801, 0x0900, 0x0d07, 0x0d08, 0x0d39 };

	for (unsigned i = 0; i < sizeof(what) / sizeof(what[0]); i++) {
		for (unsigned kind = LOSE; kind <= LIE; kind++) {
			for (uint32_t value = 0; value < (kind == SHORT ? 40u : 1u); value += 3) {
				static char name[60];

				snprintf(name, sizeof(name), "%04x, fault %u of %u", what[i], kind, value);
				begin(name);
				modem.faults[0] = (struct fault){ (enum fault_kind)kind, what[i], kind == LATE ? 50000 : kind == SHORT ? value : 2, 1 };
				power_on();
				run(400000);
				CHECK(state()->data.up && state()->voice && state()->sms && state()->bars == 4);
				CHECK(kind != LATE || client.late == 1);
				look_at();
			}
		}
	}
}

static void
test_over(void)
{
	uint8_t id;

	begin_ready("the modem starts over in a call and a text");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(2000);
	CHECK(sit_backend.send_text(&client, 5, (const uint8_t *)"\1\0\3\x91\x21\x43\0\0\1\x41", 10, now) == PHONE_OK);
	modem_power_on(&modem, now);
	modem.radio = false;
	modem_say(&modem, 0x0804, NULL, 0, 1);
	run(100);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_LOST && host.ended.id == id);
	CHECK(host.sent == 1 && host.sent_result == PHONE_UNCERTAIN && host.tag == 5);
	CHECK(!state()->voice && !state()->data.up);
	run(60000);
	CHECK(state()->voice && state()->data.up && modem.asked[0xd00] == 1 && host.sent == 1);
	look_at();

	begin("a modem that was there before this program");
	modem_power_on(&modem, now);
	run(1000);
	modem.radio = modem.attach = modem.allowed = true;
	modem.reg = 1;
	modem.data[1] = true;
	modem.calls[0] = (struct modem_call){ .id = 3, .state = 0, .ims = false };
	memset(modem.out, 0, sizeof(modem.out));
	sit_client_init(&client, &config, &the_host);
	sit_backend.modem(&client, true, now);
	run(3000);
	CHECK(state()->reg == PHONE_REG_HOME && state()->data.up && modem.calls[0].id == 0);      /* (the call nobody knows: ended) */
	run(60000);
	CHECK(state()->voice && modem.asked[0x800] == 0);
	look_at();
}

/* ---- calls ---- */

static void
test_calls(void)
{
	uint8_t id = 0, two = 0;

	begin_ready("a call out");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK && id != 0);
	CHECK(host.last.state == PHONE_CALL_DIALING && host.last.outgoing && strcmp(host.last.number, CALLED) == 0);
	CHECK(strcmp(modem.last_number, CALLED) == 0);
	CHECK(sit_backend.dial(&client, CALLED, &two, now) == PHONE_NOT_NOW);
	CHECK(sit_backend.tone(&client, id, '5', now) == PHONE_NOT_NOW);
	run(2000);
	CHECK(host.last.state == PHONE_CALL_ALERTING);
	modem_call_state(&modem, 1, 0, 0);
	run(1000);
	CHECK(host.last.state == PHONE_CALL_ACTIVE);
	CHECK(sit_backend.radio(&client, false, now) == PHONE_NOT_NOW);
	CHECK(sit_backend.tone(&client, id, '#', now) == PHONE_OK && modem.asked[0xd0a] == 1);
	CHECK(sit_backend.tone(&client, id, 'x', now) == PHONE_BAD && sit_backend.tone(&client, 77, '1', now) == PHONE_BAD);
	run(600000);
	CHECK(host.last.state == PHONE_CALL_ACTIVE && host.ends == 0 && modem.asked[0xd03] == 0);
	CHECK(sit_backend.call(&client, 0) != NULL && sit_backend.call(&client, 1) == NULL);
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK && sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(1000);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_NORMAL && modem.asked[0xd03] == 1 && sit_backend.call(&client, 0) == NULL);
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_BAD);
	look_at();

	begin_ready("a call out that the other side ends, and a busy one");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(1500);
	modem_call_state(&modem, 1, 0, 0);
	run(100);
	modem_call_state(&modem, 1, 6, 16);
	run(100);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_NORMAL);
	CHECK(sit_backend.dial(&client, CALLED, &two, now) == PHONE_OK && two != id);
	run(1500);
	modem_call_state(&modem, 2, 6, 17);
	run(100);
	CHECK(host.ends == 2 && host.ended.end == PHONE_END_FAILED);
	look_at();

	begin_ready("numbers that are not dialled");
	{
		static const char *const never[] = { "112", "911", "+112", "999", "000", "08", "110", "118", "119" };
		static const char *const bad[] = { "", "+", "*21*5550100#", "#06#", "12a4", "1234 5678", "123456789012345678901", "tel:5550100", "+49+1" };

		for (unsigned i = 0; i < 9; i++) {
			CHECK(sit_backend.dial(&client, never[i], &id, now) == PHONE_EMERGENCY);
			CHECK(sit_backend.dial(&client, bad[i], &id, now) == PHONE_BAD);
		}
		CHECK(modem.asked[0xd00] == 0 && modem.asked[1] == 0 && host.calls_said == 0);
	}
	look_at();

	begin_ready("a call in, answered");
	modem_ring(&modem, 7, CALLER, true);
	run(100);
	CHECK(host.last.state == PHONE_CALL_INCOMING && !host.last.outgoing && strcmp(host.last.number, CALLER) == 0);
	id = host.last.id;
	CHECK(sit_backend.answer(&client, id, now) == PHONE_OK && sit_backend.answer(&client, id, now) == PHONE_OK);
	run(1000);
	CHECK(host.last.state == PHONE_CALL_ACTIVE && modem.asked[0xd02] == 1);
	run(60000);
	CHECK(host.ends == 0);
	modem_call_state(&modem, 7, 6, 16);
	run(100);
	CHECK(host.ends == 1 && host.ended.id == id);
	look_at();

	begin_ready("a call in, refused; one that gives up; one with a name for a number; one that hides it");
	modem_ring(&modem, 7, "sip:" CALLER "@ims.test;user=phone", true);
	run(100);
	CHECK(strcmp(host.last.number, CALLER) == 0 && sit_backend.hang_up(&client, host.last.id, now) == PHONE_OK);
	run(500);
	CHECK(host.ends == 1 && modem.calls[0].id == 0);
	modem_ring(&modem, 8, "Anonymous", true);
	run(100);
	CHECK(host.last.state == PHONE_CALL_INCOMING && host.last.number[0] == 0);
	modem_call_state(&modem, 8, 6, 16);
	run(100);
	CHECK(host.ends == 2);
	modem_ring(&modem, 9, "", true);
	run(100);
	CHECK(host.last.state == PHONE_CALL_INCOMING && host.last.number[0] == 0);
	modem_call_state(&modem, 9, 6, 16);
	run(100);
	modem_ring(&modem, 10, "1234567890123456789012345678901234567890123456789012345", true);
	run(100);
	CHECK(host.last.number[0] == 0);
	look_at();

	begin_ready("a second call while one is there: refused or waited for");
	modem_ring(&modem, 7, CALLER, true);
	run(100);
	id = host.last.id;
	CHECK(sit_backend.answer(&client, id, now) == PHONE_OK);
	run(500);
	modem_ring(&modem, 8, CALLED, true);
	run(100);
	two = host.last.id;
	CHECK(two != id && host.last.state == PHONE_CALL_WAITING);
	CHECK(sit_backend.answer(&client, two, now) == PHONE_NOT_NOW);
	CHECK(sit_backend.mute(&client, true, now) == PHONE_OK && modem.muted);
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(500);
	CHECK(host.ended.id == id && host.last.id == two && host.last.state == PHONE_CALL_INCOMING);
	CHECK(sit_backend.answer(&client, two, now) == PHONE_OK);
	run(500);
	CHECK(host.last.id == two && host.last.state == PHONE_CALL_ACTIVE && modem.muted);
	CHECK(sit_backend.hang_up(&client, two, now) == PHONE_OK);
	run(500);
	CHECK(!modem.muted && sit_backend.mute(&client, true, now) == PHONE_NOT_NOW);
	look_at();

	begin_ready("two ring at once: answered when it is sure which");
	modem_ring(&modem, 7, CALLER, true);
	run(100);
	id = host.last.id;
	modem_ring(&modem, 8, CALLED, true);
	run(100);
	two = host.last.id;
	CHECK(sit_backend.answer(&client, id, now) == PHONE_NOT_NOW && modem.asked[0xd02] == 0);
	CHECK(sit_backend.hang_up(&client, two, now) == PHONE_OK);
	run(500);
	CHECK(sit_backend.answer(&client, id, now) == PHONE_OK);
	run(500);
	CHECK(host.last.id == id && host.last.state == PHONE_CALL_ACTIVE);
	look_at();

	begin("circuit calls");
	config.ims = false;
	modem.circuit = true;
	power_on();
	run(30000);
	CHECK(sit_backend.dial(&client, "5550100", &id, now) == PHONE_OK);
	run(2000);
	CHECK(host.last.state == PHONE_CALL_ALERTING && modem.asked[1] == 1);
	CHECK(sit_backend.tone(&client, id, '1', now) == PHONE_NOT_NOW);
	modem_call_state(&modem, 1, 0, 0);
	run(200);
	CHECK(host.last.state == PHONE_CALL_ACTIVE && sit_backend.tone(&client, id, '1', now) == PHONE_UNSUPPORTED);
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(500);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_NORMAL);
	modem_ring(&modem, 4, CALLER, false);
	run(200);
	CHECK(host.last.state == PHONE_CALL_INCOMING && strcmp(host.last.number, CALLER) == 0);
	CHECK(sit_backend.answer(&client, host.last.id, now) == PHONE_OK);
	run(500);
	CHECK(host.last.state == PHONE_CALL_ACTIVE && modem.asked[4] == 1);
	modem_call_state(&modem, 4, 6, 0);
	run(500);
	CHECK(host.ends == 2 && host.ended.end == PHONE_END_NORMAL);
	look_at();
}

/* a call nobody can end is the worst that can happen here: it hears */
static void
test_call_faults(void)
{
	uint8_t id;

	begin_ready("dialling refused");
	modem.faults[0] = (struct fault){ REFUSE, 0x0d00, 2, 1 };
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(1000);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_FAILED && modem.asked[0xd00] == 1);
	look_at();

	begin_ready("dialled, said yes, and nothing happens");
	modem.faults[0] = (struct fault){ BUT_DO_NOT, 0x0d00, 0, 1 };
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(30000);
	CHECK(host.ends == 1 && modem.asked[0xd00] == 1 && modem.radio);
	look_at();

	begin_ready("the answer to the dialling is lost, the call is there");
	modem.faults[0] = (struct fault){ LOSE, 0x0d00, 0, 1 };
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(30000);
	CHECK(host.ends == 0 && host.last.state == PHONE_CALL_ALERTING && modem.asked[0xd00] == 1);
	look_at();

	begin_ready("hung up before the modem has a number for it");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK && sit_backend.hang_up(&client, id, now) == PHONE_OK);
	CHECK(modem.asked[0xd03] == 0);
	run(5000);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_NORMAL && modem.calls[0].id == 0);
	run(60000);
	/* (its "it rings" comes after its end: taken for a call nobody knows, refused, not in the list. Not a reason for the radio) */
	CHECK(modem.asked[0xd03] == 2 && modem.radio && sit_backend.call(&client, 0) == NULL);
	look_at();

	begin_ready("a hang-up whose answer is lost");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(2000);
	modem.faults[0] = (struct fault){ LOSE, 0x0d03, 0, 1 };
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(30000);
	CHECK(host.ends == 1 && modem.radio);
	look_at();

	begin_ready("a hang-up that does nothing, once");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(2000);
	modem.faults[0] = (struct fault){ BUT_DO_NOT, 0x0d03, 0, 1 };
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(30000);
	CHECK(host.ends == 1 && modem.asked[0xd03] == 2 && modem.radio && modem.calls[0].id == 0);
	look_at();

	begin_ready("a hang-up that never does anything: the radio goes off");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(2000);
	modem.faults[0] = (struct fault){ BUT_DO_NOT, 0x0d03, 0, 1000 };
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(60000);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_LOST && !modem.radio && modem.calls[0].id == 0);
	look_at();

	begin_ready("answering refused");
	modem_ring(&modem, 7, CALLER, true);
	run(100);
	id = host.last.id;
	modem.faults[0] = (struct fault){ REFUSE, 0x0d02, 2, 1 };
	CHECK(sit_backend.answer(&client, id, now) == PHONE_OK);
	run(1000);
	CHECK(host.ends == 0 && sit_backend.answer(&client, id, now) == PHONE_OK);
	run(1000);
	CHECK(host.last.state == PHONE_CALL_ACTIVE);
	look_at();

	begin_ready("a call that rings on after its ring was lost");
	modem_ring(&modem, 7, CALLER, true);
	memset(modem.out, 0, sizeof(modem.out));
	modem_call_state(&modem, 7, 4, 0);
	run(100);
	CHECK(host.last.state == PHONE_CALL_INCOMING && host.last.number[0] == 0);
	look_at();

	begin_ready("an active call nobody here knows");
	modem.calls[0] = (struct modem_call){ .id = 5, .state = 0, .ims = true };
	modem_call_state(&modem, 5, 0, 0);
	run(2000);
	CHECK(modem.calls[0].id == 0 && modem.asked[0xd03] == 1);
	look_at();

	begin_ready("more calls than there is room for");
	for (uint8_t i = 1; i <= 8; i++) {
		modem_ring(&modem, i, CALLER, true);
	}
	run(500);
	CHECK(sit_backend.call(&client, PHONE_CALLS - 1) != NULL && sit_backend.call(&client, PHONE_CALLS) == NULL);
	look_at();
}

/* ---- texts ---- */

static const uint8_t a_text[] = { 0x01, 0x00, 0x0b, 0x91, 0x51, 0x55, 0x10, 0x00, 0x21, 0xf3, 0x00, 0x00, 0x05, 0xe8, 0x32, 0x9b, 0xfd, 0x06 };
static const uint8_t a_pdu[] = { 0x07, 0x91, 0x21, 0x20, 0x55, 0x05, 0x21, 0xf3, 0x00, 0x0b, 0x91, 0x21, 0x20, 0x55, 0x05, 0x21, 0xf3, 0x00, 0x00,
	0x62, 0x90, 0x92, 0x21, 0x43, 0x65, 0x00, 0x05, 0xe8, 0x32, 0x9b, 0xfd, 0x06 };

static void
test_texts(void)
{
	for (unsigned ims = 0; ims < 2; ims++) {
		uint32_t sends = ims ? 0xd1b : 0x100;

		begin(ims ? "texts over IMS" : "texts the old way");
		config.ims = ims != 0;
		modem.circuit = !ims;
		power_on();
		run(30000);
		CHECK(sit_backend.send_text(&client, 41, a_text, sizeof(a_text), now) == PHONE_OK);
		CHECK(sit_backend.send_text(&client, 42, a_text, sizeof(a_text), now) == PHONE_NOT_NOW);
		run(3000);
		CHECK(host.sent == 1 && host.tag == 41 && host.sent_result == PHONE_OK && host.reference == 0x2a && modem.asked[sends] == 1);
		CHECK(modem.last_text[0] == sizeof(a_text) && memcmp(modem.last_text + 1, a_text, sizeof(a_text)) == 0);
		CHECK(sit_backend.send_text(&client, 43, a_text, 4, now) == PHONE_BAD && sit_backend.send_text(&client, 43, a_text, 177, now) == PHONE_BAD);
		modem.text_cause = 38;
		CHECK(sit_backend.send_text(&client, 43, a_text, sizeof(a_text), now) == PHONE_OK);
		run(3000);
		CHECK(host.sent == 2 && host.sent_result == PHONE_REFUSED && host.cause == 38 && modem.asked[0x108] == 1);
		modem.faults[0] = (struct fault){ LOSE, (uint16_t)(ims ? 0x0d1b : 0x0100), 0, 1 };
		CHECK(sit_backend.send_text(&client, 44, a_text, sizeof(a_text), now) == PHONE_OK);
		run(200000);
		CHECK(host.sent == 3 && host.sent_result == PHONE_UNCERTAIN && modem.asked[sends] == 3);
		modem.text_cause = 0;
		modem.faults[0] = (struct fault){ SHORT, (uint16_t)(ims ? 0x0d1b : 0x0100), 100, 1 };
		CHECK(sit_backend.send_text(&client, 45, a_text, sizeof(a_text), now) == PHONE_OK);
		run(3000);
		CHECK(host.sent == 4 && host.sent_result == PHONE_UNCERTAIN && modem.asked[sends] == 4);

		modem_text(&modem, ims ? 0x0d1e : 0x010c, 0x77, a_pdu, sizeof(a_pdu));
		run(200);
		CHECK(host.texts == 1 && host.text_n == sizeof(a_pdu) && memcmp(host.text, a_pdu, sizeof(a_pdu)) == 0);
		CHECK(modem.acks == 1 && modem.last_ack == 1 && modem.last_ack_reference == 0x77 && modem.asked[ims ? 0xd1d : 0x102] == 1);
		modem_text(&modem, ims ? 0x0d20 : 0x010d, 0x78, a_pdu, sizeof(a_pdu));
		run(200);
		CHECK(host.texts == 2 && modem.acks == 2);
		host.disk_full = true;
		modem_text(&modem, ims ? 0x0d1e : 0x010c, 0x79, a_pdu, sizeof(a_pdu));
		run(200);
		CHECK(host.texts == 2 && modem.acks == 3 && modem.last_ack == 0);
		host.disk_full = false;
		modem_say(&modem, ims ? 0x0d1e : 0x010c, "\x79\x20\x07\x91", 4, 1);        /* cut short */
		run(200);
		CHECK(host.texts == 2 && modem.acks == 4 && modem.last_ack == 0);
		look_at();
	}

	begin_ready("no service centre");
	modem.faults[0] = (struct fault){ REFUSE, 0x0108, 2, 1 };
	CHECK(sit_backend.send_text(&client, 1, a_text, sizeof(a_text), now) == PHONE_OK);
	run(1000);
	CHECK(host.sent == 1 && host.sent_result == PHONE_REFUSED && modem.asked[0xd1b] == 0);
	look_at();
}

/* somebody else's answers on the same channel, and what no one knows */
static void
test_strangers(void)
{
	uint8_t b[60] = { 1, 0, 0x00, 0x06, 60, 0, 3 };
	unsigned before;

	begin_ready("strangers' answers");
	before = host.states;
	hears(b, 60);
	CHECK(client.strays == 1 && client.late == 0 && host.states == before);
	{       /* one that looks like the refusal of what was just dialled, with another token */
		uint8_t no[12] = { 1, 0, 0x00, 0x0d, 12, 0, 9, 0, 0, 0, 2, 0 }, id;

		CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
		hears(no, 12);
		CHECK(host.ends == 0 && client.strays == 2);
		CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
		run(3000);
		before = host.states;
	}
	for (uint32_t what = 0; what < 0x10000; what++) {
		CHECK(sit_may_ask((uint16_t)what) == modem_takes((uint16_t)what));
	}
	CHECK(!sitc_ask(&client, 0x0804, SIT_HEAD, SIT_FOR_NOTHING, 0, 1000));
	b[0] = 2;
	b[2] = 0x77;
	b[3] = 0x77;
	hears(b, 60);
	CHECK(client.unknown >= 1);
	b[0] = 0;
	hears(b, 60);
	b[0] = 9;
	hears(b, 60);
	CHECK(client.broken == 2 && host.states == before);
	look_at();

	begin_ready("the kernel's channel is full");
	host.deaf = true;
	{
		uint8_t id;

		CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_NOT_NOW && host.calls_said == 0);
		CHECK(sit_backend.send_text(&client, 1, a_text, sizeof(a_text), now) == PHONE_NOT_NOW);
	}
	run(60000);
	host.deaf = false;
	run(60000);
	CHECK(state()->voice && state()->data.up);
	look_at();
}

/* damage: whatever comes, nothing is dialled, sent or tried that nobody asked for, and nothing is read past its end */
static void
test_damage(void)
{
	for (uint32_t seed = 1; seed <= 300; seed++) {
		uint32_t dials = 0, texts = 0, pins = 0;
		static char name[40];
		uint8_t id;

		snprintf(name, sizeof(name), "damage, seed %u", seed);
		begin(name);
		dice = seed * 7919;
		if (seed % 3 == 0) {
			strcpy(modem.pin, PIN);
		}
		modem.circuit = seed % 2 == 0;
		damage = 1 + seed % 4;
		power_on();
		for (unsigned i = 0; i < 60; i++) {
			run(1000 + roll(9000));
			switch (roll(8)) {
			case 0: dials += sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK; break;
			case 1: texts += sit_backend.send_text(&client, i, a_text, sizeof(a_text), now) == PHONE_OK; break;
			case 2: pins += pins < 2 && sit_backend.pin(&client, PIN, now) == PHONE_OK; break;
			case 3: modem_text(&modem, 0x0d1e, 1, a_pdu, sizeof(a_pdu)); break;
			case 4:
				if (modem.calls[4].id == 0 && modem.radio) {
					modem_ring(&modem, (uint8_t)(20 + i), CALLER, seed % 2 != 0);
				}
				break;
			case 5: (void)sit_backend.answer(&client, host.last.id, now); break;
			case 6: (void)sit_backend.hang_up(&client, host.last.id, now); break;
			default: (void)sit_backend.tone(&client, host.last.id, '1', now); break;
			}
			host.texts = modem.acks;                /* (counted apart here: a damaged one is refused) */
		}
		CHECK(modem.asked[0xd00] + modem.asked[1] == dials);
		CHECK(modem.asked[0xd1b] + modem.asked[0x100] <= texts);
		CHECK(modem.asked[0x201] == pins);
		if (strstr(modem.wrong, "context") == NULL && strstr(modem.wrong, "server") == NULL && strstr(modem.wrong, "card") == NULL &&
		    strstr(modem.wrong, "right") == NULL && strstr(modem.wrong, "tone") == NULL) {
			CHECK(modem.wrong[0] == 0);             /* (those pass on what was damaged; nothing else may be wrong) */
		}
		/* and when the damage stops, it finds its way back */
		damage = 0;
		modem_power_on(&modem, now);
		modem.pin[0] = 0;
		modem.app = 5;
		modem.wrong[0] = 0;
		sit_backend.modem(&client, false, now);
		client.want_radio = true;
		sit_backend.modem(&client, true, now);
		run(60000);
		CHECK(state()->voice && state()->data.up && sit_backend.call(&client, 0) == NULL);
		look_at();
	}
}

int
main(void)
{
	test_start();
	test_switches();
	test_card();
	test_network();
	test_over();
	test_calls();
	test_call_faults();
	test_texts();
	test_strangers();
	test_faults();
	test_damage();
	printf("sit_test: %u checks\n", checks);
	return 0;
}
