/* SPDX-License-Identifier: MIT-0 */
/* What native-metal asks of every back end before it takes a descriptor (mm_log.h). Depth, stencil and Metal's visible
 * functions need no switch here; passes of several samples a pixel have one, and it is off until a phone has drawn them. */
#include "mm_log.h"
#include "pvr_device.h"

#include <pthread.h>

static struct pvr_switches {
	uint32_t pass_limit;            /* MM_PASS_LIMIT: passes sent to the GPU, for finding the one that stops it */
	bool msaa;                      /* MM_MSAA=1: passes and pipelines of 4 samples a pixel */
	unsigned hang_reports;          /* MM_HANG_REPORTS: jobs that did not finish, described in the log */
} pvr_switches;

void
mm_switches_reread(void)
{
	mm_log_open();
	pvr_switches.pass_limit = mm_env_uint("MM_PASS_LIMIT", UINT32_MAX, UINT32_MAX);
	pvr_switches.msaa = mm_env_uint("MM_MSAA", 0, 1) == 1;
	pvr_switches.hang_reports = mm_env_uint("MM_HANG_REPORTS", 1, 1000);
}

static const struct pvr_switches *
pvr_switches_read(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;

	pthread_once(&once, mm_switches_reread);
	return &pvr_switches;
}

uint32_t
mm_switch_pass_limit(void)
{
	const uint32_t limit = pvr_switches_read()->pass_limit;

	return limit != 0 ? limit : UINT32_MAX;
}

unsigned
mm_switch_hang_reports(void)
{
	const unsigned reports = pvr_switches_read()->hang_reports;

	return reports != 0 ? reports : 1;
}

bool
mm_switch_depth(void)
{
	return true;
}

bool
mm_switch_visible(void)
{
	return true;
}

bool
mm_switch_msaa(void)
{
	return pvr_switches_read()->msaa;
}

bool
pvr_device_samples(uint32_t count, uint8_t *log2)
{
	*log2 = count == 4 ? 2 : 0;
	return count <= 1 || (count == 4 && mm_switch_msaa());
}
