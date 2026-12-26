/* SPDX-License-Identifier: MIT-0 */
/*
 * service_texts_test.h: the texts a program sends, their pieces and the network's reports of them: a part of
 * tools/phone/service_test.c, which includes this file once, after its made-up modem and its helpers.
 */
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
