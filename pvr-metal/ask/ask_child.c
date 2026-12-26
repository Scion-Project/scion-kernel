/* SPDX-License-Identifier: MIT-0 */
/* One question, in the process that is there for it alone. */
#include "ask.h"
#include "ask_air.h"

#include "../tests/core/pvr_core.h"

#include "mm_log.h"
#include "mm_objects.h"
#include "mmd_abi.h"
#include "pvr_device.h"
#include "pvr_fake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

unsigned checks;        /* of what reads command lists (pvr_stream_check.h) */

bool
ask_connect(struct ask_gpu *gpu, const char *device)
{
	*gpu = (struct ask_gpu){ .name = device, .model = strcmp(device, "fake") == 0 };
	gpu->device = mmd_device_open(device, NULL);
	if (gpu->device == NULL) {
		fprintf(stderr, "pvr-ask: no GPU called %s: %s\n", device, mmd_last_error());
		return false;
	}
	if (gpu->model) {
		struct pvr_core *core = calloc(1, sizeof(*core));

		if (core == NULL) {
			return false;
		}
		pvr_core_begin(core, (struct pvr_fake *)mm_objects_gpu(gpu->device), &mm_objects_mm_device(gpu->device)->parts);
		core->may = true;
		/* and has no room for more draws than that, which the chip runs into with `many` triangles only */
		core->aside_each = 3;
	}
	gpu->library = mmd_library_new(gpu->device, ask_air, sizeof(ask_air), false);
	gpu->queue = mmd_queue_new(gpu->device);
	if (gpu->library == NULL || gpu->queue == NULL) {
		fprintf(stderr, "pvr-ask: %s\n", mmd_last_error());
		return false;
	}
	return true;
}

int
ask_child(const char *device, unsigned number, int to)
{
	const struct ask_question *q = ask_numbered(number);
	struct ask_answer a = { 0 };
	struct ask_gpu gpu;
	size_t sent = 0;

	if (q == NULL && number != ASK_ALIVE) {
		return 2;
	}
	if (q != NULL && (q->needs & ASK_MSAA) != 0) {
		setenv("MM_MSAA", "1", 1);
	}
	if (strcmp(device, "fake") == 0) {
		/* a GPU in software takes as long as it takes */
		setenv("MM_WATCHDOG_S", "0", 1);
	}
	mm_switches_reread();
	if (!ask_connect(&gpu, device) || !(q != NULL ? q->put(&gpu, &a) : ask_stores(&gpu, 1))) {
		return 1;
	}
	while (sent < a.n) {
		const ssize_t n = write(to, a.bytes + sent, a.n - sent);

		if (n <= 0) {
			return 1;
		}
		sent += (size_t)n;
	}
	fflush(NULL);
	/* the driver's threads need no goodbye */
	_exit(0);
}
