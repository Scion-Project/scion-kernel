/* SPDX-License-Identifier: MIT-0 */
/* sit_host.c: see sit_host.h */
#include "sit_host.h"

struct modem modem;
struct sit_client client;
struct sit_config config;
struct sit_host host;
uint64_t now;
unsigned checks;
const char *scenario;
uint32_t damage, dice = 1;

const uint8_t a_text[18] = { 0x01, 0x00, 0x0b, 0x91, 0x51, 0x55, 0x10, 0x00, 0x21, 0xf3, 0x00, 0x00, 0x05, 0xe8, 0x32, 0x9b, 0xfd, 0x06 };
const uint8_t a_pdu[32] = { 0x07, 0x91, 0x21, 0x20, 0x55, 0x05, 0x21, 0xf3, 0x00, 0x0b, 0x91, 0x21, 0x20, 0x55, 0x05, 0x21, 0xf3, 0x00, 0x00,
	0x62, 0x90, 0x92, 0x21, 0x43, 0x65, 0x00, 0x05, 0xe8, 0x32, 0x9b, 0xfd, 0x06 };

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

const struct phone_host the_host = {
	.write = host_write, .state = host_state, .call = host_call, .text = host_text, .text_sent = host_sent, .pin = host_pin, .log = host_log,
};

/* every message in a piece of memory of its own size: a read past its end is caught */
void
hears(const uint8_t *b, uint32_t n)
{
	uint8_t *copy = malloc(n != 0 ? n : 1);

	memcpy(copy, b, n);
	sit_backend.heard(&client, copy, n, now);
	free(copy);
}

uint32_t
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

void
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

const struct phone_state *
state(void)
{
	return sit_backend.state(&client);
}

void
look_at(void)
{
	CHECK(modem.wrong[0] == 0);
	for (size_t i = 0; i < sizeof(client.question); i++) {
		CHECK(client.question[i] == 0);         /* (no PIN, number or text stays in memory) */
	}
}

void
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

void
power_on(void)
{
	sit_client_init(&client, &config, &the_host);
	modem_power_on(&modem, now);
	sit_backend.modem(&client, true, now);
}

void
begin_ready(const char *name)
{
	begin(name);
	power_on();
	run(30000);
	CHECK(state()->voice && state()->sms && state()->data.up);
}
