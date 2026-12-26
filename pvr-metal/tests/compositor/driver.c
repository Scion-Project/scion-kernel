/* SPDX-License-Identifier: MIT-0 */
/* What libpvr_metal.dylib and the program that loads it are on a phone: the table the front end calls the driver through, here filled
 * by the linker (nmd_fill.inc: a line for each call, made by build.py), and the device, here the simulated GPU with a software core. */
#define NMD_NO_MACROS
#include "NativeMetalDispatch.h"

#include "mm_log.h"
#include "mm_objects.h"
#include "mmd_abi.h"
#include "pvr_core.h"
#include "pvr_device.h"
#include "pvr_fake.h"

#include <stdio.h>
#include <stdlib.h>

struct nmd_table nmd = {
#include "nmd_fill.inc"
};
bool (*nmd_texture_swizzle)(NmbTexture *, uint64_t) = mm_texture_swizzle;
uint64_t (*nmd_texture_resource_id)(NmbTexture *) = mm_texture_resource_id;
uint64_t (*nmd_sampler_resource_id)(NmbSampler *) = mm_sampler_resource_id;
unsigned checks; /* the software core counts what it looked at */
static struct pvr_core core;

static void
refused(const char *call, const char *why)
{
	fprintf(stderr, "REFUSED %s: %s\n", call, why);
}

void
sm2_logs(const char *line)
{
	fprintf(stderr, "%s\n", line);
}

int
nmd_native(void)
{
	return 1;
}

void
nmd_app_state(int background)
{
	(void)background;
}

NmbDevice *
nmd_device_open(const char *loader, const char *cache)
{
	NmbDevice *d;

	(void)loader;
	setenv("MM_VISIBLE", "1", 0);
	setenv("MM_WATCHDOG_S", "3000", 1); /* a software core takes its time */
	mm_switches_reread();
	mm_set_refusal_hook(refused);
	d = mmd_device_open("fake", cache);
	if (d == NULL) {
		return NULL;
	}
	pvr_core_begin(&core, (struct pvr_fake *)mm_objects_gpu(d), &mm_objects_mm_device(d)->parts);
	core.may = true; /* what the core cannot do is said and left out */
	return d;
}
