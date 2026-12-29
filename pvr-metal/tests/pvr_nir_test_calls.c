/* SPDX-License-Identifier: MIT-0 */
/* The kernel tests/air/calls.py writes: functions called through pointers, tables chosen while it runs, structs copied and
 * returned whole. */
#include "pvr_nir_test.h"
#include "pvr_nir_run.h"

#include "util/u_math.h"

#include <string.h>

#define THREADS 256u
#define RESULTS 9u
#define WORDS   8u
#define SMALL   14u             /* bytes of seven halves */
#define BYTES   8192u           /* where three of each thread's are */

static struct run run;

/* what the four functions of the table make of a float and a number */
static void
calls_want(float x, uint32_t n, float *y, uint32_t *m)
{
	switch (n % 4u) {
	case 0: *y = x + 1.0f; *m = n; break;
	case 1: *y = x * 2.0f; *m = n + 100u; break;
	case 2: *y = x > 500.0f ? x : -x; *m = x > 500.0f ? n * 3u : 7u; break;
	default: *y = 0.5f; *m = n ^ 255u; break;
	}
}

static void
calls_thread(const uint32_t *got, const uint32_t *in, uint32_t group)
{
	const uint32_t n = in[0];
	const uint8_t *bytes = (const uint8_t *)&in[4];
	uint32_t m;
	float y;

	calls_want(uif(in[1]), n, &y, &m);
	test_check(got[0] == fui(y), "the float a function out of a table returns", got[0], fui(y));
	test_check(got[1] == m, "the number it returns", got[1], m);
	m = (n & 4u ? 901u : 11u) + n % 4u;
	test_check(got[2] == m, "a word of one of two tables", got[2], m);
	test_check(got[3] == in[3], "a float of a struct returned whole", got[3], in[3]);
	test_check(got[4] == bytes[1], "a byte of it", got[4], bytes[1]);
	test_check(got[5] == bytes[6], "a later byte of it", got[5], bytes[6]);
	m = n & 4u ? n * 9u : n + 5u;
	test_check(got[6] == m, "what a function that returns nothing wrote", got[6], m);
	test_check(got[7] == (n ^ 255u), "a function that is the same for all", got[7], n ^ 255u);
	test_check(got[8] == group, "the number of the threadgroup", got[8], group);
}

bool
test_calls(const char *file, nir_builder *b)
{
	uint32_t *in = (uint32_t *)run.buffer[1];
	uint8_t want[RUN_BYTES];

	if (strstr(file, "pvr_calls_cs") == NULL) {
		return false;
	}
	memset(&run, 0, sizeof(run));
	run.groups[0] = 4;
	run.groups[1] = run.groups[2] = run.local[1] = run.local[2] = 1;
	run.local[0] = THREADS / 4u;
	for (unsigned i = 0; i < THREADS * WORDS; i++) {
		in[i] = i % WORDS == 0 ? test_random() % 4096u : i % WORDS < 4u ? fui((float)(test_random() % 1000u)) : test_random();
	}
	memset(run.buffer[2], 0xa5, RUN_BYTES);
	memcpy(want, run.buffer[2], RUN_BYTES);
	for (unsigned i = 0; i < RUN_BYTES; i++) {
		run.buffer[3][i] = (uint8_t)test_random();
	}
	memcpy(want, run.buffer[3], THREADS * SMALL);
	memcpy(want + BYTES, run.buffer[3] + BYTES, THREADS * 3u);
	if (!test_run(b, &run)) {
		return true;
	}
	for (unsigned i = 0; i < THREADS; i++) {
		calls_thread((const uint32_t *)run.buffer[0] + RESULTS * i, in + WORDS * i, i / run.local[0]);
	}
	for (unsigned i = 0; i < RUN_BYTES; i++) {
		test_check(run.buffer[2][i] == want[i], "a byte of structs copied one right behind the other", run.buffer[2][i], want[i]);
	}
	return true;
}
