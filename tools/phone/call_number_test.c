/* SPDX-License-Identifier: MIT-0 */
/* What the Galaxy S9's telephonyd dials and what it refuses (userland/src/call_ask.h). Run by tools/phone-test.sh. */
#include <stdio.h>
#include "../call_ask.h"

static int failed;
#define CHECK(x) do { if (!(x)) { printf("call_number_test: line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)

static bool
becomes(const char *typed, const char *dialled)
{
	char to[PHONE_NUMBER];

	return call_number_clean(typed, to) && strcmp(to, dialled) == 0;
}

int
main(void)
{
	static const char *const refused[] = { "", "+", " ", "*31#000600700", "*#06#", "000600700,1", "tel:500", "5+00", "++48500",
	    "000600700p1", "123456789012345678901", "0000000000000000000000000000000000000000000000000000000000000" };
	static const char *const emergency[] = { "112", "9 1 1", "(999)", "+112", "1\xc2\xa0" "12", "\xe2\x80\xad" "112\xe2\x80\xac", "1-1-2", "10111" };
	char to[PHONE_NUMBER];

	CHECK(becomes("000600700", "000600700"));
	CHECK(becomes("+48 000 600 700", "+48000600700"));
	CHECK(becomes("(12) 345-67.89/0", "1234567890"));
	CHECK(becomes("\xe2\x80\xad+48\xc2\xa0" "000600700\xe2\x80\xac", "+48000600700"));
	CHECK(becomes("12345678901234567890", "12345678901234567890"));
	for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
		CHECK(!call_number_clean(refused[i], to));
	}
	for (size_t i = 0; i < sizeof(emergency) / sizeof(emergency[0]); i++) {
		CHECK(call_number_clean(emergency[i], to) && phone_is_emergency(to));
	}
	CHECK(call_number_clean("000600112", to) && !phone_is_emergency(to));
	return failed;
}
