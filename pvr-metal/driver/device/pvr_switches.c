/* SPDX-License-Identifier: MIT-0 */
/* What native-metal asks of every back end before it takes a descriptor (mm_log.h). Depth, stencil and Metal's visible
 * functions need no switch here; several samples a pixel are refused, as the compiler has no words for them yet. */
#include "mm_log.h"

#include <pthread.h>

static struct pvr_switches {
	uint32_t pass_limit;            /* MM_PASS_LIMIT: passes sent to the GPU, for finding the one that stops it */
	unsigned hang_reports;          /* MM_HANG_REPORTS: jobs that did not finish, described in the log */
} pvr_switches;

void
mm_switches_reread(void)
{
	mm_log_open();
	pvr_switches.pass_limit = mm_env_uint("MM_PASS_LIMIT", UINT32_MAX, UINT32_MAX);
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
	return false;
}
