/* SPDX-License-Identifier: MIT-0 */
/*
 * call_ask.h: what the Galaxy S9's call screen (call_screen.h, in SpringBoard) and the Phone app's keypad (phone_dial.h) ask of
 * telephonyd (telephonyd_calls.h), which is root and writes the kernel's sysctls (drivers/modem/shannon/hakios.shannon_call.c).
 * One XPC message per request: "op", and "number" or "value"; the answer: "error", an errno, and "number" for "caller".
 * Host test: tools/phone/call_number_test.c (tools/phone-test.sh).
 */
#ifndef CALL_ASK_H
#define CALL_ASK_H

#include "phone/phone.h"

#define CALL_SERVICE    "com.hakios.calls"

/*
 * A number as somebody typed or stored it, made ready to be dialled: spaces, brackets, dashes, dots and slashes go, and so does what is
 * not ASCII (no-break spaces, the marks for the direction of writing). false: something else is in it, such as '*', '#' or a letter.
 */
static inline bool
call_number_clean(const char *from, char to[PHONE_NUMBER])
{
	size_t n = 0;

	for (; *from != 0; from++) {
		unsigned char c = (unsigned char)*from;

		if (c >= 0x80 || strchr(" ()-./", c) != NULL) {
			continue;
		}
		if (!((c >= '0' && c <= '9') || (c == '+' && n == 0)) || n + 1 >= PHONE_NUMBER) {
			return false;
		}
		to[n++] = (char)c;
	}
	to[n] = 0;
	return phone_number_ok(to);
}

#endif /* CALL_ASK_H */
