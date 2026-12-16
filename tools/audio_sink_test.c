/*
 * SPDX-License-Identifier: MIT-0
 *
 * HakiosAudio.driver's tries to open the speaker's node again (userland/src/hakios_audio_sink.h) on this machine, with a
 * made-up node: refused for a while, then there. What it checks: a try is made at the first stream start; none within
 * SINK_RETRY_GAP_NS of the last; the descriptor comes back once the node opens; the tries end at SINK_RETRY_TRIES and
 * nothing is opened after; which failures are said.
 *
 *   cc -O2 -Wall -Iuserland/src tools/audio_sink_test.c -o audio_sink_test && ./audio_sink_test
 * (tools/audio-sink-test.sh does that.)
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include "hakios_audio_sink.h"

static int opens, opens_until_there = -1;

static int
fake_open(void)
{
	opens++;
	if (opens_until_there >= 0 && opens > opens_until_there) {
		return 7;
	}
	errno = ENOENT;
	return -1;
}

static int failures;

static void
check(int ok, const char *what)
{
	if (!ok) {
		failures++;
		printf("FAIL: %s\n", what);
	}
}

int
main(void)
{
	struct sink_retry r = { 0 };
	int fd = -1;
	uint64_t t = 1000000000ull;

	/* the node comes on the third try */
	opens = 0;
	opens_until_there = 2;
	check(sink_retry(&r, t, fake_open, &fd) == SINK_RETRY_FAILED && r.error == ENOENT, "first try made and refused");
	check(sink_retry(&r, t + SINK_RETRY_GAP_NS / 2, fake_open, &fd) == SINK_RETRY_NOT_NOW && opens == 1,
	    "no try within the gap");
	check(sink_retry(&r, t + SINK_RETRY_GAP_NS, fake_open, &fd) == SINK_RETRY_FAILED && opens == 2, "second try after the gap");
	check(sink_retry(&r, t + 2 * SINK_RETRY_GAP_NS, fake_open, &fd) == SINK_RETRY_OPENED && fd == 7 && r.error == 0,
	    "the node opens on the third try");
	check(r.tries == 3, "three tries counted");

	/* a node that never comes: the tries end */
	struct sink_retry n = { 0 };
	unsigned said = 0, made = 0;

	opens = 0;
	opens_until_there = -1;
	for (unsigned i = 0; i < 4 * SINK_RETRY_TRIES; i++) {
		enum sink_retry_result res = sink_retry(&n, t + (uint64_t)i * SINK_RETRY_GAP_NS, fake_open, &fd);

		if (res == SINK_RETRY_FAILED) {
			made++;
			said += sink_retry_say(&n);
		}
		if (i >= SINK_RETRY_TRIES) {
			check(res == SINK_RETRY_GAVE_UP, "given up after the last try");
		}
	}
	check(made == SINK_RETRY_TRIES && opens == SINK_RETRY_TRIES, "exactly SINK_RETRY_TRIES tries a boot");
	check(said == SINK_RETRY_SAID + 1, "the first few failures and the last said, no more");

	/* time that goes backwards (another clock) never makes a try early: unsigned difference is huge, so a try is due */
	struct sink_retry b = { 0 };

	opens = 0;
	(void)sink_retry(&b, t, fake_open, &fd);
	check(sink_retry(&b, t - 1, fake_open, &fd) == SINK_RETRY_FAILED, "a clock that steps back does not stop the tries");

	if (failures == 0) {
		printf("audio_sink_test: ok (%u tries a boot, %llu ms apart, %u said)\n", SINK_RETRY_TRIES,
		    SINK_RETRY_GAP_NS / 1000000ull, SINK_RETRY_SAID + 1);
	}
	return failures == 0 ? 0 : 1;
}
