// SPDX-License-Identifier: MIT-0
/* tools/abox-dtmf-test.sh: the keypad's tone, measured with one DFT bin a frequency */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "hakios.abox_dtmf.h"

#define FRAMES 4800     /* 100 ms at 48 kHz */

static int failed;
#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failed++; } } while (0)

static double
level(const int16_t *s, double hz)
{
	double re = 0, im = 0;

	for (int i = 0; i < FRAMES; i++) {
		re += s[2 * i] * cos(2 * M_PI * hz * i / 48000);
		im += s[2 * i] * sin(2 * M_PI * hz * i / 48000);
	}
	return 20 * log10(2 * sqrt(re * re + im * im) / FRAMES / 32768 + 1e-9);
}

int
main(void)
{
	static const char keys[] = "123456789*0#";
	static const double row[4] = { 697, 770, 852, 941 }, col[3] = { 1209, 1336, 1477 };
	static int16_t s[2 * FRAMES], was[2 * FRAMES];

	for (int k = 0; k < 12; k++) {
		memset(s, 0, sizeof(s));
		dtmf_key(keys[k]);
		CHECK(dtmf_add(s, FRAMES));
		for (int i = 0; i < 4; i++) {
			double db = level(s, row[i]);

			CHECK(i == k / 3 ? fabs(db + 15.6) < 1 : db < -35);
		}
		for (int i = 0; i < 3; i++) {
			double db = level(s, col[i]);

			CHECK(i == k % 3 ? fabs(db + 15.6) < 1 : db < -35);
		}
	}
	for (int i = 0; i < 2 * FRAMES; i++) {
		s[i] = i % 4 < 2 ? 32767 : -32768;
	}
	memcpy(was, s, sizeof(s));
	dtmf_add(s, FRAMES);
	for (int i = 0; i < 2 * FRAMES; i++) {
		CHECK((s[i] ^ was[i]) >= 0);    /* held at the end of the scale, not wrapped round */
	}
	memcpy(s, was, sizeof(s));
	dtmf_key('x');
	CHECK(!dtmf_add(s, FRAMES) && memcmp(s, was, sizeof(s)) == 0);
	printf("abox-dtmf-test: %s\n", failed ? "FAILED" : "ok");
	return failed != 0;
}
