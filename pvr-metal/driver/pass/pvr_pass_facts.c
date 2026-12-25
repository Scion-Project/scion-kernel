/* SPDX-License-Identifier: MIT-0 */
/* What a pass says of itself, and what the shared layer asks that has no answer on this core. */
#include "pvr_pass_object.h"

#include "mm_log.h"
#include "pvr_submit.h"

#include <inttypes.h>
#include <string.h>

unsigned
mm_pass_uses(const struct mm_pass *pass, const struct mm_range **ranges, bool *all)
{
	*ranges = pass->uses.ranges;
	*all = pass->uses.all;
	return pass->uses.nr;
}

void
mm_pass_draw_stats(const struct mm_pass *pass, struct mm_draw_stats *out)
{
	*out = pass->drawn;
}

void
mm_pass_get_stats(const struct mm_pass *pass, struct mm_pass_stats *out)
{
	*out = (struct mm_pass_stats){ .draws = (uint32_t)pass->drawn.draws, .jobs = pass->ended && pass->work.job.size != 0 ? pass->parts.n + 1 : 0,
		.descriptor_bytes = (uint32_t)pvr_blocks_written(&pass->own), .tile_size = PVR_VDM_TILE,
		.frame_shaders_compiled = pass->device->starts.made };
}

size_t
mm_pass_describe_targets(const struct mm_pass *pass, char *out, size_t size)
{
	size_t n = (size_t)snprintf(out, size, "%ux%u, %" PRIu64 " draws:", pass->width, pass->height, pass->drawn.draws);

	for (unsigned i = 0; i < MM_MAX_COLORS && n < size; i++) {
		const struct pvr_pass_target *t = &pass->target[i];

		if (t->format != 0) {
			n += (size_t)snprintf(out + n, size - n, " %u: %s0x%" PRIx64 " format %u load %u store %u", i, t->memoryless ? "memoryless " : "",
			    t->extent.gpu, t->format, t->load, t->store);
		}
	}
	return n;
}

/* -- a job that did not finish -- */

static void
pvr_pass_line(const struct mm_pass *pass, char *out, size_t size)
{
	const struct pvr_user_job *job = &pass->work.job;
	size_t n = (size_t)snprintf(out, size, "queue %u, place %llu, waited for %" PRIx64 " %" PRIx64 " and %" PRIx64 "; ", job->queue,
	    (unsigned long long)PVR_USER_JOB_PLACE(job->number), job->vertices.job[0], job->vertices.job[1], job->pixels.job[0]);

	if (n >= size) {
		return;
	}
	if (pass->compute) {
		snprintf(out + n, size - n, "%" PRIu64 " dispatches, list 0x%" PRIx64 ", scratch %u", pass->drawn.draws, job->grid.list, job->grid.scratch);
		return;
	}
	n += (size_t)snprintf(out + n, size - n, "root 0x%" PRIx64 ", flags %x, scratch %u %u, ", job->pass.root, job->pass.flags,
	    job->pass.vertex_scratch, job->pass.fragment_scratch);
	if (n < size) {
		mm_pass_describe_targets(pass, out + n, size - n);
	}
}

/* The core leaves nothing in a list that would say which draw it was at: this is what the kernel was given, and its own log
 * has the registers of a job that failed */
void
mm_pass_hang_report(const struct mm_pass *pass, const char *what, uint64_t job, uint64_t none)
{
	char line[512];

	(void)job;
	(void)none;
	pvr_pass_line(pass, line, sizeof(line));
	mm_log(MM_DRIVER ": hang: %s: %s", what, line);
}

void
mm_pass_report_queued(const struct mm_pass *pass, FILE *f, uint64_t job, uint64_t none)
{
	char line[512];

	(void)job;
	(void)none;
	pvr_pass_line(pass, line, sizeof(line));
	fprintf(f, "  %s\n", line);
}

void
mm_pass_report(const struct mm_pass *pass, FILE *f, uint64_t job, uint64_t none)
{
	mm_pass_report_queued(pass, f, job, none);
}

bool
mm_pass_chain_faulted(const struct mm_pass *pass, uint64_t job)
{
	(void)job;
	return pvr_submit_failed(pass->device->gpu, &pass->work);
}

/* -- MM_PASS_CHECKS: the lists as they were at the pass's end -- */

/* They are in memory the CPU reads slowly, and there are no headers to pick out: not checked */
bool
mm_pass_record_jobs(struct mm_pass *pass, uint64_t job, uint64_t none)
{
	(void)pass;
	(void)job;
	(void)none;
	return false;
}

unsigned
mm_pass_check_jobs(const struct mm_pass *pass, char *first, size_t size)
{
	(void)pass;
	(void)first;
	(void)size;
	return 0;
}

/* -- MM_PASS_MERGE: two passes made one -- */

bool
mm_pass_same_targets(const struct mm_pass *pass, const struct mm_pass *next)
{
	if (pass->compute || next->compute || pass->width != next->width || pass->height != next->height) {
		return false;
	}
	for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
		const struct pvr_pass_target *a = &pass->target[i], *b = &next->target[i];

		if (a->format != b->format || a->extent.gpu != b->extent.gpu || a->memoryless != b->memoryless) {
			return false;
		}
	}
	return true;
}

/* how a tile starts and ends is written when a pass begins, so an ended one cannot be opened again */
const char *
mm_pass_why_not_continue(const struct mm_pass *pass, const struct mm_pass *next)
{
	return mm_pass_same_targets(pass, next) ? "state" : "attachments";
}

bool
mm_pass_continue(struct mm_pass *pass, struct mm_pass *next)
{
	mm_set_error(MM_DRIVER ": a pass cannot go on in another one (%s)", mm_pass_why_not_continue(pass, next));
	return false;
}

uint32_t
mm_pass_continued(const struct mm_pass *pass)
{
	(void)pass;
	return 0;
}
