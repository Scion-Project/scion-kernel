// SPDX-License-Identifier: MIT-0
/*
 * tools/camera-seq: one scenario: seq "BOOT-ARGS" [SECONDS]. The driver's init with those boot-args, its thread(s) run in
 * turn until they end or the scenario's (virtual) time is up, then the kernel's way out (quiesce). The trace on stdout.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "seq.h"
void hakios_exynos_camera_init(void);
void hakios_exynos_camera_quiesce(void);
int
main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: seq \"boot-args\" [seconds]\n");
		return 2;
	}
	seq_traps();
	seq_set_bootargs(argv[1]);
	{
		const char *at = strstr(argv[1], "seq_shot=");
		unsigned long long t = 0;
		unsigned n = 1, tp = 0;

		char list[200];

		if (at && sscanf(at, "seq_shot=%llu:%u:%u", &t, &n, &tp) >= 1) {
			seq_set_shot(t, n, tp);
		}
		at = strstr(argv[1], "seq_absent=");
		if (at && sscanf(at, "seq_absent=%199s", list) == 1) {
			seq_set_absent(list);
		}
	}
	seq_trace("scenario: %s", argv[1]);
	seq_set_limit(argc > 2 ? strtoull(argv[2], NULL, 0) : 30);
	seq_cut_armed = 1;
	if (setjmp(seq_cut) == 0) {
		hakios_exynos_camera_init();
		seq_trace("init returned");
		while (seq_run_next_thread()) {
			seq_trace("thread returned");
		}
	}
	seq_cut_armed = 0;
	seq_trace("quiesce");
	hakios_exynos_camera_quiesce();
	seq_trace("end");
	return 0;
}
