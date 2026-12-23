/* SPDX-License-Identifier: MIT-0 */
/*
 * sms_test.c: userland/src/phone/sms_pdu.c on this machine: messages written out by hand from 23.040 and 23.038, every character
 * there and back, long texts cut into parts and put together again, and messages cut short and bent. usage: tools/phone-test.sh
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sms_pdu.h"

static unsigned checks;

#define CHECK(x) do { checks++; if (!(x)) { fprintf(stderr, "sms_test: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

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

static struct sms_in in;

/* from a piece of memory of its own size: a read past its end is caught */
static void
read_it(const uint8_t *pdu, uint32_t n)
{
	uint8_t *copy = malloc(n != 0 ? n : 1);

	memcpy(copy, pdu, n);
	sms_read(copy, n, &in);
	free(copy);
	CHECK(in.kind != SMS_BROKEN || in.text[0] == 0);
	CHECK(memchr(in.text, 0, sizeof(in.text)) != NULL && memchr(in.from, 0, sizeof(in.from)) != NULL);
	CHECK(in.part >= 1 && in.part <= in.parts);
}

static void
read_hex(const char *hex)
{
	uint8_t b[256];

	read_it(b, bytes(hex, b));
}

static void
test_read(void)
{
	/* "hello", 2026-09-22 12:34:56, no zone */
	read_hex("07912120550521f3" "000b912120550521f3" "00006290222143650005e8329bfd06");
	CHECK(in.kind == SMS_A_TEXT && strcmp(in.from, "+12025550123") == 0 && strcmp(in.text, "hello") == 0 && in.time == 1790080496);
	CHECK(in.parts == 1 && in.part == 1);
	/* two hours east; four and a half west; a day that is a leap year's last of February; no date at all */
	read_hex("00" "0004812143" "00006290222143658005e8329bfd06");
	CHECK(in.time == 1790080496 - 7200 && strcmp(in.from, "1234") == 0);
	read_hex("00" "0004812143" "00006290222143658905e8329bfd06");
	CHECK(in.time == 1790080496 + 18 * 900);
	read_hex("00" "0004812143" "00008220920000000005e8329bfd06");
	CHECK(in.time == 1835395200);
	read_hex("00" "0004812143" "00000000000000000005e8329bfd06");
	CHECK(in.time == 0 && strcmp(in.text, "hello") == 0);
	/* every day of the hundred years a date can say */
	{
		static const unsigned length[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
		int64_t day = 946684800;

		for (unsigned y = 0; y < 100; y++) {
			for (unsigned m = 1; m <= 12; m++) {
				for (unsigned d = 1; d <= length[m - 1] + (m == 2 && y % 4 == 0); d++, day += 86400) {
					char hex[80];

					snprintf(hex, sizeof(hex), "0000048121430000%u%u%u%u%u%u0000000005e8329bfd06", y % 10, y / 10, m % 10, m / 10, d % 10, d / 10);
					read_hex(hex);
					CHECK(in.time == day);
				}
			}
		}
	}
	/* a sender with a name, and an odd number of digits */
	read_hex("00" "0008d0c8329b0d" "00006290222143650005e8329bfd06");
	CHECK(strcmp(in.from, "Hell") == 0);
	/* the escape: a euro sign, brackets */
	read_hex("00" "0004812143" "00006290222143650006" "9bf286b7f101");
	CHECK(in.kind == SMS_A_TEXT && strcmp(in.text, "\xe2\x82\xac[]") == 0);
	/* UCS-2 with a character of two halves, and a half alone */
	read_hex("00" "0004812143" "000862902221436500080041d83dde000042");
	CHECK(strcmp(in.text, "A\xf0\x9f\x98\x80" "B") == 0);
	read_hex("00" "0004812143" "00086290222143650004d83d0042");
	CHECK(strcmp(in.text, "\xef\xbf\xbd" "B") == 0);
	/* parts: the 8-bit and the 16-bit number; a part 3 of 2 is no part */
	read_hex("00" "4004812143" "0000629022214365000c" "050003a50201" "906536fb0d");
	CHECK(in.kind == SMS_A_TEXT && in.parts == 2 && in.part == 1 && in.together == 0xa5 && strcmp(in.text, "Hello") == 0);
	read_hex("00" "4004812143" "0008629022214365000b" "06080412340302" "00410042");
	CHECK(in.parts == 3 && in.part == 2 && in.together == 0x1234 && strcmp(in.text, "AB") == 0);
	read_hex("00" "4004812143" "0008629022214365000a" "050003a50203" "00410042");
	CHECK(in.parts == 1 && in.part == 1 && strcmp(in.text, "AB") == 0);
	/* for a program: a port, 8-bit data, the card's; and silent ones */
	read_hex("00" "4004812143" "0008629022214365000b" "0605040b8423f0" "00410042");
	CHECK(in.kind == SMS_NOT_TEXT);
	read_hex("00" "0004812143" "00046290222143650002" "4142");
	CHECK(in.kind == SMS_NOT_TEXT && in.text[0] == 0);
	read_hex("00" "0004812143" "00f56290222143650002" "4142");
	CHECK(in.kind == SMS_NOT_TEXT);
	read_hex("00" "0004812143" "7f006290222143650005e8329bfd06");
	CHECK(in.kind == SMS_NOT_TEXT);
	read_hex("00" "0004812143" "40006290222143650005e8329bfd06");
	CHECK(in.kind == SMS_SILENT);
	/* "message waiting" in both alphabets is a text */
	read_hex("00" "0004812143" "00d06290222143650005e8329bfd06");
	CHECK(in.kind == SMS_A_TEXT && strcmp(in.text, "hello") == 0);
	read_hex("00" "0004812143" "00e062902221436500020041");
	CHECK(in.kind == SMS_A_TEXT && strcmp(in.text, "A") == 0);
	/* a report */
	read_hex("00" "022a" "0b912120550521f3" "62902221436500" "62902221436500" "00");
	CHECK(in.kind == SMS_A_REPORT && in.reference == 0x2a && in.status == 0 && strcmp(in.from, "+12025550123") == 0 && in.time == 1790080496);
	read_hex("00" "022a" "0b912120550521f3" "62902221436500" "62902221436500" "41");
	CHECK(in.kind == SMS_A_REPORT && in.status == 0x41);
	/* cut short, or longer than it can be */
	read_hex("00" "0004812143" "00006290222143650006e8329bfd06");
	CHECK(in.kind == SMS_BROKEN);
	read_hex("00" "4004812143" "00086290222143650004" "09000341");
	CHECK(in.kind == SMS_BROKEN);
	read_hex("00" "4004812143" "00086290222143650004" "03000941");
	CHECK(in.kind == SMS_BROKEN);
	read_hex("00" "4004812143" "00086290222143650004" "03000341");
	CHECK(in.kind == SMS_BROKEN);
	read_hex("00" "0021912120550521f300000000000000000000" "00006290222143650005e8329bfd06");
	CHECK(in.kind == SMS_BROKEN);
	read_hex("");
	read_hex("0d");
	CHECK(in.kind == SMS_BROKEN);
}

/* what is sent, made into what comes: the first byte, the time instead of nothing */
static uint32_t
comes_back(const uint8_t *t, uint32_t n, uint8_t *out)
{
	uint32_t address = 2u + (t[2] + 1u) / 2, at = 0;

	out[at++] = 0;
	out[at++] = t[0] & 0x40;
	memcpy(out + at, t + 2, address + 2);
	at += address + 2;
	memcpy(out + at, "\x62\x90\x22\x21\x43\x65\x00", 7);
	at += 7;
	memcpy(out + at, t + 2 + address + 2, n - 4 - address);
	return at + n - 4 - address;
}

static void
there_and_back(const char *text, uint32_t parts)
{
	char all[8000] = "";

	CHECK(sms_parts(text) == parts);
	for (uint32_t part = 1; part <= parts; part++) {
		uint8_t t[SMS_TPDU], b[SMS_TPDU + 20];
		uint32_t n = sms_write("+12025550123", text, part, 0xa5, true, t);

		CHECK(n != 0 && n <= 157);
		read_it(b, comes_back(t, n, b));
		CHECK(in.kind == SMS_A_TEXT && strcmp(in.from, "+12025550123") == 0 && in.parts == parts && in.part == part);
		CHECK(parts == 1 || in.together == 0xa5);
		CHECK((t[0] & 0x23) == 0x21);
		strcat(all, in.text);
	}
	CHECK(strcmp(all, text) == 0);
	{
		uint8_t t[SMS_TPDU];

		CHECK(sms_write("+12025550123", text, parts + 1, 0, false, t) == 0 && sms_write("+12025550123", text, 0, 0, false, t) == 0);
	}
}

static const char *
times(const char *s, unsigned n)
{
	static char out[8000];

	out[0] = 0;
	while (n-- > 0) {
		strcat(out, s);
	}
	return out;
}

static void
test_write(void)
{
	uint8_t t[SMS_TPDU], want[64];
	char every[600] = "";

	/* by hand: "hellohello" to a number abroad and one at home */
	CHECK(sms_write("+12025550123", "hellohello", 1, 0, false, t) == 22);
	CHECK(bytes("01000b912120550521f300000ae8329bfd4697d9ec37", want) == 22 && memcmp(t, want, 22) == 0);
	CHECK(sms_write("1234", "\xd0\x96", 1, 0, true, t) == 11 && bytes("21000481214300080204" "16", want) == 11 && memcmp(t, want, 11) == 0);

	/* every character of the alphabet and what follows the escape; the euro takes two places */
	strcpy(every, "@\xc2\xa3$\xc2\xa5\xc3\xa8\xc3\xa9\xc3\xb9\xc3\xac\xc3\xb2\xc3\x87\n\xc3\x98\xc3\xb8\r\xc3\x85\xc3\xa5"
	    "\xce\x94_\xce\xa6\xce\x93\xce\x9b\xce\xa9\xce\xa0\xce\xa8\xce\xa3\xce\x98\xce\x9e\xc3\x86\xc3\xa6\xc3\x9f\xc3\x89"
	    " !\"#\xc2\xa4%&'()*+,-./0123456789:;<=>?\xc2\xa1" "ABCDEFGHIJKLMNOPQRSTUVWXYZ\xc3\x84\xc3\x96\xc3\x91\xc3\x9c\xc2\xa7");
	there_and_back(every, 1);
	there_and_back("\xc2\xbf" "abcdefghijklmnopqrstuvwxyz\xc3\xa4\xc3\xb6\xc3\xb1\xc3\xbc\xc3\xa0\f^{}\\[~]|\xe2\x82\xac", 1);
	there_and_back("a", 1);
	/* where the parts end */
	there_and_back(times("x", 160), 1);
	there_and_back(times("x", 161), 2);
	there_and_back(times("x", 306), 2);
	there_and_back(times("x", 307), 3);
	there_and_back(times("\xe2\x82\xac", 80), 1);
	there_and_back(times("\xe2\x82\xac", 81), 2);           /* 162 places; 76 of them to a part, never cut after its escape */
	there_and_back(times("\xe2\x82\xac", 153), 3);
	there_and_back(times("\xd0\x96", 70), 1);
	there_and_back(times("\xd0\x96", 71), 2);
	there_and_back(times("\xd0\x96", 135), 3);
	there_and_back(times("\xf0\x9f\x98\x80", 35), 1);
	there_and_back(times("\xf0\x9f\x98\x80", 36), 2);
	there_and_back(times("\xf0\x9f\x98\x80", 67), 3);       /* 33 to a part: a character of two halves is not cut */
	there_and_back(times("x", 153 * 20), 20);
	CHECK(sms_parts(times("x", 153 * 20 + 1)) == 0);
	for (unsigned n = 1; n < 700; n++) {
		there_and_back(times(n % 3 == 0 ? "ab" : n % 3 == 1 ? "a\xe2\x82\xac" : "\xd0\x96" "a", n % 230 + 1),
		    sms_parts(times(n % 3 == 0 ? "ab" : n % 3 == 1 ? "a\xe2\x82\xac" : "\xd0\x96" "a", n % 230 + 1)));
	}
	/* what cannot be sent */
	CHECK(sms_parts("") == 0 && sms_parts("a\xff") == 0 && sms_parts("a\xc1\xa1") == 0 && sms_parts("\xed\xa0\x80") == 0 && sms_parts("\xe2\x82") == 0);
	CHECK(sms_write("", "a", 1, 0, false, t) == 0 && sms_write("+", "a", 1, 0, false, t) == 0 && sms_write("12a", "a", 1, 0, false, t) == 0);
	CHECK(sms_write("123456789012345678901", "a", 1, 0, false, t) == 0 && sms_write("12345678901234567890", times("x", 160), 1, 0, false, t) == 157);
}

static void
test_damage(void)
{
	static const char *const some[] = {
		"07912120550521f3000b912120550521f300006290222143650005e8329bfd06",
		"00400481214300006290222143650010050003a5020190653adc1e00112233", "00022a0b912120550521f3629022214365006290222143650000",
		"000008d0c8329b0d000862902221436500080041d83dde000042", "004004812143000862902221436500" "0b0605040b8423f000410042",
	};
	uint32_t dice = 1;

	for (uint32_t i = 0; i < 300000; i++) {
		uint8_t b[256];
		uint32_t n = bytes(some[i % 5], b);

#define ROLL(k) ((dice = dice * 1103515245u + 12345u) >> 8) % (k)
		for (uint32_t k = ROLL(5); k > 0; k--) {
			uint32_t where = ROLL(n);

			b[where] = (uint8_t)(ROLL(256));
		}
		read_it(b, i % 3 == 0 ? ROLL(n + 1) : n);
	}
}

int
main(void)
{
	test_read();
	test_write();
	test_damage();
	printf("sms_test: %u checks\n", checks);
	return 0;
}
