/*
 * SPDX-License-Identifier: MIT-0
 *
 * camera_audio.h's decision: which of the capture audio source's failures the camera runs without. The second case is
 * the 18 December 2026 restart loop (phone 2, both cameras: -10868 from the audio source every ~1.5 s, the session torn
 * down and built again each time); before the fix it was passed on.
 */
#include <stdio.h>
#include <stdlib.h>

#include "camera_audio.h"

static int failed;

static void
expect(const char *what, bool got, bool want)
{
	if (got != want) {
		fprintf(stderr, "camera_audio_test: FAILED: %s: %s, wanted %s\n", what, got ? "taken" : "passed on",
		    want ? "taken" : "passed on");
		failed++;
	}
}

int
main(void)
{
	expect("'nope': no capture audio", camera_audio_start_taken_as_started(false, true, 'n' << 24 | 'o' << 16 | 'p' << 8 | 'e'), true);
	expect("-10868: the format not supported (the 18 December loop)", camera_audio_start_taken_as_started(false, true, -10868), true);
	expect("started", camera_audio_start_taken_as_started(true, false, 0), false);
	expect("started, with a stale error", camera_audio_start_taken_as_started(true, true, -10868), false);
	expect("failed with no error", camera_audio_start_taken_as_started(false, false, 0), false);
	expect("another audio unit error (-10875, failed initialization)", camera_audio_start_taken_as_started(false, true, -10875), false);
	expect("a permission error ('!pri')", camera_audio_start_taken_as_started(false, true, 560557673), false);
	expect("+10868 is not -10868", camera_audio_start_taken_as_started(false, true, 10868), false);
	if (failed) {
		return EXIT_FAILURE;
	}
	printf("camera_audio_test: 8 cases hold\n");
	return EXIT_SUCCESS;
}
