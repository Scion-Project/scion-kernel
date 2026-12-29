#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_tee_test.c: the test and the page in Settings: their steps, and the names under kern.hakios. Part of hakios.exynos_tee.c,
 * whose head describes all of it; what the parts share is in hakios.exynos_tee_priv.h.
 *
 * From jacobjjcc's s9-ios-fingerprint, ported by baxino (NOTICE).
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/OSByteOrder.h>
#include <libkern/crypto/sha2.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <sys/hakios.input.h>
#include <sys/hakios.keystore.h>
#include <sys/param.h>
#include <sys/random.h>
#include <sys/fcntl.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/vnode.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.physmap.h>
#include <sys/hakios.xnu.h>
#include "hakios.exynos_tee_priv.h"
#include "hakios.dev_strict.h"

/* The driver was refused: is the application too? Its version number is another. Opened and closed, nothing asked of it. */
static void
refused_too(unsigned int which)
{
	uint8_t *ta = NULL;
	uint32_t length = 0, session;

	if (tee_fpt.broken) {
		return;
	}
	session = tee_session_open(which, 1, &ta, &length);
	tee_say("tee_probe: %s: %s\n", tee_what(which), session != 0 ? "opened, though the driver was refused" : "not opened either");
	if (session != 0) {
		(void)tee_session_close(session, ta, length);
	}
}

void
tee_fingerprint_reader(void)
{
	uint64_t began = mach_absolute_time();
	uint8_t *driver = NULL, *ta = NULL;
	uint32_t driver_length = 0, ta_length = 0, driver_session, code = 0;
	struct bio_link link = { .who = "FINGERPRINT", .slot = 1, .size = FP_BUFFER };
	bool closed, talks = false;

	tee_fpt_step(FPTEST_S_POWER, FPTEST_NOW);
	if (!tee_fp_finger_load()) {
		tee_say("tee_probe: FINGERPRINT: no memory for a finger\n");
		tee_fpt_step(FPTEST_S_POWER, FPTEST_FAILED);
		return;
	}
	tee_say("tee_probe: FINGERPRINT: %s (its file when it was read last: %d, %u bytes)\n", tee_fp_have() ? "a finger is kept" : "no finger is kept",
	    tee_fp_file_error, tee_fp_file_length);
	if (!tee_fp_power(true)) {
		tee_fpt_step(FPTEST_S_POWER, FPTEST_FAILED);
		return;
	}
	tee_fpt_step(FPTEST_S_POWER, FPTEST_OK);
	tee_fpt_step(FPTEST_S_DRIVER, FPTEST_NOW);
	driver_session = tee_session_open(TA_FP_DRIVER, 0, &driver, &driver_length);
	if (driver_session == 0) {
		tee_fpt_step(FPTEST_S_DRIVER, FPTEST_FAILED);
		tee_say("tee_probe: FINGERPRINT: its secure driver was NOT opened\n");
		refused_too(TA_FP);
		goto off;
	}
	tee_fpt_step(FPTEST_S_DRIVER, FPTEST_OK);
	tee_fpt_step(FPTEST_S_APP, FPTEST_NOW);
	link.session = tee_session_open(TA_FP, 1, &ta, &ta_length);
	if (link.session == 0) {
		tee_fpt_step(FPTEST_S_APP, FPTEST_FAILED);
		tee_say("tee_probe: FINGERPRINT: the driver opened, its application did NOT\n");
		(void)tee_session_close(driver_session, driver, driver_length);
		goto off;
	}
	tee_fpt_step(FPTEST_S_APP, FPTEST_OK);
	tee_say("tee_probe: FINGERPRINT: the driver and the application are open\n");
	tee_fpt_step(FPTEST_S_TALK, FPTEST_NOW);
	if (tee_bio_link_open(&link)) {
		fp_request_type(link.request, FP_READER_ET510);
		if (tee_bio_command(&link, "type check", FP_CMD_TYPE_CHECK, &code)) {
			tee_say("tee_probe: FINGERPRINT: type check: returned %#x, answer %u: %s\n", code, bio_get32(link.answer, 4),
			    code == 0 ? "THE APPLICATION TALKS TO THE READER" : "the application does not accept the reader");
			talks = code == 0;
			tee_fpt.code = code;
			tee_fpt_step(FPTEST_S_TALK, talks ? FPTEST_OK : FPTEST_FAILED);
			/* (asked to prepare even when it did not accept the reader: the log then has its reason. The touch is not tried) */
			tee_fpt_step(FPTEST_S_PREPARE, FPTEST_NOW);
			if (!tee_fp_prepare(&link)) {
				if (!tee_fpt_stop) {
					tee_fpt_step(FPTEST_S_PREPARE, FPTEST_FAILED);
				}
			} else {
				tee_fpt_step(FPTEST_S_PREPARE, FPTEST_OK);
				if (talks && tee_unlock.busy) {
					tee_fp_unlock(&link, began);
				} else if (talks && tee_fpt.test == FPTEST_MATCH) {
					tee_fp_match(&link);
				} else if (talks) {
					tee_fp_touch(&link);
				}
			}
		}
	}
	if (!talks) {
		tee_fpt_step(FPTEST_S_TALK, FPTEST_FAILED);
	}
	closed = tee_session_close(link.session, ta, ta_length);
	tee_bio_link_free(&link, closed);
	(void)tee_session_close(driver_session, driver, driver_length);
off:
	(void)tee_fp_power(false);
}

/*
 * All of it with one press ("Start test"): each stage only after the one before it went well, each with a line in the log, and at the end
 * how far it came. With any other test stage() only hands back what it is told.
 */
#define FINGER_STAGES   5u

static struct {
	bool on, failed;
	uint32_t done, of;
} stages;

static void
stages_begin(uint32_t test)
{
	stages.on = test == FPTEST_READER;
	stages.failed = false;
	stages.done = 0;
	stages.of = FINGER_STAGES;
}

static bool
stage(bool ok, const char *name, const char *wrong)
{
	int length = 0;

	if (!stages.on) {
		return ok;
	}
	if (stages.failed || tee_fpt_stop) {
		return false;
	}
	if (ok) {
		stages.done++;
		tee_say("tee_probe: STAGE %u OF %u PASSED: %s\n", stages.done, stages.of, name);
		return true;
	}
	stages.failed = true;
	wrong = wrong != NULL ? wrong : "it was stopped";
	while (length < 120 && wrong[length] != 0 && wrong[length] != '\n') {
		length++;
	}
	tee_say("tee_probe: STAGE %u OF %u FAILED: %s. Why: %.*s\n", stages.done + 1, stages.of, name, length, wrong);
	return false;
}

/* the fingerprint's stages, told from what its test left behind */
bool
tee_stages_fingerprint(void)
{
	return stage(tee_fpt.result[FPTEST_S_TALK] == FPTEST_OK, "Samsung's fingerprint software talks to the reader", "the lines above say") &&
	    stage(tee_fpt.result[FPTEST_S_QUIET] == FPTEST_OK, "the reader is set up and quiet", "a finger was on it, or the lines above say") &&
	    stage(tee_fp_have(), "a finger is saved", "it was not touched often enough, or the lines above say") &&
	    stage(tee_finger.result == FINGER_R_KNOWN, "the saved finger is recognised", "no touch was the saved finger's") &&
	    stage(tee_fp_refused != 0, "another finger is refused", "no other finger was tried: touch it with a different one too");
}

/* The lock screen's time with the reader is no test. */
void
tee_stages_off(void)
{
	stages.on = false;
}

void
tee_stages_end(void)
{
	if (!stages.on) {
		return;
	}
	tee_say("tee_probe: ALL STAGES: %s: %u of %u passed\n", tee_fpt_stop ? "STOPPED BY YOU" : stages.done == stages.of ? "ALL PASSED" : "NOT FINISHED",
	    stages.done, stages.of);
	stages.on = false;
}

/* The application's record before a test. The caller has tee_busy. */
void
tee_fpt_begin(uint32_t test)
{
	tee_fpt_stop = 0;
	tee_fpt.stopped = tee_fpt.touches = tee_fpt.touching = tee_fpt.code = 0;
	bzero(tee_fpt.result, sizeof(tee_fpt.result));
	bzero(tee_fpt.text, sizeof(tee_fpt.text));
	tee_fpt.test = test;
	tee_fpt.runs++;
	tee_finger.job = test;
	tee_finger.runs = tee_fpt.runs;
	tee_finger.phase = FINGER_P_OFF;
	tee_finger.percent = tee_finger.judged = tee_finger.last_touch = tee_finger.result = 0;
	tee_fpt_log_end = 0;
	tee_calls_logged = 0;
	tee_fpt_step(FPTEST_S_OS, FPTEST_NOW);
	__atomic_store_n(&tee_fpt.state, FPTEST_RUNNING, __ATOMIC_RELEASE);
}

void
tee_fpt_end(void)
{
	if (tee_fpt.result[FPTEST_S_OS] == FPTEST_NOW) {
		tee_fpt_step(FPTEST_S_OS, FPTEST_FAILED);
	}
	tee_fpt.stopped = tee_fpt_stop;
	tee_finger.phase = FINGER_P_NONE;
	if (tee_fpt.broken) {
		tee_finger.result = FINGER_R_BROKEN;
	} else if (tee_finger.result != FINGER_R_SAVED && tee_finger.result != FINGER_R_KNOWN) {
		if (tee_fpt_stop) {
			tee_finger.result = FINGER_R_STOPPED;
		} else if (tee_finger.result == FINGER_R_NONE) {
			tee_finger.result = FINGER_R_FAILED;
		}
	}
	__atomic_store_n(&tee_fpt.state, FPTEST_ENDED, __ATOMIC_RELEASE);
}

static void
fpt_thread(void *arg, __unused wait_result_t wr)
{
	uint32_t test = (uint32_t)(uintptr_t)arg;

	tee_say("tee_probe: asked by an application: %s\n", test == FPTEST_SAVE ? "a finger saved" :
	    test == FPTEST_KNOW || test == FPTEST_MATCH ? "is it the saved finger" : "the fingerprint reader");
	tee_run(6, FPT_WAIT_S, 0);
	tee_unlock_tell();
	tee_fpt_end();
	tee_say("tee_probe: the application's test is over%s\n", tee_fpt.broken ? ": no other before a restart" : "");
	__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
}

/* The names of hakios.fptest.h, and who may write: the Fingerprint application and Settings. */
static const char *const fpt_programs[] = { "/Applications/HakiosFingerprint.app/HakiosFingerprint",
	                                    "/Applications/Preferences.app/Preferences", NULL };
/* and for FPTEST_MATCH, and to end it */
static const char *const match_programs[] = { "/System/Library/Frameworks/LocalAuthentication.framework/Support/coreauthd", NULL };

static int
fpt_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int value = __atomic_load_n(&tee_fpt.state, __ATOMIC_ACQUIRE) == FPTEST_RUNNING ? (int)tee_fpt.test : 0, error;
	uint32_t free = 0;
	thread_t thread;

	error = sysctl_io_number(req, value, sizeof(value), &value, NULL);
	if (error != 0 || req->newptr == 0) {
		return error;
	}
	if ((error = hakios_dev_open_check("kern.hakios.fptest", value == FPTEST_MATCH ||
	    (value == FPTEST_STOP && tee_fpt.test == FPTEST_MATCH) ? match_programs : fpt_programs)) != 0) {
		return error;
	}
	if (value == FPTEST_STOP) {
		tee_fpt_stop = 1;
		return 0;
	}
	if (value != FPTEST_READER && value != FPTEST_SAVE && value != FPTEST_KNOW && value != FPTEST_FORGET && value != FPTEST_MATCH) {
		return EINVAL;
	}
	/* the lock screen's time with the reader may not be over yet: it is ended */
	for (int i = 0; !__atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED); i++, free = 0) {
		if (!__atomic_load_n(&tee_unlock.busy, __ATOMIC_ACQUIRE) || i >= 400) {
			return EBUSY;
		}
		tee_fpt_stop = 1;
		IOSleep(10);
	}
	if (!tee_fp_finger_load()) {
		error = ENOMEM;
	} else if (value == FPTEST_FORGET) {
		error = tee_fp_finger_keep(0);
	} else if (value == FPTEST_SAVE && tee_fp_have()) {
		error = EEXIST;
	} else if ((value == FPTEST_KNOW || value == FPTEST_MATCH) && !tee_fp_have()) {
		error = ENOENT;
	} else if (value == FPTEST_MATCH && hakios_keystore_finger_may() != FINGER_M_NOT_LOCKED) {
		error = EPERM;
	}
	if (error != 0 || value == FPTEST_FORGET) {
		__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
		return error;
	}
	if (tee_fpt.broken) {
		__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
		return EPIPE;
	}
	tee_fpt_begin((uint32_t)value);
	stages_begin((uint32_t)value);
	if (kernel_thread_start(fpt_thread, (void *)(uintptr_t)value, &thread) != KERN_SUCCESS) {
		stages.on = false;
		tee_fpt_end();
		__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
		return EAGAIN;
	}
	thread_deallocate(thread);
	return 0;
}

static uint32_t
fpt_ms_left(void)
{
	uint64_t ends = __atomic_load_n(&tee_fpt_touch_ends, __ATOMIC_ACQUIRE), time = mach_absolute_time(), ns = 0;

	if (ends > time) {
		absolutetime_to_nanoseconds(ends - time, &ns);
	}
	return (uint32_t)(ns / NSEC_PER_MSEC);
}

static int
fpt_sysctl_status(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	struct hakios_fptest_status now = tee_fpt;

	now.touch_ms_left = fpt_ms_left();
	return SYSCTL_OUT(req, &now, sizeof(now));
}

static int
fpt_sysctl_finger(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	uint32_t state = __atomic_load_n(&tee_fpt.state, __ATOMIC_ACQUIRE);         /* before the rest: ended means the result is there */
	struct hakios_finger_status now = tee_finger;
	uint32_t free = 0;

	/* nothing ran yet: is one saved since an earlier start? */
	if (!tee_fp_sure && __atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
		(void)tee_fp_finger_load();
		__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
	}
	now.state = state;
	now.ms_left = fpt_ms_left();
	now.saved = tee_fp_have();
	return SYSCTL_OUT(req, &now, sizeof(now));
}

static int
fpt_sysctl_log(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	uint32_t end = __atomic_load_n(&tee_fpt_log_end, __ATOMIC_ACQUIRE), at = end % FPTEST_LOG;
	int error = 0;

	if (end > FPTEST_LOG) {
		error = SYSCTL_OUT(req, tee_fpt_log + at, FPTEST_LOG - at);
	}
	return error != 0 ? error : SYSCTL_OUT(req, tee_fpt_log, at);
}

SYSCTL_DECL(_kern_hakios);
SYSCTL_PROC(_kern_hakios, OID_AUTO, fptest, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN, NULL, 0,
    fpt_sysctl, "I", "the Galaxy S9's fingerprint test: 1 the reader, 3 to 5 a saved finger, 7 a finger for Touch ID's window, 0 stop (hakios.fptest.h)");

SYSCTL_PROC(_kern_hakios, OID_AUTO, finger_status, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0,
    fpt_sysctl_finger, "S,hakios_finger_status", "how far saving or recognising a finger is");

SYSCTL_PROC(_kern_hakios, OID_AUTO, fptest_status, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0,
    fpt_sysctl_status, "S,hakios_fptest_status", "how far the fingerprint test is");

SYSCTL_PROC(_kern_hakios, OID_AUTO, fptest_log, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0,
    fpt_sysctl_log, "A", "what the fingerprint test said");
