/*
 * hakios.ufs_summary.c: ufs=3's summary: what it says, why it was not taken, the one summary line said into the loader's log and the kernel's.
 */
#include "hakios.ufs_internal.h"

/*
 * ---- ufs=3: this kernel's own UFS driver takes the controller, the loader's service its reference and fallback ----
 *
 * The loader serves the storage as with ufs=2 (it takes ufs=3 for ufs=2, and refuses every request while the page
 * says this kernel's list is in: xnuloader/loader.c, block_poll). Here, before anything else of the run reads:
 *
 *   1. through the loader, the references: every unit's head (protective MBR, GPT header, table) and its backup GPT,
 *      and the first, middle and last block of every partition;
 *   2. own mode on the SoC (ufs_native_soc=, the S9's exynos9810 by default) all the way, as UEFI left the controller
 *      (hakios.ufshc.c): looked at, this kernel's list in, NOP OUT, the units' descriptors and capacities;
 *   3. the self-test: each of the loader's units is the one logical unit whose capacity is the same and whose head
 *      reads the same here, byte for byte; its GPT read here is right (header and table CRCs) and holds every
 *      partition of the loader's table at the same blocks, of the same size; the backup GPT and every partition's
 *      three blocks read the same both ways;
 *   4. the fences, before any window: LBA 0-5 and both GPTs of every unit, every partition on the protected list
 *      (EFS, SEC_EFS, CPEFS, RADIO, CP_DEBUG, PERSISTENT, KEYSTORAGE, PARAM, UP_PARAM, STEADY, BOTA0-2, DTB, DTBO,
 *      BOOT, RECOVERY, NAD_REFER, OMR, HIDDEN and the rest of ufs_never_written, any name with "efs" in it), every
 *      logical unit but USERDATA's (the others hold the boot loaders), and everything of USERDATA's unit outside
 *      USERDATA. hakios.ufshc.c's whitelist refuses any write or SYNCHRONIZE CACHE that touches one, after its own
 *      window check, and says which; query writes, UNMAP, FORMAT UNIT, WRITE BUFFER, security protocols and vendor
 *      commands are not on its list at all;
 *   5. the window: USERDATA, and only with ufs_write=1 (the loader's offer, checked as for ufs=2), never with
 *      ufs_native_ro=1 (which also takes the loader's write path away for the run); otherwise everything is read
 *      only, in the whitelist itself;
 *   6. the switch: reads (and the data volume's writes) through this kernel's driver; the loader is asked nothing.
 *
 * Anything wrong before 6 gives the controller back (UEFI's list, interrupt enable and nexus types, read back) and
 * the run goes on through the loader as with ufs=2. A read that fails after 6 does the same, if the controller can
 * be given back; if it cannot, the storage is off for the run (nothing is asked of UEFI's driver behind a list that
 * is not its own). A write that fails is an error, never retried the other way. Every step is said into the
 * loader's log (loader_log_line), where the run's log is read.
 *
 * The run's outcome is kept in memory (nufs_sum) and said as a summary (hakios_ufs_summary): after the start, when
 * the USB console's host configures the link, on the console's "ufs", every 30 s with fps_log=1 or ufs_native_log=1,
 * when the run is ending (hakios_var_save_on_return: the kernel's log too, whose message buffer loader_return appends
 * last to the loader's log) and once more as the drivers are given back (hakios_ufs_quiesce, any way out, a panic's
 * too: the loader's log only).
 */

void
nufs_say(const char *format, ...)
{
	char line[320];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	if (strlen(line) == sizeof(line) - 1) {
		line[sizeof(line) - 2] = '\n';
	}
	printf("%s", line);
	loader_log_line(line);
}

/* ---- ufs=3's summary (nufs_sum) ---- */

const char *
nufs_pname(uint32_t part)
{
	return ufs_page != NULL && part < ufs_parts ? (const char *)ufs_page->part[part].name : "?";
}

/* a refusal: counted, the first three kept with their reasons */
void
nufs_refused(const char *format, ...)
{
	uint64_t n = os_atomic_inc_orig(&nufs_sum.refused, relaxed);
	va_list list;

	if (n < 3) {
		va_start(list, format);
		vsnprintf(nufs_sum.refusal[n], sizeof(nufs_sum.refusal[0]), format, list);
		va_end(list);
	}
}

/* the controller's whitelist refused a command (hakios.ufshc.c) */
void
hakios_ufs_refused(const char *why)
{
	nufs_refused("the whitelist: %s", why);
}

/* why the run is not on this kernel's own driver: the first reason given is kept */
void
nufs_why(const char *why)
{
	if (nufs_sum.why[0] == 0) {
		strlcpy(nufs_sum.why, why, sizeof(nufs_sum.why));
	}
}

static void
nufs_summary_line(int how, const char *format, ...) __printflike(2, 3);
static void
nufs_summary_line(int how, const char *format, ...)
{
	char line[600];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	if (strlen(line) == sizeof(line) - 1) {
		line[sizeof(line) - 2] = '\n';
	}
	if (how & HAKIOS_UFS_SAY_LOG) {
		loader_log_line(line);
	}
	if (how & HAKIOS_UFS_SAY_PRINTF) {
		printf("%s", line);
	}
}

/*
 * The summary of ufs=3, in two lines and then the first three refusals:
 *   ufs: nufs: summary (WHEN, up S s): step N of 5 (NAME); self-test R; fence test R; mode M
 *   ufs: nufs: summary: reads N native, N through the loader (N MB), N failed; writes N (N MB), N failed; refused N
 *   ufs: nufs: summary: refused #1: WHY
 * M: NATIVE (...), FELL BACK to ufs=2: WHY, NO STORAGE: WHY, not started: WHY, in progress, or ufs=3 not asked.
 * how: HAKIOS_UFS_SAY_LOG (the loader's log, and so the USB console), _PRINTF (the kernel's), _NUFS_ONLY (nothing
 * unless ufs=3 was asked). Takes no lock: from the USB console's poll, a thread, or the end of the run.
 */
void
ufs_summary(const char *when, int how)
{
	static const char *const steps[] = { "not started", "references through the loader", "the controller taken",
		                             "self-test", "the fences", "switched" };
	char mode[320], fence[64];
	uint64_t ns;
	uint32_t step = nufs_sum.step;

	if ((how & HAKIOS_UFS_SAY_NUFS_ONLY) && !ufs_nufs) {
		return;
	}
	if (step >= sizeof(steps) / sizeof(steps[0])) {
		step = 0;
	}
	if (!ufs_nufs) {
		strlcpy(mode, "ufs=3 not asked", sizeof(mode));
	} else if (ufs_nufs_on) {
		snprintf(mode, sizeof(mode), "NATIVE (every read through this kernel's own driver; %s)", ufs_nufs_ro ?
		    "read only, ufs_native_ro=1" : ufs_write_part >= 0 ? "USERDATA's writes too" : "read only");
	} else if (ufs_dead) {
		snprintf(mode, sizeof(mode), "NO STORAGE: %s", nufs_sum.why[0] ? nufs_sum.why : "?");
	} else if (nufs_sum.why[0] != 0) {
		snprintf(mode, sizeof(mode), "%s: %s; reads through the loader", nufs_sum.step == 0 ? "not started" :
		    "FELL BACK to ufs=2", nufs_sum.why);
	} else if (nufs_sum.step == 0) {
		strlcpy(mode, "not started yet: reads through the loader", sizeof(mode));
	} else {
		strlcpy(mode, "in progress", sizeof(mode));
	}
	if (nufs_sum.fences == 0) {
		strlcpy(fence, "not run", sizeof(fence));
	} else {
		snprintf(fence, sizeof(fence), "%s (%u writes judged, none sent)", nufs_sum.fences > 0 ? "passed" : "FAILED",
		    nufs_sum.fences_tried);
	}
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	nufs_summary_line(how, "ufs: nufs: summary (%s, up %llu s): step %u of 5 (%s); self-test %s; soak %s; fence test %s; "
	    "mode %s\n", when, ns / NSEC_PER_SEC, step, steps[step], nufs_sum.selftest == 0 ? "not run" : nufs_sum.selftest > 0 ?
	    "passed" : "FAILED", nufs_sum.soak == 0 ? "not run" : nufs_sum.soak > 0 ? "passed" : "FAILED", fence, mode);
	nufs_summary_line(how, "ufs: nufs: summary: reads %llu native, %llu through the loader (%llu MB), %llu failed; "
	    "writes %llu (%llu MB), %llu failed; refused %llu\n", nufs_sum.reads_native, nufs_sum.reads_loader,
	    nufs_sum.read_bytes >> 20, nufs_sum.read_errors, ufs_writes, ufs_write_bytes >> 20, ufs_write_errors,
	    nufs_sum.refused);
	for (uint32_t i = 0; i < 3 && i < nufs_sum.refused; i++) {
		nufs_summary_line(how, "ufs: nufs: summary: refused #%u: %s\n", i + 1, nufs_sum.refusal[i]);
	}
	if (ufs_nufs_on) {
		char speed[320];

		if (ufshc_speed(speed, sizeof(speed))) {
			nufs_summary_line(how, "%s", speed);
		}
	}
}

/* fps_log=1 or ufs_native_log=1: the summary every 30 s for the run */
void
nufs_summary_thread(__unused void *arg, __unused wait_result_t wr)
{
	for (;;) {
		IOSleep(30 * 1000);
		ufs_summary("every 30 s", HAKIOS_UFS_SAY_LOG | HAKIOS_UFS_SAY_PRINTF);
	}
}
