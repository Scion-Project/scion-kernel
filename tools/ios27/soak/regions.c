/*
 * SPDX-License-Identifier: MIT-0
 * What fills a process that is close to its memory limit: "SOAK M pid KB what", the largest first. `what` is the file a region is a
 * copy of, or "tag N", the VM_MEMORY_ number of <mach/vm_statistics.h> the memory was asked for with (1 to 11 are malloc's).
 * Dirty and swapped pages are counted, which is about what the footprint is made of.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "soakd.h"

/* XNU's bsd/sys/proc_info.h */
#define PROC_PIDREGIONPATHINFO  8
struct proc_regionwithpathinfo {
	uint32_t protection, max_protection, inheritance, flags;
	uint64_t offset;
	uint32_t behavior, user_wired, tag, resident, shared_now_private, swapped, dirtied, references, shadow_depth, share_mode,
	    private_resident, shared_resident, object, depth;
	uint64_t address, size;
	struct {
		char stat[136];         /* struct vinfo_stat */
		int32_t type, pad;
		int32_t fsid[2];
	} vnode;
	char path[1024];
};
_Static_assert(sizeof(struct proc_regionwithpathinfo) == 1272, "the kernel's proc_regionwithpathinfo");

#define KINDS   256
static struct kind {
	char what[96];
	uint64_t pages;
} kinds[KINDS];

static int
larger(const void *a, const void *b)
{
	uint64_t x = ((const struct kind *)a)->pages, y = ((const struct kind *)b)->pages;

	return x < y ? 1 : x > y ? -1 : 0;
}

void
regions(int pid, unsigned page_kb)
{
	struct proc_regionwithpathinfo r;
	uint64_t at = 0;
	int n = 0;

	for (int i = 0; i < 20000 && proc_pidinfo(pid, PROC_PIDREGIONPATHINFO, at, &r, sizeof(r)) > 0 && r.address + r.size > at; i++) {
		char what[96];
		int j = 0;

		at = r.address + r.size;
		if (r.dirtied + r.swapped == 0) {
			continue;
		}
		r.path[sizeof(r.path) - 1] = 0;
		if (r.path[0] != 0) {
			size_t length = strlen(r.path);         /* the end of a long path says more than its beginning */
			snprintf(what, sizeof(what), "%s", r.path + (length > 90 ? length - 90 : 0));
		} else {
			snprintf(what, sizeof(what), "tag %u", r.tag);
		}
		while (j < n && strcmp(kinds[j].what, what) != 0) {
			j++;
		}
		if (j == n && n < KINDS) {
			strlcpy(kinds[n].what, what, sizeof(kinds[n].what));
			kinds[n++].pages = 0;
		}
		if (j < n) {
			kinds[j].pages += r.dirtied + r.swapped;
		}
	}
	qsort(kinds, (size_t)n, sizeof(kinds[0]), larger);
	for (int j = 0; j < n && j < 10; j++) {
		say("SOAK M %d %llu %s\n", pid, kinds[j].pages * page_kb, kinds[j].what);
	}
}
