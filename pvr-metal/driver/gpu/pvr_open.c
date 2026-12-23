/* SPDX-License-Identifier: MIT-0 */
/* Which GPU a device is opened over (native-metal's mm_gpu.h). */
#include "pvr_fake.h"
#include "pvr_kernel.h"

#include "mm_log.h"

#include <string.h>

static struct mm_gpu *
pvr_open_fake(void)
{
	struct pvr_fake *fake = pvr_fake_new();

	if (fake == NULL) {
		mm_set_error(MM_DRIVER ": out of memory");
	}
	return fake != NULL ? &fake->gpu.gpu : NULL;
}

/* NULL is the phone's, which the frontend calls "starbite" on every phone; "fake" is the tests' */
struct mm_gpu *
mm_gpu_open(const char *loader)
{
	struct pvr_service service;

	mm_set_call("device_open");
	if (loader == NULL || strcmp(loader, "starbite") == 0) {
		return pvr_service_open(&service) ? pvr_kernel_open(service) : NULL;
	}
	if (strcmp(loader, "fake") == 0) {
		return pvr_open_fake();
	}
	mm_set_error(MM_DRIVER ": not supported: a GPU called \"%s\"", loader);
	return NULL;
}

void
mm_gpu_close(struct mm_gpu *gpu)
{
	pvr_gpu(gpu)->ops->close(gpu->impl);
}

void
mm_gpu_get_stats(struct mm_gpu *gpu, struct mm_gpu_stats *out)
{
	pvr_gpu(gpu)->ops->stats(gpu->impl, out);
}
