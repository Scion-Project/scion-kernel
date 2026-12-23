/* SPDX-License-Identifier: MIT-0 */
#include "pvr_stats.h"

#include <string.h>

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

unsigned
pvr_stats_new(struct mm_gpu_stats *stats, const char *name, bool imported, uint64_t size)
{
	const unsigned kind = imported ? MM_BO_KIND_IMPORT : mm_bo_kind(name);

	stats->live_bos[kind]++;
	stats->live_bytes[kind] += size;
	stats->creates_kind[kind]++;
	*(imported ? &stats->imports : &stats->creates) += 1;
	return kind;
}

void
pvr_stats_gone(struct mm_gpu_stats *stats, unsigned kind, uint64_t size)
{
	stats->live_bos[kind]--;
	stats->live_bytes[kind] -= size;
	stats->closes++;
}
