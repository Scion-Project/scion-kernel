/*
 * SPDX-License-Identifier: MIT-0
 * What a process with many open files has open: "SOAK F pid COUNT what", the most first. `what` is the directory of a file, or the
 * kind of anything else (socket, kqueue, pipe).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "soakd.h"

/* XNU's bsd/sys/proc_info.h and libproc.h */
#define PROX_FDTYPE_VNODE       1
#define PROC_PIDFDVNODEPATHINFO 2
struct vnode_fdinfowithpath {
	char file[24];                  /* struct proc_fileinfo */
	char vnode[152];                /* struct vnode_info */
	char path[1024];
};
_Static_assert(sizeof(struct vnode_fdinfowithpath) == 1200, "the kernel's vnode_fdinfowithpath");
int proc_pidfdinfo(int pid, int fd, int flavor, void *buffer, int buffersize);

#define KINDS   256
static struct kind {
	char what[96];
	int count;
} kinds[KINDS];

static int
more(const void *a, const void *b)
{
	return ((const struct kind *)b)->count - ((const struct kind *)a)->count;
}

static void
name_of(int pid, const struct open_file *f, char what[96])
{
	static const char *const others[] = {"?", "a file that is gone", "socket", "shared memory", "semaphore", "kqueue", "pipe", "fsevents", "?",
		                             "network policy", "channel", "nexus"};
	struct vnode_fdinfowithpath v;

	if (f->type == PROX_FDTYPE_VNODE && proc_pidfdinfo(pid, f->fd, PROC_PIDFDVNODEPATHINFO, &v, sizeof(v)) == (int)sizeof(v) && v.path[0] != 0) {
		char *slash;
		size_t length;

		v.path[sizeof(v.path) - 1] = 0;
		slash = strrchr(v.path, '/');
		if (slash != NULL && slash != v.path) {
			*slash = 0;
		}
		length = strlen(v.path);        /* the end of a long path says more than its beginning */
		snprintf(what, 96, "%s", v.path + (length > 90 ? length - 90 : 0));
	} else {
		snprintf(what, 96, "%s", f->type < sizeof(others) / sizeof(others[0]) ? others[f->type] : "?");
	}
}

void
open_files(int pid, const struct open_file *files, int count)
{
	int n = 0;

	for (int i = 0; i < count; i++) {
		char what[96];
		int j = 0;

		name_of(pid, &files[i], what);
		while (j < n && strcmp(kinds[j].what, what) != 0) {
			j++;
		}
		if (j == n && n < KINDS) {
			strlcpy(kinds[n].what, what, sizeof(kinds[n].what));
			kinds[n++].count = 0;
		}
		if (j < n) {
			kinds[j].count++;
		}
	}
	qsort(kinds, (size_t)n, sizeof(kinds[0]), more);
	for (int j = 0; j < n && j < 10; j++) {
		say("SOAK F %d %d %s\n", pid, kinds[j].count, kinds[j].what);
	}
}
