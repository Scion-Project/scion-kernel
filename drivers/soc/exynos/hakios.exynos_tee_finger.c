#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_tee_finger.c: a finger saved, kept, and recognised. Part of hakios.exynos_tee.c,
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

static uint64_t table_gate[PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));

static const char fp_user[] = "User_0";                 /* as Android's for its first user */
static const char fp_path[] = "/data/vendor/biometrics/fp/User_0";      /* a name only: nothing is there */

/*
 * The finger enrolled, sealed by the application: only the secure OS of this phone can open it. Its file is this structure as far as
 * the template goes. A length of 0: none. The memory is taken once.
 */
#define FP_FINGER_MAGIC         0x47463953u     /* "S9FG" */
struct fp_finger {
	uint32_t magic, length, id_length, zero;
	uint8_t id[FP_IDENTIFY_ID_MAX];
	uint8_t template[FP_TEMPLATE_MAX];
};
static struct fp_finger *fp_saved;
bool tee_fp_sure;                            /* the file was read, or written: what fp_saved has is so */
int tee_fp_file_error;                       /* of the last time it was read, and its length then */
uint32_t tee_fp_file_length;

bool
tee_fp_have(void)
{
	return fp_saved != NULL && fp_saved->length != 0;
}

/* Whether what was read, `length` bytes, is a finger. */
static bool
fp_finger_whole(uint32_t length)
{
	return length > offsetof(struct fp_finger, template) && fp_saved->magic == FP_FINGER_MAGIC &&
	       fp_saved->id_length <= sizeof(fp_saved->id) && fp_saved->length == length - offsetof(struct fp_finger, template) &&
	       fp_sealed(fp_saved->template, fp_saved->length, sizeof(fp_saved->template)) != 0;
}

/*
 * From the file. A file that could not be read, or is not there yet, says nothing for the rest of the boot: it is asked for again the next
 * time (fp_sure). The caller has tee_busy. False: no memory for a finger.
 */
bool
tee_fp_finger_load(void)
{
	uint32_t length = 0;

	if (fp_saved == NULL) {
		fp_saved = IOMallocAligned(sizeof(*fp_saved), PTE_LEN);
		if (fp_saved == NULL) {
			return false;
		}
		bzero(fp_saved, sizeof(*fp_saved));
	}
	if (tee_fp_sure) {
		return true;
	}
	tee_fp_file_error = tee_blob_file(FP_FINGER_FILE, UIO_READ, (uint8_t *)fp_saved, sizeof(*fp_saved), &length);
	tee_fp_file_length = length;
	tee_fp_sure = tee_fp_file_error == 0 && length >= offsetof(struct fp_finger, template) && fp_saved->magic == FP_FINGER_MAGIC &&
	    (fp_saved->length == 0 || fp_finger_whole(length));
	if (!tee_fp_sure) {
		bzero(fp_saved, sizeof(*fp_saved));
	} else if (tee_unlock.loaded) {
		hakios_keystore_finger_set(tee_unlock.now.on, tee_fp_have(), false);    /* unlock_thread() had looked too early */
	}
	return true;
}

/* `length`: 0 forgets the finger, in the file too. The template and the id are in fp_saved already. Returns the file's error. */
int
tee_fp_finger_keep(uint32_t length)
{
	uint32_t bytes = offsetof(struct fp_finger, template) + length;

	if (length == 0) {
		bzero(fp_saved, sizeof(*fp_saved));
	}
	fp_saved->magic = FP_FINGER_MAGIC;
	fp_saved->length = length;
	tee_fp_sure = true;
	/* a new finger unlocks nothing until the passcode was entered: MiniAppleKeyStore.cpp, fingerSaved() */
	hakios_keystore_finger_set(tee_unlock.now.on, length != 0, true);
	return tee_blob_file(FP_FINGER_FILE, UIO_WRITE, (uint8_t *)fp_saved, sizeof(*fp_saved), &bytes);
}

enum fp_doing
tee_fp_loop(struct bio_link *link, const char *name, uint32_t command, uint32_t *code)
{
	bool final = command == FP_CMD_ENROL_FINAL || command == FP_CMD_IDENTIFY_FINAL;
	uint32_t timeout_at = final ? FP_FINAL_TIMEOUT : FP_TIMEOUT, last = ~0u, same = 0;
	uint64_t span, deadline;
	bool interrupt = false;

	nanoseconds_to_absolutetime((uint64_t)(final ? FP_LIFT_S : FP_DO_S) * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (unsigned int round = 1; round <= FP_ROUNDS && mach_absolute_time() < deadline && !tee_fpt_stop; round++) {
		uint32_t next, timeout;

		fp_request(link->request, FP_IDENTIFY_DO_BYTES, command, 1);
		if (!tee_bio_command(link, name, command, code)) {
			return FP_NEITHER;
		}
		next = bio_get32(link->answer, 0);
		timeout = bio_get32(link->answer, timeout_at);
		same = *code == 0 && next == last ? same + 1 : 0;
		last = next;
		if (same == 0) {
			tee_say("tee_probe: FINGERPRINT: %s %u: returned %#x, opcode %#x, timeout %d ms\n", name, round, *code, next, (int)timeout);
		}
		if (*code != 0 || next == 0) {
			return FP_JUDGED;
		}
		if (!final && fp_waits_for_finger(next, timeout)) {
			return FP_LOOKS;
		}
		if (command == FP_CMD_IDENTIFY_DO && next == 6 && same >= FP_SAME_ROUNDS) {
			tee_say("tee_probe: FINGERPRINT: %s: opcode 6 for %u rounds: it is not at this touch\n", name, same + 1);
			return FP_NEITHER;
		}
		if (!tee_fp_do_step(name, next, final ? MIN(timeout, FP_LIFT_ASK_MS) : timeout, &interrupt)) {
			return FP_NEITHER;
		}
	}
	tee_say("tee_probe: FINGERPRINT: %s came to no end\n", name);
	return FP_NEITHER;
}

enum fp_doing
tee_fp_do(struct bio_link *link, enum fp_aim aim, uint32_t *code)
{
	return aim == FP_TO_SAVE ? tee_fp_loop(link, "enrol do", FP_CMD_ENROL_DO, code) : tee_fp_loop(link, "identify do", FP_CMD_IDENTIFY_DO, code);
}

/*
 * The application made to look for a finger. Its set-up (identify init, enrol init) does not touch the reader yet, the next command
 * does.
 */
bool
tee_fp_look(struct bio_link *link, enum fp_aim aim)
{
	const char *name = aim == FP_TO_SAVE ? "enrol init" : "identify init";
	uint32_t command = aim == FP_TO_SAVE ? FP_CMD_ENROL_INIT : FP_CMD_IDENTIFY_INIT;
	uint32_t code = 0, opcode = 1, timeout;
	bool interrupt = false;

	for (unsigned int round = 0;; round++) {
		if (aim == FP_TO_SAVE) {
			fp_request_enrol(link->request, opcode, fp_user, 1, fp_path);
		} else if (aim == FP_TO_KNOW) {
			fp_request_identify(link->request, opcode, fp_user, fp_path, fp_saved->template, fp_saved->length, fp_saved->id,
			    fp_saved->id_length);
		} else {
			fp_request(link->request, FP_IDENTIFY_BYTES, command, opcode);
		}
		if (round >= FP_LOOK_ROUNDS || !tee_bio_command(link, name, command, &code)) {
			return false;
		}
		opcode = bio_get32(link->answer, 0);
		timeout = bio_get32(link->answer, FP_TIMEOUT);
		if (code != 0 || opcode != 0) {
			tee_say("tee_probe: FINGERPRINT: %s: returned %#x, opcode %#x, timeout %d ms\n", name, code, opcode, (int)timeout);
		}
		if (code != 0 || opcode == 0) {
			break;
		}
		if (!tee_fp_do_step(name, opcode, timeout, &interrupt)) {
			return false;
		}
		opcode = fp_prepare_next(opcode, 1);
	}
	if (code == 0) {
		switch (tee_fp_do(link, aim, &code)) {
		case FP_LOOKS:
			return true;
		case FP_NEITHER:
			return false;
		case FP_JUDGED:
			break;
		}
	}
	tee_fpt.code = code;
	tee_say("tee_probe: FINGERPRINT: the application does not look for a finger (%#x)\n", code);
	return false;
}

/* A cancel, too, first waits for a finger that is on the reader to go, and is asked again until then. */
bool
tee_fp_look_no_more(struct bio_link *link)
{
	uint32_t code = 0, next, timeout;
	uint64_t span, deadline;
	bool interrupt = false;

	nanoseconds_to_absolutetime((uint64_t)(tee_unlock.busy ? 1 : FP_LIFT_S) * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (unsigned int round = 1; round <= FP_ROUNDS; round++) {
		fp_request(link->request, 16, FP_CMD_CANCEL, 0);
		if (!tee_bio_command(link, "cancel", FP_CMD_CANCEL, &code)) {
			return false;
		}
		next = bio_get32(link->answer, 0);
		timeout = bio_get32(link->answer, FP_TIMEOUT);
		if (code != 0 || (next != 0 && round == 1)) {
			tee_say("tee_probe: FINGERPRINT: cancel: returned %#x, opcode %#x, timeout %d ms\n", code, next, (int)timeout);
		}
		if (code != 0 || next == 0) {
			return true;
		}
		if (mach_absolute_time() >= deadline || !tee_fp_do_step("cancel", next, MIN(timeout, FP_LIFT_ASK_MS), &interrupt)) {
			break;
		}
	}
	tee_say("tee_probe: FINGERPRINT: cancel came to no end: is a finger still on the reader?\n");
	return true;
}

/* Until the reader's line says a finger, `deadline` or a stop. True: a finger, counted. */
static bool
fp_wait_touch(uint64_t deadline)
{
	tee_finger.phase = FINGER_P_TOUCH;
	while (mach_absolute_time() < deadline && !tee_fpt_stop) {
		if (tee_fp_interrupt(1000)) {
			tee_finger.phase = FINGER_P_HOLD;
			tee_fpt.touching = 1;
			tee_fpt.touches++;
			tee_fpt_step(FPTEST_S_TOUCH, FPTEST_OK);
			tee_say("tee_probe: FINGERPRINT: touch %u\n", tee_fpt.touches);
			return true;
		}
	}
	tee_finger.result = FINGER_R_TIME_OUT;      /* a stop is told apart at the end */
	return false;
}

/* How a touch went, for the setup page. */
static void
fp_judged(enum finger_touch touch)
{
	tee_finger.last_touch = touch;
	__atomic_store_n(&tee_finger.judged, tee_finger.judged + 1, __ATOMIC_RELEASE);
}

/* The finger is given time to go: the reader says a touch only once. */
static void
fp_wait_lift(void)
{
	tee_finger.phase = FINGER_P_LIFT;
	for (int i = 0; i < 50 && (i < 5 || !tee_fp_line()); i++) {
		IOSleep(100);
	}
	tee_fpt.touching = 0;
}

static uint64_t
fp_time_to_touch(uint32_t seconds)
{
	uint64_t span, deadline;

	nanoseconds_to_absolutetime((uint64_t)seconds * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	__atomic_store_n(&tee_fpt_touch_ends, deadline, __ATOMIC_RELEASE);
	return deadline;
}

/* A control command, whose answer, of at most `room` bytes, stays in the link's buffer. False: it did not end well. */
static bool
fp_control(struct bio_link *link, const char *name, uint32_t opcode, uint32_t value, uint32_t room)
{
	uint32_t code = 0, next, timeout = 0;
	bool interrupt = false;

	for (unsigned int round = 0; round < FP_LOOK_ROUNDS && !tee_fpt_stop; round++) {
		fp_request_control(link->request, opcode, opcode == FP_OP_USER_ID ? fp_user : "", value);
		link->room = room;
		if (!tee_bio_command(link, name, FP_CMD_CONTROL, &code)) {
			return false;
		}
		next = bio_get32(link->answer, 0);
		tee_say("tee_probe: FINGERPRINT: %s: returned %#x, opcode %#x, %u bytes\n", name, code, next,
		    bio_get32(link->answer, FP_CONTROL_OUT_LENGTH));
		if (code != 0 || next == 0 || next == opcode) {
			return code == 0;
		}
		if (!tee_fp_do_step(name, next, timeout, &interrupt)) {
			return false;
		}
	}
	return false;
}

/* The user's sealed id, which identify init wants back. Without one it is told nothing. */
static void
fp_user_id(struct bio_link *link)
{
	uint32_t length;

	if (fp_control(link, "the user's id", FP_OP_USER_ID, 0, FP_USER_ID_ROOM)) {
		length = bio_get32(link->answer, FP_CONTROL_OUT_LENGTH);
		if (length != 0 && length <= sizeof(fp_saved->id)) {
			memcpy(fp_saved->id, link->answer + FP_CONTROL_OUT, length);
			fp_saved->id_length = length;
		}
	}
}

/* A request is in the gatekeeper's TCI and buffer. True: it said yes. */
static bool
gate_command(uint32_t session, const char *name)
{
	uint64_t answer[4], usual[4] = { 0 };
	uint32_t payload = 0, result;

	bio_put32(tee_tci[2], GK_RESULT, ~0u);
	tee_time_now();
	__asm__ volatile ("dsb sy" ::: "memory");
	if (!tee_notify(session, 0) || !tee_call(name, MC_SMC_N_SIQ, 0, 0, 0, answer, usual) || answer[1] != 0 ||
	    !tee_wait_notification(session, &payload)) {
		tee_say("tee_probe: GATEKEEPER: %s: NO ANSWER\n", name);
		tee_lost();
		return false;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	if (payload != 0) {
		tee_say("tee_probe: GATEKEEPER: %s: it has EXITED, code %#x\n", name, payload);
		return false;
	}
	result = bio_get32(tee_tci[2], GK_RESULT);
	tee_say("tee_probe: GATEKEEPER: %s: returned %#x, %u bytes, retry after %u ms\n", name, result, bio_get32(tee_tci[2], GK_OUT_LENGTH),
	    bio_get32(tee_tci[2], GK_RETRY_MS));
	return result == 0;
}

/*
 * Samsung's gatekeeper given a passcode made up for this one test, then asked to check it against the application's challenge: the
 * token it signs is the only thing that lets a finger be enrolled. The iOS passcode is neither known here nor touched. What Android
 * keeps in EFS (the count of wrong passcodes) is only held in memory, and is gone after this.
 */
static bool
gate_token(uint64_t challenge, uint8_t token[GK_TOKEN_LEN])
{
	uint8_t *ta = NULL, *buffer, passcode[16], handle[GK_HANDLE_LEN], record[GK_RECORD_LEN];
	uint32_t length = 0, session, secure = 0;
	uint64_t ns;
	bool given = false, closed;

	session = tee_session_open(TA_GATEKEEPER, 2, &ta, &length);
	if (session == 0) {
		tee_say("tee_probe: GATEKEEPER: it was NOT opened\n");
		return false;
	}
	buffer = IOMallocAligned(2 * PTE_LEN, PTE_LEN);
	if (buffer != NULL) {
		bzero(buffer, 2 * PTE_LEN);
	}
	if (buffer == NULL || !tee_bio_map_one(session, buffer, GK_BUFFER, table_gate, &secure)) {
		tee_say("tee_probe: GATEKEEPER: no memory, or its buffer could NOT be mapped\n");
	} else {
		read_random(passcode, sizeof(passcode));
		absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
		gk_request_enrol(tee_tci[2], buffer, secure, 0, ns / NSEC_PER_MSEC, passcode, sizeof(passcode));
		if (gate_command(session, "a passcode for this test") && bio_get32(tee_tci[2], GK_OUT_LENGTH) == GK_HANDLE_LEN) {
			memcpy(handle, buffer + GK_AT_NEW_HANDLE, sizeof(handle));
			memcpy(record, buffer + GK_AT_RECORD, sizeof(record));
			absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
			gk_request_verify(tee_tci[2], buffer, secure, 0, ns / NSEC_PER_MSEC, passcode, sizeof(passcode), challenge, handle, record);
			if (gate_command(session, "the passcode checked") && bio_get32(tee_tci[2], GK_OUT_LENGTH) == GK_TOKEN_LEN) {
				memcpy(token, buffer + GK_AT_NEW, GK_TOKEN_LEN);
				given = true;
				tee_say("tee_probe: GATEKEEPER: IT GAVE ITS TOKEN (for this challenge: %s)\n",
				    memcmp(token + 1, &challenge, sizeof(challenge)) == 0 ? "yes" : "no");
			}
		}
		bzero(passcode, sizeof(passcode));
	}
	closed = !tee_fpt.broken && tee_session_close(session, ta, length);
	if (closed && buffer != NULL) {
		bzero(buffer, 2 * PTE_LEN);
		IOFreeAligned(buffer, 2 * PTE_LEN);
	}
	return given;
}

/* A finger enrolled: allowed by the gatekeeper's token, then touched until the application has seen enough of it. */
static bool
fp_save_finger(struct bio_link *link)
{
	uint8_t token[GK_TOKEN_LEN];
	uint32_t code = 0, percent = 0, length = 0;
	uint64_t challenge = 0, deadline;
	enum fp_doing now;
	int error;

	if (!fp_control(link, "a challenge", FP_OP_CHALLENGE, 0, FP_CHALLENGE_LEN) || !fp_challenge(link->answer, &challenge)) {
		tee_say("tee_probe: FINGERPRINT: the application gave no challenge: nothing can be saved\n");
		return false;
	}
	if (!gate_token(challenge, token)) {
		tee_say("tee_probe: FINGERPRINT: without the gatekeeper's token nothing can be saved\n");
		return false;
	}
	fp_request_token(link->request, token);
	bzero(token, sizeof(token));
	if (!tee_bio_command(link, "the token", FP_CMD_TOKEN, &code)) {
		return false;
	}
	tee_say("tee_probe: FINGERPRINT: the token: returned %#x: %s\n", code, code == 0 ? "SAVING A FINGER IS ALLOWED" : "it was refused");
	if (code != 0 || !tee_fp_look(link, FP_TO_SAVE)) {
		return false;
	}
	tee_say("tee_probe: FINGERPRINT: SAVING YOUR FINGER: touch, lift, touch again, until 100 %%\n");
	deadline = fp_time_to_touch(FP_ENROL_S);
	for (unsigned int touch = 0; touch < FP_ENROL_TOUCHES && length == 0 && fp_wait_touch(deadline); touch++) {
		now = tee_fp_do(link, FP_TO_SAVE, &code);
		if (now == FP_JUDGED) {
			if (code == 0) {
				percent = bio_get32(link->answer, FP_ENROL_PERCENT);
				tee_finger.percent = MAX(tee_finger.percent, MIN(percent, 100));
			}
			fp_judged(code == 0 ? FINGER_T_GOOD : FINGER_T_POOR);
			tee_say("tee_probe: FINGERPRINT: SAVED SO FAR: %u %%%s\n", percent, code == 0 ? "" : " (this touch was not good enough)");
			if (code == 0 && percent >= 100) {
				/* it comes this once: the next command clears the answer */
				length = fp_template(link->answer);
				if (length == 0) {
					tee_say("tee_probe: FINGERPRINT: 100 %%, but the template is not whole (%u bytes)\n",
					    bio_get32(link->answer, FP_ENROL_LENGTH));
				} else {
					memcpy(fp_saved->template, link->answer + FP_ENROL_TEMPLATE, length);
				}
			}
			now = tee_fp_loop(link, "enrol final", FP_CMD_ENROL_FINAL, &code);
			if (percent >= 100) {
				fp_wait_lift();
				break;
			}
		}
		fp_wait_lift();
		if (now == FP_NEITHER || (length == 0 && now != FP_LOOKS && !tee_fp_look(link, FP_TO_SAVE))) {
			tee_say("tee_probe: FINGERPRINT: the application stopped saving\n");
			break;
		}
	}
	__atomic_store_n(&tee_fpt_touch_ends, 0, __ATOMIC_RELEASE);
	tee_fpt.touching = 0;
	if (length == 0) {
		tee_say("tee_probe: FINGERPRINT: the finger is NOT saved (%u %%, %u touches)\n", percent, tee_fpt.touches);
		return false;
	}
	fp_user_id(link);
	error = tee_fp_finger_keep(length);
	tee_finger.result = FINGER_R_SAVED;
	tee_say("tee_probe: FINGERPRINT: YOUR FINGER IS SAVED (%u bytes, sealed by Samsung's software; its file: %d)\n", length, error);
	return true;
}

/* The same, between the two commands that tell the application that saving begins and that it is over */
static bool
fp_save(struct bio_link *link)
{
	bool saved;

	if (!fp_control(link, "saving begins", FP_OP_SAVING, 1, 0)) {
		tee_say("tee_probe: FINGERPRINT: the application does not begin to save\n");
		return false;
	}
	saved = fp_save_finger(link);
	(void)fp_control(link, "saving is over", FP_OP_SAVING, 0, 0);
	return saved;
}

uint32_t tee_fp_refused;                     /* touches that were not the saved finger's, in the last fp_know() */

/* The saved finger, or another one, on the reader: does the application know it? */
static void
fp_know(struct bio_link *link)
{
	uint32_t code = 0, final, who, known = 0, others = 0, unclear = 0, lost = 0;
	uint64_t deadline;
	enum fp_doing now;
	bool other;

	if (!tee_fp_look(link, FP_TO_KNOW)) {
		return;
	}
	tee_say("tee_probe: FINGERPRINT: NOW TOUCH IT WITH THE SAVED FINGER, THEN WITH ANOTHER ONE: %u s, %u touches\n", FP_TOUCH_S, FP_TOUCHES);
	deadline = fp_time_to_touch(FP_TOUCH_S);
	while (known + others + unclear < FP_TOUCHES && !(known != 0 && tee_fpt.test == FPTEST_KNOW) && fp_wait_touch(deadline)) {
		now = tee_fp_do(link, FP_TO_KNOW, &code);
		if (now == FP_JUDGED) {
			/* no error alone is not a match: it has to name a finger. Finger 0 is nobody's, as in Android, seen on the phone */
			who = code == 0 ? bio_get32(link->answer, FP_WHO) : 0;
			other = who == 0 && (code == 0 || code == FP_RET_NO_MATCH);
			fp_judged(who != 0 ? FINGER_T_KNOWN : other ? FINGER_T_NOT_KNOWN : FINGER_T_POOR);
			known += who != 0;
			others += other;
			unclear += who == 0 && !other;
			tee_say("tee_probe: FINGERPRINT: %s (%#x, finger %u)\n", who != 0 ? "RECOGNISED: THIS IS THE SAVED FINGER" :
			    other ? "NOT THE SAVED FINGER" : "no answer to whose finger it is", code, who);
			if (code == 0) {
				/* the answer is in already: this only ends the touch */
				tee_finger.phase = FINGER_P_LIFT;
				(void)tee_fp_loop(link, "identify final", FP_CMD_IDENTIFY_FINAL, &final);
			}
		}
		fp_wait_lift();
		if (now == FP_LOOKS) {
			continue;
		}
		lost = now == FP_NEITHER ? lost + 1 : 0;
		if (link->lost || lost >= FP_KNOW_TRIES || !tee_fp_look_no_more(link) || !tee_fp_look(link, FP_TO_KNOW)) {
			tee_say("tee_probe: FINGERPRINT: it could not be made to look for the next touch\n");
			break;
		}
	}
	__atomic_store_n(&tee_fpt_touch_ends, 0, __ATOMIC_RELEASE);
	tee_fpt.touching = 0;
	if (known + others != 0) {
		tee_finger.result = known != 0 ? FINGER_R_KNOWN : FINGER_R_NOT_KNOWN;
	}
	tee_fp_refused = others;
	tee_say("tee_probe: FINGERPRINT: RESULT: recognised %u times, not the saved finger %u times, unclear %u times\n", known, others, unclear);
}

/*
 * FPTEST_MATCH, for iOS's Touch ID window: as fp_know(), but ready at once, with the kept calibration only, and by the rules of the lock
 * screen: not while the passcode is due, and another finger counts there too.
 */
void
tee_fp_match(struct bio_link *link)
{
	uint32_t code = 0, final, who, lost = 0;
	uint64_t deadline;
	enum fp_doing now;

	if (!tee_fp_look(link, FP_TO_KNOW)) {
		return;
	}
	deadline = fp_time_to_touch(FP_MATCH_S);
	tee_finger.phase = FINGER_P_TOUCH;
	tee_finger.result = FINGER_R_TIME_OUT;
	while (mach_absolute_time() < deadline && !tee_fpt_stop && hakios_keystore_finger_may() == FINGER_M_NOT_LOCKED) {
		if (!tee_fp_interrupt(200)) {
			continue;
		}
		tee_finger.phase = FINGER_P_HOLD;
		tee_fpt.touching = 1;
		tee_fpt.touches++;
		now = tee_fp_do(link, FP_TO_KNOW, &code);
		if (now == FP_JUDGED) {
			who = code == 0 ? bio_get32(link->answer, FP_WHO) : 0;
			if (code == 0) {
				(void)tee_fp_loop(link, "identify final", FP_CMD_IDENTIFY_FINAL, &final);
			}
			if (who != 0) {
				tee_finger.result = FINGER_R_KNOWN;
				fp_judged(FINGER_T_KNOWN);
				break;
			}
			if (code == 0 || code == FP_RET_NO_MATCH) {
				(void)hakios_keystore_finger_miss();
				tee_finger.result = FINGER_R_NOT_KNOWN;
				fp_judged(FINGER_T_NOT_KNOWN);
			} else {
				fp_judged(FINGER_T_POOR);
			}
		}
		tee_finger.phase = FINGER_P_LIFT;
		for (int i = 0; i < 20 && !tee_fpt_stop && (i < 2 || !tee_fp_line()); i++) {
			IOSleep(50);
		}
		tee_fpt.touching = 0;
		tee_finger.phase = FINGER_P_TOUCH;
		if (now == FP_LOOKS) {
			continue;
		}
		lost = now == FP_NEITHER ? lost + 1 : 0;
		if (link->lost || lost >= FP_KNOW_TRIES || !tee_fp_look_no_more(link) || !tee_fp_look(link, FP_TO_KNOW)) {
			tee_finger.result = FINGER_R_FAILED;
			break;
		}
	}
	__atomic_store_n(&tee_fpt_touch_ends, 0, __ATOMIC_RELEASE);
	tee_fpt.touching = 0;
	tee_say("tee_probe: FINGERPRINT: asked by Touch ID's window: %u touches, result %u\n", tee_fpt.touches, tee_finger.result);
	(void)tee_fp_look_no_more(link);
}

/*
 * First the reader has to say nothing for FP_QUIET_S with no finger on it, or what it says later proves nothing; three tries,
 * as a finger may still be there. Then a finger is enrolled, unless one is from an earlier test of this boot, and looked for.
 */
void
tee_fp_touch(struct bio_link *link)
{
	unsigned int tries = 0;
	bool quiet = false;

	tee_fpt_step(FPTEST_S_QUIET, FPTEST_NOW);
	if (!tee_fp_known.kept) {
		tee_say("tee_probe: FINGERPRINT: KEEP YOUR FINGER OFF: the calibration is checked\n");
	}
	while (!quiet && tries++ < 3 && !tee_fpt_stop) {
		tee_fpt.code = 0;
		if (!tee_fp_look(link, FP_TO_FEEL)) {
			if (tee_fpt.code == FP_RET_NOT_CLEAR) {
				/* a finger on it already: not a fault, and the calibration made with it is not kept */
				tee_say("tee_probe: FINGERPRINT: something was on the reader while it was prepared\n");
				tee_finger.result = FINGER_R_NOT_QUIET;
				tee_fp_known.kept = false;
			}
			tee_fpt_step(FPTEST_S_QUIET, FPTEST_FAILED);
			tee_fp_known.length = tee_fp_known.kept ? tee_fp_known.length : 0;
			return;
		}
		quiet = !tee_fp_interrupt(tee_fp_known.kept ? FP_QUIET_KNOWN_MS : FP_QUIET_MS);
		if (!quiet) {
			tee_say("tee_probe: FINGERPRINT: the reader felt something before it was touched (try %u), its interrupt's level %u\n",
			    tries, tee_fp_line());
		}
		if (!tee_fp_look_no_more(link)) {
			tee_fp_known.length = tee_fp_known.kept ? tee_fp_known.length : 0;
			tee_fpt_step(FPTEST_S_QUIET, FPTEST_FAILED);
			return;
		}
		if (!quiet) {
			IOSleep(1000);
		}
	}
	if (!quiet) {
		/* made or used with something on the reader: the next test makes a new one */
		tee_fp_known.length = 0;
		tee_fp_known.kept = false;
		if (!tee_fpt_stop) {
			tee_finger.result = FINGER_R_NOT_QUIET;
			tee_fpt_step(FPTEST_S_QUIET, FPTEST_FAILED);
			tee_say("tee_probe: FINGERPRINT: the reader is never quiet: what it says about a finger is NOT to be believed\n");
		}
		return;
	}
	if (tries == 1) {
		tee_fp_calibration_keep();
	} else if (!tee_fp_known.kept) {
		tee_fp_known.length = 0;    /* a finger was there around the time it was made */
	}
	tee_fpt_step(FPTEST_S_QUIET, FPTEST_OK);
	tee_fpt_step(FPTEST_S_TOUCH, FPTEST_NOW);
	if (tee_fp_have()) {
		tee_say("tee_probe: FINGERPRINT: a finger is saved since an earlier test (%u bytes)\n", fp_saved->length);
	}
	if ((tee_fp_have() || fp_save(link)) && tee_fpt.test != FPTEST_SAVE && !tee_fpt_stop && !link->lost) {
		(void)tee_fp_look_no_more(link);
		fp_know(link);
	}
	if (tee_fpt.touches == 0 && !tee_fpt_stop) {
		tee_fpt_step(FPTEST_S_TOUCH, FPTEST_FAILED);
		tee_say("tee_probe: FINGERPRINT: no touch felt\n");
	}
	(void)tee_fp_look_no_more(link);
}
