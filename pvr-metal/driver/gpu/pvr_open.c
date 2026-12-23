/* SPDX-License-Identifier: MIT-0 */
/* Which GPU a device is opened over (native-metal's mm_gpu.h), and the names memory is counted by. */
#include "pvr_fake.h"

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

/* "fake" is the tests'. The kernel's service (hakios.pvr_user.h) has no program that calls it yet */
struct mm_gpu *
mm_gpu_open(const char *loader)
{
	mm_set_call("device_open");
	if (loader != NULL && strcmp(loader, "fake") == 0) {
		return pvr_open_fake();
	}
	mm_set_error(MM_DRIVER ": not supported: the phone's own GPU");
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

const char *const mm_bo_kind_names[MM_BO_KINDS] = { "pass", "state", "code", "texture", "buffer", "heap", "import", "other" };

unsigned
mm_bo_kind(const char *name)
{
	static const struct { const char *begins; unsigned kind; } kinds[] = {
		{ "pvr-pass", MM_BO_KIND_PASS }, { "mm-pass", MM_BO_KIND_PASS }, { "pvr-states", MM_BO_KIND_STATE },
		{ "pvr-pipelines", MM_BO_KIND_CODE }, { "mmd-texture", MM_BO_KIND_TEXTURE }, { "mmd-buffer", MM_BO_KIND_BUFFER },
	};

	for (unsigned i = 0; name != NULL && i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		if (strncmp(name, kinds[i].begins, strlen(kinds[i].begins)) == 0) {
			return kinds[i].kind;
		}
	}
	return MM_BO_KIND_OTHER;
}
