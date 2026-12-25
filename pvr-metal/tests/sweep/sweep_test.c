/* SPDX-License-Identifier: MIT-0 */
/* pvr-sweep's own parts: what became of a function that is made, refused, falls over or never ends, and reasons counted. */
#include "sweep.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void
test_makes(void *with, struct sweep_result *r)
{
	r->end = SWEEP_MADE;
	r->stage = 'k';
	r->words = *(uint32_t *)with;
}

static void
test_refuses(void *with, struct sweep_result *r)
{
	(void)with;
	r->end = SWEEP_REFUSED;
	snprintf(r->why, sizeof(r->why), "nobody knows how");
}

static void
test_falls(void *with, struct sweep_result *r)
{
	r->end = SWEEP_MADE;
	(void)with;
	fprintf(stderr, "the first line\nwhat went wrong\n\n");
	abort();
}

static void
test_leaves(void *with, struct sweep_result *r)
{
	(void)with;
	(void)r;
	_exit(3);
}

static void
test_never_ends(void *with, struct sweep_result *r)
{
	r->end = SWEEP_MADE;
	(void)with;
	for (;;) {
		pause();
	}
}

static int
test_one(sweep_work *work, enum sweep_end end, const char *why)
{
	uint32_t words = 77;
	struct sweep_result r;

	memset(&r, 0xee, sizeof(r));
	sweep_alone(work, &words, 1, &r);
	if (r.end != end || (why != NULL && strcmp(r.why, why) != 0) || (end == SWEEP_MADE && (r.words != 77 || r.stage != 'k')) ||
	    (end == SWEEP_SLOW && (r.ms < 900 || r.ms > 30000))) {
		printf("sweep-test: %s, %u ms, \"%s\", and not %s, \"%s\"\n", sweep_end_name(r.end), r.ms, r.why, sweep_end_name(end), why ? why : "");
		return 1;
	}
	return 0;
}

static void
test_count(enum sweep_end end, const char *why, const char *name)
{
	struct sweep_result r = { .end = end };

	snprintf(r.why, sizeof(r.why), "%s", why);
	sweep_count(&r, name);
}

int
main(void)
{
	int wrong = 0;

	wrong += test_one(test_makes, SWEEP_MADE, "");
	wrong += test_one(test_refuses, SWEEP_REFUSED, "nobody knows how");
	wrong += test_one(test_makes, SWEEP_MADE, "");          /* nothing is left of the one before */
	wrong += test_one(test_falls, SWEEP_CRASHED, "what went wrong");
	wrong += test_one(test_leaves, SWEEP_CRASHED, "it left with 3");
	wrong += test_one(test_never_ends, SWEEP_SLOW, NULL);

	/* the script compares what this prints: one reason for two functions, whatever their names and numbers, the most frequent first */
	test_count(SWEEP_REFUSED, "function a: a vector of 32 parts", "a");
	test_count(SWEEP_REFUSED, "function b7: no room", "b7");
	test_count(SWEEP_REFUSED, "function b7: no room", "c");
	test_count(SWEEP_CRASHED, "no room", "d");
	test_count(SWEEP_REFUSED, "function e: no room -- and why that is so", "e");
	test_count(SWEEP_MADE, "", "f");
	test_count(SWEEP_NOTHING, "", "g");
	sweep_reasons();
	return wrong != 0;
}
