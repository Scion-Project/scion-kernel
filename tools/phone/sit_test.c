/* SPDX-License-Identifier: MIT-0 */
/*
 * sit_test.c: the SIT client (userland/src/phone/sit_*.c) against the made-up modem (modem.c), on this machine: the start, the
 * PIN, calls, texts, data, a modem that loses, delays, shortens and refuses, one that starts over in the middle, and one whose
 * messages are damaged at random. usage: tools/phone-test.sh. It says nothing about a real modem or network.
 */
#include "sit_host.h"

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

static void
test_config(void)
{
	static const char *const good[] = { "radio=1", "calls=1", "ims=1", "roaming=1", "nr=1", "apn=internet.test", "ip=ipv6", "ims_apn=ims2", "ims_ip=ipv4" };
	static const char *const bad[] = { "", "radio", "radio=", "radio=yes", "radio=11", "Radio=1", "apn=in ternet", "apn=.a", "ip=4", "=1", "radi=1", "nr =1" };
	struct sit_config c, was;

	sit_config_none(&c);
	CHECK(!c.radio && !c.calls && !c.ims && !c.abroad && !c.nr && c.apn[0] == 0 && c.ip == SIT_IP4 && c.ims_ip == SIT_IP46 && strcmp(c.ims_apn, "ims") == 0);
	was = c;
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!sit_config_line(&c, bad[i]));
	}
	CHECK(!c.radio && c.apn[0] == 0);
	c = was;
	for (unsigned i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
		CHECK(sit_config_line(&c, good[i]));
	}
	CHECK(c.radio && c.calls && c.ims && c.abroad && c.nr && strcmp(c.apn, "internet.test") == 0 && c.ip == SIT_IP6 && c.ims_ip == SIT_IP4);
	CHECK(strcmp(c.ims_apn, "ims2") == 0 && sit_config_line(&c, "radio=0") && !c.radio);
}

int
main(void)
{
	scenario = "the configuration";
	test_config();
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
