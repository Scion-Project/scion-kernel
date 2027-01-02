// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_call.c: the CP's call group (0x02): a call made, answered, ended, a key's tone in it; the call's state and
 * the other side's number for the call screen; and the sysctls user space uses for it.
 * Part of the Galaxy S9's modem driver; hakios.shannon.c's head comment says what it does and why.
 *
 * The messages, as the phone's own RIL (G960FXXUHFVG4 libsec-ril.so) reads and writes them, seen on an SM-G960F on
 * 25 December 2026:
 *   01 EXEC           a call made, 92 bytes: the type (0x0100 voice, low byte first), CLIR (0: the network's), the number's
 *                     length, its kind (0x11 with a '+', else 0x21), the number in ASCII
 *   03 EXEC           the call ended, or an incoming one refused
 *   04 EXEC           the ringing call answered
 *   05 notification   the call's status: type, the call's place, cause, state (1 dialling, 3 connected, 4 released, 5 connecting)
 *   06 GET            the call list: the count, then for each: type, the call's place, 0, 0, direction (1 made here, 2 from outside),
 *                     state (1 active, 2 held, 3 dialling, 4 alerting, 5 incoming, 6 waiting), conference, one more byte, the
 *                     other side's number's length, that number. Only the first is read
 *   08 SET            a key's tone: 1 and the key, or 2: it stops
 *   0909              the CP wants the call's audio clock; answered with 1
 *
 * With nothing to carry the voice, the modem crashed as soon as a call's audio opened. So no call is made or answered unless
 * the audio driver says that it is ready (hakios_abox_call_ready()).
 *
 * EMERGENCY CALLS ARE REFUSED: nothing here has been tested for them. So is every number of three digits or fewer, since
 * those numbers differ by country.
 *
 * The other side's number is for the phone's own screen: only root reads it, and nothing logs it.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.physmap.h>
#include <sys/kauth.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include <net/kpi_interface.h>
#include "hakios.abox_call.h"
#include "hakios.shannon_internal.h"

#define CALL_GROUP      0x02
#define SOUND_GROUP     0x09
#define CALL_NUMBER     48u             /* the other side's number kept, with its 0 */
#define CALL_DIGITS     40u             /* the longest number dialled */
#define CALL_LIST_MS    2000u           /* the list asked for so often while a call is on: its end, a state missed */
#define CALL_SOON_MS    300u            /* and never more often than this */
#define CALL_ROUTE_MS   400u            /* the voice's route made before the CP is told to answer */
#define CALL_TAKEN_MS   3000u           /* an empty list so soon after dialling: the CP has not taken the call yet */

enum { CALL_NONE, CALL_DIALLING, CALL_ALERTING, CALL_ACTIVE, CALL_RINGING, CALL_OTHER };
enum { DIAL_IDLE, DIAL_CLAIMED, DIAL_READY };
#define KEY_STOPS       1u              /* in calls.keys: the tone stops */

/* written by the modem's thread alone, but for the requests, which the sysctls make */
static struct {
	uint32_t state;
	uint32_t gen;                   /* odd while the number is written; another one after every change */
	char number[CALL_NUMBER];
	uint64_t dialed_ms, list_ms, answer_ms;
	uint8_t place;                  /* the call's number in the CP's list; 0: not known yet */
	bool list_want, clock_want, audio;
	/* the requests */
	uint32_t dial;                  /* DIAL_*: `to` is the sysctl's while claimed, the thread's once ready */
	char to[CALL_DIGITS + 1];
	uint32_t answer, hangup;
	uint64_t keys;                  /* the keys' tones in their order, the next one in the low byte: a key or KEY_STOPS; 0: no more */
} calls;

static void
call_set(uint32_t state, const char *number)
{
	bool same = number == NULL || strncmp(number, calls.number, sizeof(calls.number)) == 0;

	if (state == calls.state && same) {
		return;
	}
	if (state != calls.state) {
		say("cp:   THE CALL: state %u -> %u (0 none, 1 dialling, 2 alerting, 3 active, 4 ringing here, 5 other)\n",
		    calls.state, state);
	}
	__atomic_fetch_add(&calls.gen, 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if (state == CALL_NONE) {
		calls.place = 0;
		bzero(calls.number, sizeof(calls.number));
	} else if (!same) {
		strlcpy(calls.number, number, sizeof(calls.number));
	}
	__atomic_store_n(&calls.state, state, __ATOMIC_RELAXED);
	__atomic_fetch_add(&calls.gen, 1, __ATOMIC_RELEASE);
	/* (not while it rings: the ringtone is iOS's own sound, and crackled in the voice's route. call_tick() makes it) */
	if (state >= CALL_DIALLING && state <= CALL_ACTIVE && !calls.audio && hakios_abox_call_ready()) {
		calls.audio = true;
		hakios_abox_call(1);
	} else if (state == CALL_NONE && calls.audio) {
		calls.audio = false;
		hakios_abox_call(0);
	}
}

/* the call list's answer: its first call */
static void
call_list(const uint8_t *m, uint32_t k)
{
	char number[CALL_NUMBER] = "";
	uint32_t state, n;

	if (k < 1 || m[0] == 0) {
		if (calls.state != CALL_DIALLING || now_ms() - calls.dialed_ms >= CALL_TAKEN_MS) {
			call_set(CALL_NONE, NULL);
		}
		return;
	}
	if (k < 9) {
		say("cp:   the call list is too short (%u bytes): left\n", k);
		return;
	}
	n = m[8] < k - 9 ? m[8] : k - 9;
	if (n > sizeof(number) - 1) {
		n = sizeof(number) - 1;
	}
	for (uint32_t i = 0; i < n; i++) {
		char c = (char)m[9 + i];

		if (!((c >= '0' && c <= '9') || c == '+' || c == '*' || c == '#')) {
			bzero(number, sizeof(number));  /* not a number: none is shown */
			break;
		}
		number[i] = c;
	}
	switch (m[5]) {
	case 1: state = CALL_ACTIVE; break;
	case 3: state = CALL_DIALLING; break;
	case 4: state = CALL_ALERTING; break;
	case 5: case 6: state = CALL_RINGING; break;
	default: state = CALL_OTHER; break;
	}
	if (m[4] == 2 && (state == CALL_DIALLING || state == CALL_ALERTING)) {
		state = CALL_RINGING;           /* from outside and not answered yet */
	}
	calls.place = m[2];
	call_set(state, number);
}

/* the modem is gone (it crashed, or is being stopped): so is the call, and ABOX must not go on with it. The modem's thread */
void
call_gone(void)
{
	calls.list_want = calls.clock_want = false;
	__atomic_store_n(&calls.answer, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&calls.hangup, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&calls.keys, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&calls.dial, DIAL_IDLE, __ATOMIC_RELEASE);
	if (calls.state != CALL_NONE) {
		say("cp:   THE CALL is over: the modem is gone\n");
	}
	call_set(CALL_NONE, NULL);
}

/* one message of the call or the sound group: m its k bytes after the header (fmt_received()) */
void
call_received(uint8_t group, uint8_t index, uint8_t type, const uint8_t *m, uint32_t k)
{
	if (group == SOUND_GROUP) {
		if (index == 0x09 && type == 3) {
			calls.clock_want = true;
		}
		return;
	}
	if (index == 0x06 && type == 2) {
		call_list(m, k);
		return;
	}
	if (type != 3 || index == 0x16) {       /* (0x16: the emergency numbers' list, not a call) */
		return;
	}
	calls.list_want = true;
	/* (another call's, such as somebody who rang during this one and gave up: the list says what is left) */
	if (index == 0x05 && k >= 4 && (calls.place == 0 || m[1] == calls.place)) {
		if (m[3] == 4) {
			call_set(CALL_NONE, NULL);
		} else if (m[3] == 3 && calls.state != CALL_NONE) {
			call_set(CALL_ACTIVE, NULL);
		}
	}
}

/* a key's tone to send, or KEY_STOPS, after those that wait. False: too many wait */
static bool
call_key_put(uint8_t key)
{
	uint64_t was = __atomic_load_n(&calls.keys, __ATOMIC_RELAXED), keys;
	uint32_t n;

	do {
		for (n = 0; n < 8 && (was >> (8 * n)) != 0; n++) {
		}
		if (key == KEY_STOPS && n != 0 && (was >> (8 * (n - 1))) == KEY_STOPS) {
			return true;
		}
		if (n + (key == KEY_STOPS ? 1 : 2) > 8) {       /* a key leaves room for its end */
			return false;
		}
		keys = was | (uint64_t)key << (8 * n);
	} while (!__atomic_compare_exchange_n(&calls.keys, &was, keys, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
	return true;
}

/* those that wait, in their order; one the ring does not take waits for the next time. The modem's thread */
static void
call_keys_send(void)
{
	uint64_t keys;

	if (calls.state != CALL_ACTIVE) {
		__atomic_store_n(&calls.keys, 0, __ATOMIC_RELAXED);
		return;
	}
	while ((keys = __atomic_load_n(&calls.keys, __ATOMIC_ACQUIRE)) != 0) {
		const uint8_t key = (uint8_t)keys, p[2] = { key == KEY_STOPS ? 0x02 : 0x01, key == KEY_STOPS ? 0x00 : key };

		if (!fmt_send(CALL_GROUP, 0x08, 0x03, p, sizeof(p))) {
			return;
		}
		/* (others only add behind it) */
		while (!__atomic_compare_exchange_n(&calls.keys, &keys, keys >> 8, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
		}
	}
}

static void
call_dial_now(void)
{
	uint8_t p[92] = { 0x00, 0x01 };
	uint32_t n = (uint32_t)strlen(calls.to);

	p[3] = (uint8_t)n;
	p[4] = calls.to[0] == '+' ? 0x11 : 0x21;
	memcpy(p + 5, calls.to, n);
	if (calls.state != CALL_NONE || !hakios_abox_call_ready()) {
		say("cp: a call to make came too late: there is another one, or its audio is gone\n");
	} else if (fmt_send(CALL_GROUP, 0x01, 0x01, p, sizeof(p))) {
		say("cp: DIALLING a number of %u characters\n", n);
		calls.dialed_ms = now_ms();
		call_set(CALL_DIALLING, calls.to);
	} else {
		say("cp: the call was NOT made: the ring did not take it\n");
	}
	bzero(p, sizeof(p));
	bzero(calls.to, sizeof(calls.to));
	__atomic_store_n(&calls.dial, DIAL_IDLE, __ATOMIC_RELEASE);
}

/* what waits to go to the CP; called from the modem's loop */
void
call_tick(void)
{
	uint64_t now = now_ms();

	if (!cp.link) {
		call_gone();
		return;
	}
	if (__atomic_exchange_n(&calls.hangup, 0, __ATOMIC_ACQUIRE) != 0) {
		uint32_t ready = DIAL_READY;

		/* one that has not gone yet does not go */
		if (__atomic_compare_exchange_n(&calls.dial, &ready, DIAL_CLAIMED, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
			bzero(calls.to, sizeof(calls.to));
			__atomic_store_n(&calls.dial, DIAL_IDLE, __ATOMIC_RELEASE);
		}
		__atomic_store_n(&calls.answer, 0, __ATOMIC_RELAXED);   /* nor is one answered that is to end */
		if (calls.state != CALL_NONE) {
			say("cp: ending the call\n");
			if (!fmt_send(CALL_GROUP, 0x03, 0x01, NULL, 0)) {
				__atomic_store_n(&calls.hangup, 1, __ATOMIC_RELEASE);   /* again the next time */
			}
			calls.list_want = true;
		}
	}
	if (__atomic_load_n(&calls.answer, __ATOMIC_ACQUIRE) != 0) {
		if (calls.state != CALL_RINGING || !hakios_abox_call_ready()) {
			__atomic_store_n(&calls.answer, 0, __ATOMIC_RELAXED);
		} else if (!calls.audio) {
			calls.audio = true;
			calls.answer_ms = now;
			hakios_abox_call(1);
		} else if (now - calls.answer_ms >= CALL_ROUTE_MS) {
			if (fmt_send(CALL_GROUP, 0x04, 0x01, NULL, 0)) {        /* else again the next time */
				__atomic_store_n(&calls.answer, 0, __ATOMIC_RELAXED);
				say("cp: ANSWERING the call\n");
			}
			calls.list_want = true;
		}
	}
	if (__atomic_load_n(&calls.dial, __ATOMIC_ACQUIRE) == DIAL_READY) {
		call_dial_now();
	}
	call_keys_send();
	if (calls.clock_want) {
		const uint8_t on = 1;

		calls.clock_want = false;
		if (hakios_abox_call_ready()) {
			(void)fmt_send(SOUND_GROUP, 0x09, 0x01, &on, 1);
		}
	}
	if ((calls.list_want || (calls.state != CALL_NONE && now - calls.list_ms > CALL_LIST_MS)) &&
	    now - calls.list_ms > CALL_SOON_MS) {
		calls.list_want = false;
		calls.list_ms = now;
		(void)fmt_send(CALL_GROUP, 0x06, 0x02, NULL, 0);
	}
}

/*
 * A number as it is dialled: digits, with a '+' first or not; spaces, dashes and brackets are left out. No codes with * or #:
 * a prefix such as *31# must not carry an emergency number past the check. 0, EINVAL, or EPERM for a number refused.
 */
static int
call_number(const char *s, char to[CALL_DIGITS + 1])
{
	uint32_t n = 0, digits;
	const char *d;

	for (; *s != 0; s++) {
		if ((*s >= '0' && *s <= '9') || (*s == '+' && n == 0)) {
			if (n == CALL_DIGITS) {
				return EINVAL;
			}
			to[n++] = *s;
		} else if (*s != ' ' && *s != '-' && *s != '(' && *s != ')') {
			return EINVAL;
		}
	}
	to[n] = 0;
	d = to[0] == '+' ? to + 1 : to;
	digits = (uint32_t)strlen(d);
	if (digits == 0) {
		return EINVAL;
	}
	if (digits <= 3 || strcmp(d, "116000") == 0) {
		return EPERM;
	}
	return 0;
}

SYSCTL_DECL(_kern_hakios);

/* 0: the call's state, 1: a number that changes with it */
static int
call_state_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, oidp)
	int v = (int)__atomic_load_n(&calls.gen, __ATOMIC_ACQUIRE);

	if (arg2 == 0) {
		v = cp.link ? (int)__atomic_load_n(&calls.state, __ATOMIC_ACQUIRE) : CALL_NONE;
		if (v == CALL_NONE && cp.link && __atomic_load_n(&calls.dial, __ATOMIC_ACQUIRE) != DIAL_IDLE) {
			v = CALL_DIALLING;      /* asked for, and not with the CP yet */
		}
	}
	return SYSCTL_OUT(req, &v, sizeof(v));
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_call, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, call_state_sysctl, "I",
    "the call: 0 none, 1 dialling, 2 alerting, 3 active, 4 ringing here, 5 other");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_call_gen, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 1, call_state_sysctl, "I",
    "changes with the call's state or number");

/* the other side's number while a call is on. Root only. Written meanwhile: "", and the reader asks again */
static int
call_number_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char s[CALL_NUMBER] = "";
	uint32_t gen = __atomic_load_n(&calls.gen, __ATOMIC_ACQUIRE);

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (cp.link && gen % 2 == 0) {
		memcpy(s, calls.number, sizeof(s));
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		if (__atomic_load_n(&calls.gen, __ATOMIC_RELAXED) != gen) {
			s[0] = 0;
		}
		s[sizeof(s) - 1] = 0;
	}
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_caller, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, call_number_sysctl, "A",
    "the other side's number while a call is on (root only)");

/* a number to call. Root only: a call costs money, and any application could write it otherwise */
static int
call_dial_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char s[96] = "", to[CALL_DIGITS + 1] = "";
	uint32_t idle = DIAL_IDLE;
	int error;

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (req->newptr == USER_ADDR_NULL) {
		return 0;
	}
	if (req->newlen >= sizeof(s)) {
		return EINVAL;
	}
	error = SYSCTL_IN(req, s, req->newlen);
	if (error == 0) {
		error = call_number(s, to);
	}
	if (error == EPERM) {
		say("cp: an emergency number, or one of three digits or fewer: NOT dialled\n");
	}
	if (error != 0) {
		return error;
	}
	if (!cp.link || !hakios_abox_call_ready()) {
		return ENXIO;
	}
	if (calls.state != CALL_NONE ||
	    !__atomic_compare_exchange_n(&calls.dial, &idle, DIAL_CLAIMED, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
		return EBUSY;
	}
	memcpy(calls.to, to, sizeof(to));
	__atomic_store_n(&calls.dial, DIAL_READY, __ATOMIC_RELEASE);
	return 0;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_dial, CTLTYPE_STRING | CTLFLAG_WR | CTLFLAG_LOCKED, NULL, 0, call_dial_sysctl, "A",
    "write a number to call it (root only; no emergency numbers)");

/* 0: end the call (write 1), 1: answer the ringing one (write 1), 2: a key's tone (its character; 0: it stops). Root only */
static int
call_do_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, oidp)
	int v = 0, error;

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (req->newptr == USER_ADDR_NULL) {
		return 0;
	}
	error = SYSCTL_IN(req, &v, sizeof(v));
	if (error != 0) {
		return error;
	}
	if (!cp.link) {
		return ENXIO;
	}
	if (arg2 == 0) {
		if (v != 1) {
			return EINVAL;
		}
		__atomic_store_n(&calls.hangup, 1, __ATOMIC_RELEASE);
	} else if (arg2 == 1) {
		if (v != 1 || calls.state != CALL_RINGING) {
			return EINVAL;
		}
		if (!hakios_abox_call_ready()) {
			return ENXIO;
		}
		__atomic_store_n(&calls.answer, 1, __ATOMIC_RELEASE);
	} else {
		if (calls.state != CALL_ACTIVE || !(v == 0 || (v >= '0' && v <= '9') || v == '*' || v == '#')) {
			return EINVAL;
		}
		if (!call_key_put(v != 0 ? (uint8_t)v : KEY_STOPS)) {
			return EAGAIN;
		}
		hakios_abox_call_tone(v);
	}
	return 0;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_hangup, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, NULL, 0, call_do_sysctl, "I",
    "write 1: the call is ended, or an incoming one refused (root only)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_answer, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, NULL, 1, call_do_sysctl, "I",
    "write 1: the ringing call is answered (root only)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, call_dtmf, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, NULL, 2, call_do_sysctl, "I",
    "write a key's character (0-9 * #): its tone starts; 0: it stops (root only)");

/* the call's sound: 0 its volume (0 to 100), 1 the microphone muted (0, 1), 2 the loudspeaker (0, 1). Root only */
static int
call_sound_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, oidp)
	int v = 0, error;

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (req->newptr == USER_ADDR_NULL) {
		return 0;
	}
	error = SYSCTL_IN(req, &v, sizeof(v));
	if (error != 0) {
		return error;
	}
	if (v < 0 || v > (arg2 == 0 ? 100 : 1)) {
		return EINVAL;
	}
	if (arg2 == 0) {
		hakios_abox_call_volume(v);
		return 0;
	}
	return arg2 == 1 ? hakios_abox_call_mute(v != 0) : hakios_abox_call_speaker(v != 0);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, call_volume, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, NULL, 0, call_sound_sysctl, "I",
    "write the call's volume, 0 to 100 (root only)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, call_mute, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, NULL, 1, call_sound_sysctl, "I",
    "write 1: the microphone is muted in the call; 0: on again (root only)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, call_speaker, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, NULL, 2, call_sound_sysctl, "I",
    "write 1: the call on the loudspeaker; 0: the earpiece (root only)");
