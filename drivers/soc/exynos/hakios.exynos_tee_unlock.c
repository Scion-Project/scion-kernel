#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_tee_unlock.c: the lock screen: the saved finger unlocks (docs/fingerprint-unlock.md). Part of hakios.exynos_tee.c,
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
#include "hakios.dark.h"

extern int thread_block(void *continuation);
extern int assert_wait_timeout(void *event, int interruptible, uint32_t interval, uint32_t scale_factor);
extern int clear_wait(thread_t thread, int wait_result);
extern int thread_wakeup_prim(void *event, boolean_t one_thread, int result);

#define UNLOCK_DARK_S           20u             /* the reader stays prepared this long after the screen went dark */
#define UNLOCK_FAILURES         3u              /* in a row: then not before the next wake or lock */

static void
unlock_wake(uint32_t *event)
{
	(void)thread_wakeup_prim(event, FALSE, THREAD_AWAKENED);
}

/* The thread looks again now: a lock or an unlock, the switch, the panel's wake. */
static void
unlock_kick(void)
{
	__atomic_store_n(&tee_unlock.kicked, 1, __ATOMIC_RELEASE);
	unlock_wake(&tee_unlock.kicked);
}

/* The panel's driver, before its sleep-out: the reader takes about as long as the panel. */
void
hakios_exynos_finger_lit(void)
{
	__atomic_store_n(&tee_unlock.lit_at, mach_absolute_time(), __ATOMIC_RELEASE);
	if (tee_unlock.started) {
		unlock_kick();
	}
}

static void
unlock_wait(uint32_t ms)
{
	(void)assert_wait_timeout(&tee_unlock.kicked, THREAD_UNINT, ms, NSEC_PER_MSEC);
	if (__atomic_exchange_n(&tee_unlock.kicked, 0, __ATOMIC_ACQUIRE) != 0) {
		(void)clear_wait(current_thread(), THREAD_AWAKENED);    /* (asked for before this wait began) */
		return;
	}
	(void)thread_block(NULL);
	__atomic_store_n(&tee_unlock.kicked, 0, __ATOMIC_RELEASE);
}

static bool
unlock_lit(void)
{
	uint64_t at = __atomic_load_n(&tee_unlock.lit_at, __ATOMIC_ACQUIRE);

	return !hakios_panel_asleep() || (at != 0 && tee_ms_since(at) < 1000);
}

/* For SpringBoard, which waits for it (unlock_sysctl_event()). */
static void
unlock_event(enum finger_event event)
{
	tee_unlock.now.last = event;
	tee_unlock.now.dark = hakios_panel_asleep() ? 1u : 0u;
	__atomic_store_n(&tee_unlock.now.events, tee_unlock.now.events + 1, __ATOMIC_RELEASE);
	unlock_wake(&tee_unlock.now.events);
}

/*
 * A finger on the reader, screen on or off: this phone is opened by the saved finger alone, so a dark one in a pocket stays closed all the
 * same - a hand reaching in carries no saved finger, and a reader that keeps failing goes quiet until the screen lights again. False: over,
 * as the phone was unlocked in another way, a finger may not do it any more, or someone else wants the reader. In the dark this gives up
 * after a while and the thread at once starts a fresh look, so no one is held off the reader for long.
 */
static bool
unlock_wait_touch(void)
{
	uint64_t dark_since = 0;
	bool touched = false;

	tee_unlock.rests = true;
	while (!touched && !tee_fpt_stop && hakios_keystore_finger_may() == FINGER_M_YES) {
		if (unlock_lit()) {
			dark_since = 0;
		} else {
			dark_since = dark_since != 0 ? dark_since : mach_absolute_time();
		}
		touched = tee_fp_interrupt(200);
		if (!touched && !unlock_lit() && tee_ms_since(dark_since) > UNLOCK_DARK_S * 1000) {
			break;      /* this look saw nothing for a while in the dark: over, the thread at once starts a new one */
		}
	}
	tee_unlock.rests = false;
	return touched;
}

/* The reader is prepared: every finger is looked at until the saved one comes, or it is over. As fp_know(), without its count. */
void
tee_fp_unlock(struct bio_link *link, uint64_t began)
{
	uint32_t code = 0, final, who, lost = 0;
	uint64_t touched;
	enum fp_doing now;

	if (!tee_fp_look(link, FP_TO_KNOW)) {
		tee_unlock.wrong = true;
		return;
	}
	tee_unlock.ready_ms = tee_ms_since(began);
	tee_unlock.now.ready = 1;
	while (unlock_wait_touch()) {
		touched = mach_absolute_time();
		now = tee_fp_do(link, FP_TO_KNOW, &code);
		if (now == FP_JUDGED) {
			who = code == 0 ? bio_get32(link->answer, FP_WHO) : 0;
			tee_unlock.answer_ms = tee_ms_since(touched);
			tee_unlock.in_a_row = 0;
			if (who != 0 && hakios_keystore_finger_unlock()) {
				tee_unlock.now.opened++;
				tee_unlock.now.misses = 0;
				unlock_event(FINGER_E_OPENED);
			} else if (who == 0 && (code == 0 || code == FP_RET_NO_MATCH)) {
				tee_unlock.now.missed++;
				tee_unlock.now.misses = hakios_keystore_finger_miss();
				unlock_event(FINGER_E_OTHER);
			} else {
				tee_unlock.unclear++;       /* not a good picture: nothing is counted and nothing said, as on an iPhone */
			}
			if (code == 0) {
				(void)tee_fp_loop(link, "identify final", FP_CMD_IDENTIFY_FINAL, &final);
			}
			if (hakios_keystore_finger_may() != FINGER_M_YES) {
				break;
			}
		}
		for (int i = 0; i < 20 && !tee_fpt_stop && (i < 2 || !tee_fp_line()); i++) {
			IOSleep(50);
		}
		if (now == FP_LOOKS) {
			continue;
		}
		lost = now == FP_NEITHER ? lost + 1 : 0;
		if (link->lost || lost >= FP_KNOW_TRIES || !tee_fp_look_no_more(link) || !tee_fp_look(link, FP_TO_KNOW)) {
			tee_unlock.wrong = !tee_fpt_stop;
			break;
		}
	}
	tee_unlock.now.ready = 0;
	(void)tee_fp_look_no_more(link);
}

/* What it did since the start, at the end of a test. */
void
tee_unlock_tell(void)
{
	char line[128];
	uint32_t at = 0, n;

	if (!tee_unlock.started) {
		tee_say("tee_probe: LOCK SCREEN: the finger is not used there (switched off, or never asked for)\n");
		return;
	}
	tee_say("tee_probe: LOCK SCREEN: %s, state %u; ready %u times (%u failed), the last after %u ms; opened %u times, another finger %u, "
	    "unclear %u; the last answer after %u ms\n", tee_unlock.now.on ? "on" : "off", hakios_keystore_finger_may(), tee_unlock.times, tee_unlock.failed,
	    tee_unlock.ready_ms, tee_unlock.now.opened, tee_unlock.now.missed, tee_unlock.unclear, tee_unlock.answer_ms);
	if (!tee_unlock.wrong) {
		return;
	}
	tee_say("tee_probe: LOCK SCREEN: the last time it failed, the end of it:\n");
	while (at < tee_unlock.length) {
		for (n = 0; at < tee_unlock.length && n + 1 < sizeof(line) && tee_unlock.log[at] != '\n'; at++) {
			line[n++] = tee_unlock.log[at];
		}
		at += at < tee_unlock.length && tee_unlock.log[at] == '\n';
		line[n] = 0;
		tee_say("tee_probe:   | %s\n", line);
	}
}

/* One time at the lock screen, with tee_busy: the reader on, until it is over. The last test's record, which an application may show, stays. */
static void
unlock_once(void)
{
	static struct hakios_fptest_status test;
	static struct hakios_finger_status page;
	uint32_t broken;

	test = tee_fpt;
	page = tee_finger;
	tee_unlock.wrong = false;
	tee_unlock.length = 0;
	tee_fpt_stop = 0;
	tee_fpt.test = 0;
	tee_fpt.code = 0;
	tee_calls_logged = TEE_LOG_CALLS;
	tee_stages_off();
	bzero(tee_fpt.result, sizeof(tee_fpt.result));
	tee_unlock.times++;
	__atomic_store_n(&tee_unlock.busy, true, __ATOMIC_RELEASE);
	tee_run(9, 2, 0);
	__atomic_store_n(&tee_unlock.busy, false, __ATOMIC_RELEASE);
	broken = tee_fpt.broken;
	if (!tee_fpt_stop && (broken || tee_fpt.result[FPTEST_S_PREPARE] != FPTEST_OK)) {
		tee_unlock.wrong = true;
	}
	tee_fpt = test;
	tee_fpt.broken = broken;
	tee_finger = page;
	if (tee_unlock.wrong) {
		tee_unlock.failed++;
		tee_unlock.in_a_row++;
		__atomic_store_n(&tee_unlock.broke_at, mach_absolute_time(), __ATOMIC_RELEASE);
		tee_unlock_tell();      /* so the diagnosis is seen on a boot without tee_probe too */
	}
}

#define UNLOCK_LOOKS    60u             /* times, 2 s apart, for the file of the saved finger */
static uint32_t unlock_looks;

/* enum finger_may, in words, for the thread's log. */
static const char *const finger_may_names[] = {
	"yes: looking",
	"no: the phone is not locked",
	"no: unlocking is off",
	"no: no finger is saved",
	"no: there is no passcode here",
	"no: the passcode first since the start or the switch",
	"no: the finger was saved since the passcode last",
	"no: too many other fingers",
	"no: too long since the passcode",
	"no: a passcode is being tried"
};

static const char *
finger_may_name(int may)
{
	return (unsigned)may < sizeof(finger_may_names) / sizeof(finger_may_names[0]) ? finger_may_names[may] : "an unknown reason";
}

static void
unlock_thread(__unused void *arg, __unused wait_result_t wr)
{
	for (;;) {
		uint32_t free = 0, wait = 600 * 1000;   /* so long at the most: then what a finger may no longer open is wiped */
		uint64_t lit_at = __atomic_load_n(&tee_unlock.lit_at, __ATOMIC_ACQUIRE);
		int may;

		if (!tee_unlock.loaded) {
			if (__atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
				tee_unlock.loaded = tee_fp_finger_load();
				__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
			}
			if (!tee_unlock.loaded) {
				unlock_wait(1000);
				continue;
			}
			hakios_keystore_finger_set(tee_unlock.now.on, tee_fp_have(), false);
		} else if (!tee_fp_sure && unlock_looks < UNLOCK_LOOKS &&
		    __atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
			/* the file may not be there yet so soon after the start */
			unlock_looks++;
			(void)tee_fp_finger_load();
			__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
			free = 0;
		}
		may = hakios_keystore_finger_may();
		tee_unlock.now.may = (uint32_t)may;
		{
			static int told = -1;   /* -1 so the first reading is told too: what this boot can do with the finger */
			int now = may != FINGER_M_YES ? may : tee_fpt.broken ? 100 : tee_unlock.in_a_row >= UNLOCK_FAILURES ? 101 : 102;

			if (now != told) {
				tee_say("hakios: finger: thread sees %s\n", now == 100 ? "the secure OS is broken: nothing will be asked" :
				    now == 101 ? "too many failed sessions: waiting for a light or two dark minutes" :
				    now == 102 ? "the finger may open: looking" : finger_may_name(now));
				told = now;
			}
		}
		if (may == FINGER_M_BUSY) {
			wait = 100;
		} else if (may == FINGER_M_YES && !tee_fpt.broken && tee_unlock.in_a_row < UNLOCK_FAILURES) {
			/* the screen off as well: the saved finger opens a dark phone, and SpringBoard lights it when it hears */
			if (__atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
				unlock_once();
				__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
			}
			wait = 500;             /* and whoever waits for the reader (fpt_sysctl()) has it first */
		}
		if (tee_unlock.in_a_row >= UNLOCK_FAILURES) {
			wait = 60 * 1000;
		}
		if (!tee_fp_sure && unlock_looks < UNLOCK_LOOKS) {
			wait = MIN(wait, 2000);
		}
		unlock_wait(wait);
		if (tee_unlock.in_a_row >= UNLOCK_FAILURES &&
		    (lit_at != __atomic_load_n(&tee_unlock.lit_at, __ATOMIC_ACQUIRE) || tee_ms_since(tee_unlock.broke_at) > 120 * 1000)) {
			tee_unlock.in_a_row = UNLOCK_FAILURES - 1;  /* the screen was lit again, or two dark minutes went by: once more */
		}
	}
}

/* SpringBoard's, for the switch and for what happens at the lock screen. It unlocks nothing: that is done in here, before it hears of it. */
static const char *const unlock_programs[] = { "/System/Library/CoreServices/SpringBoard.app/SpringBoard", NULL };

static int
unlock_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int value = (int)tee_unlock.now.on, error;
	uint32_t started = 0;
	thread_t thread;
	static uint32_t start;

	error = sysctl_io_number(req, value, sizeof(value), &value, NULL);
	if (error != 0 || req->newptr == 0) {
		return error;
	}
	if ((error = hakios_dev_open_check("kern.hakios.finger_unlock", unlock_programs)) != 0) {
		return error;
	}
	if (value != 0 && value != 1) {
		return EINVAL;
	}
	tee_unlock.now.on = (uint32_t)value;
	if (value != 0 && __atomic_compare_exchange_n(&start, &started, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
		if (kernel_thread_start(unlock_thread, NULL, &thread) != KERN_SUCCESS) {
			start = 0;
			tee_unlock.now.on = 0;
			return EAGAIN;
		}
		thread_deallocate(thread);
		tee_unlock.started = true;
		hakios_keystore_finger_watch(unlock_kick);
	}
	if (tee_unlock.loaded) {
		hakios_keystore_finger_set(value != 0, tee_fp_have(), false);
	}
	unlock_kick();
	return 0;
}

/* struct hakios_finger_unlock. Given the number of the last event seen, it answers when there is a newer one, or after half a minute. */
static int
unlock_sysctl_event(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	struct hakios_finger_unlock now;
	uint32_t seen = 0;
	int error;

	if (req->newptr != 0) {
		if ((error = hakios_dev_open_check("kern.hakios.finger_event", unlock_programs)) != 0 ||
		    (error = SYSCTL_IN(req, &seen, sizeof(seen))) != 0) {
			return error;
		}
		(void)assert_wait_timeout(&tee_unlock.now.events, THREAD_ABORTSAFE, 30, NSEC_PER_SEC);
		if (__atomic_load_n(&tee_unlock.now.events, __ATOMIC_ACQUIRE) != seen) {
			(void)clear_wait(current_thread(), THREAD_AWAKENED);
		} else if (thread_block(NULL) == THREAD_INTERRUPTED) {
			return EINTR;
		}
	}
	tee_unlock.now.may = (uint32_t)hakios_keystore_finger_may();
	now = tee_unlock.now;
	return SYSCTL_OUT(req, &now, sizeof(now));
}

/* What the lock screen's thread said while it worked: tee_say() keeps it here instead of the console, while unlock.busy. */
static int
unlock_sysctl_log(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char line[UNLOCK_LOG + 1];
	uint32_t length = tee_unlock.length;

	if (length > UNLOCK_LOG) {
		length = UNLOCK_LOG;
	}
	memcpy(line, tee_unlock.log, length);
	line[length] = '\0';
	return SYSCTL_OUT(req, line, length + 1);
}

SYSCTL_DECL(_kern_hakios);
SYSCTL_PROC(_kern_hakios, OID_AUTO, finger_unlock, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN, NULL, 0,
    unlock_sysctl, "I", "1: the saved finger unlocks at the lock screen (SpringBoard writes it: docs/fingerprint-unlock.md)");

SYSCTL_PROC(_kern_hakios, OID_AUTO, finger_event, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN, NULL, 0,
    unlock_sysctl_event, "S,hakios_finger_unlock", "what the finger did at the lock screen");

SYSCTL_PROC(_kern_hakios, OID_AUTO, finger_log, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN, NULL, 0,
    unlock_sysctl_log, "A", "what the lock screen's fingerprint thread said while it looked");
