/* SPDX-License-Identifier: MIT */
/* What the GPU left of a pass, for MM_VERBOSE=1 and mmtest --verbose: the phone's first runs said nothing. */
#include "mali_metal.h"

/* What it left in the job headers of one chain */
static void
mm_report_chain(const struct mm_pass *pass, FILE *f, const char *name, uint64_t first)
{
   struct mm_job_report jobs[64];
   const unsigned n = first ? mm_pass_job_reports(pass, first, jobs, 64) : 0;
   if (!first)
      fprintf(f, MM_DRIVER ":   %s chain: none\n", name);
   for (unsigned j = 0; j < n; j++)
      fprintf(f, MM_DRIVER ":   %s job %u at 0x%llx: type %u index %u, exception status 0x%02x (%s), first incomplete "
              "task %u, fault pointer 0x%llx\n", name, j, (unsigned long long)jobs[j].gpu, jobs[j].type, jobs[j].index,
              jobs[j].exception, mm_exception_name(jobs[j].exception), jobs[j].first_incomplete,
              (unsigned long long)jobs[j].fault);
}

/* N1d: what the headers say before the GPU has them (pan_jc_add_job leaves status 0) */
void
mm_pass_report_queued(const struct mm_pass *pass, FILE *f, uint64_t vtc_jc, uint64_t frag_jc)
{
   mm_report_chain(pass, f, "before the submit: vertex/tiler", vtc_jc);
   mm_report_chain(pass, f, "before the submit: fragment", frag_jc);
}

void
mm_pass_report(const struct mm_pass *pass, FILE *f, uint64_t vtc_jc, uint64_t frag_jc)
{
   struct mm_pass_stats st;
   struct mm_rt_report rt;
   mm_pass_get_stats(pass, &st);
   if (mm_pass_rt_report(pass, 0, &rt))
      fprintf(f, MM_DRIVER ":   fbd 0x%llx: rt0 base 0x%llx, row stride %u, write enable %d, writeback format %u, "
              "internal format %u\n", (unsigned long long)st.fbd, (unsigned long long)rt.base, rt.row_stride,
              rt.write_enable, rt.writeback_format, rt.internal_format);
   mm_report_chain(pass, f, "vertex/tiler", vtc_jc);
   mm_report_chain(pass, f, "fragment", frag_jc);
   mm_pass_dump(pass, f);
}
