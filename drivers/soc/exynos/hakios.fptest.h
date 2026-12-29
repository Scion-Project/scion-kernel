/*
 * The Galaxy S9's fingerprint test, between the kernel (hakios.exynos_tee.c) and the application that shows it
 * (userland/src/fingerprint_app.m, and a page of Settings): plain C, no kernel headers, read by both.
 *
 *   kern.hakios.fptest          write 1: test the reader, 0: stop. EBUSY while a test
 *                               runs, EPIPE when the secure OS stopped answering in this boot (only a restart helps). Read: the
 *                               test that runs, 0 for none
 *                               For a setup page (Settings may write too): 3 save a finger (EEXIST: one is saved), 4 is this the
 *                               saved finger (ENOENT: none is), 5 forget it (done when the write returns)
 *   kern.hakios.finger_status   struct hakios_finger_status, read only: the same work for such a page, with nothing to read in the log
 *                               iOS's own Touch ID window (coreauthd alone may write it): 7 is this the saved finger, asked until
 *                               it is, five other fingers in a row (those at the lock screen count too), 90 s, a lock, or 0. EPERM:
 *                               the passcode is due first, or the switch below is off: `may` in kern.hakios.finger_event says which.
 *                               Told in finger_status as 4 is. It unlocks nothing and gives no key: the answer is all there is
 *   kern.hakios.fptest_status   struct hakios_fptest_status, read only
 *   kern.hakios.fptest_log      text, read only: what this file said since the last test began, the newest FPTEST_LOG bytes
 *
 * The reader's test enrols one finger and looks for it again. It is kept, sealed by the secure OS, in /private/var/hakios-fp-finger, and
 * by itself unlocks nothing (the lock screen: below). How far that is stands in the log.
 */
#ifndef _HAKIOS_FPTEST_H_
#define _HAKIOS_FPTEST_H_

#include <stdint.h>

#define FPTEST_VERSION          1u
#define FPTEST_LOG              24576u

/* 2, 6, 8 and 9 are used by another part of the port that this one was taken from: leave them free */
enum { FPTEST_STOP = 0, FPTEST_READER = 1, FPTEST_SAVE = 3, FPTEST_KNOW = 4, FPTEST_FORGET = 5, FPTEST_MATCH = 7 };

enum fptest_state { FPTEST_IDLE = 0, FPTEST_RUNNING = 1, FPTEST_ENDED = 2 };

/* a step's result */
enum fptest_result { FPTEST_NOT_RUN = 0, FPTEST_NOW = 1, FPTEST_OK = 2, FPTEST_FAILED = 3 };

/* the steps, in their order */
enum fptest_step {
	FPTEST_S_OS = 0,        /* the secure OS started, and one command answered */
	FPTEST_S_POWER,         /* the reader powered and clocked */
	FPTEST_S_DRIVER,        /* the secure driver opened */
	FPTEST_S_APP,           /* the application opened */
	FPTEST_S_TALK,          /* the reader: its type accepted */
	FPTEST_S_PREPARE,       /* the reader started and calibrated */
	FPTEST_S_QUIET,         /* it looks for a finger, and says nothing while none is there */
	FPTEST_S_TOUCH,         /* a finger was felt */
	FPTEST_STEPS
};

struct hakios_fptest_status {
	uint32_t version;                       /* FPTEST_VERSION */
	uint32_t size;                          /* of this struct */
	uint32_t state;                         /* enum fptest_state */
	uint32_t test;                          /* the one that runs, or ran last */
	uint32_t runs;                          /* tests begun in this boot */
	uint32_t broken;                        /* 1: the secure OS stopped answering, no more tests before a restart */
	uint32_t stopped;                       /* 1: ended by a write of 0 */
	uint32_t touches;                       /* times a finger was felt */
	uint32_t touching;                      /* 1: the reader's line says there is one now */
	uint32_t touch_ms_left;                 /* while it is time to touch: how long still */
	uint32_t code;                          /* what was answered to the step that failed, 0: nothing. A step that failed
	                                         * before the application was asked: the kernel's number for the reason, in text */
	uint8_t result[FPTEST_STEPS];           /* enum fptest_result */
	char text[104];                         /* for a step that failed: the reason, or empty */
};

#define FINGER_VERSION          1u

/* what is asked of the person now */
enum finger_phase {
	FINGER_P_NONE = 0,      /* nothing runs */
	FINGER_P_OFF,           /* the reader is started: no finger on it */
	FINGER_P_TOUCH,         /* touch it */
	FINGER_P_HOLD,          /* it feels the finger and scans: keep it there */
	FINGER_P_LIFT           /* that touch is done: lift */
};

/* how the last touch went */
enum finger_touch { FINGER_T_NONE = 0, FINGER_T_GOOD, FINGER_T_POOR, FINGER_T_KNOWN, FINGER_T_NOT_KNOWN };

/* how it ended, when state is FPTEST_ENDED */
enum finger_result {
	FINGER_R_NONE = 0,
	FINGER_R_SAVED,         /* 3: the finger is saved */
	FINGER_R_KNOWN,         /* 4, 7: it is the saved finger */
	FINGER_R_NOT_KNOWN,     /* 4, 7: no touch was the saved finger's */
	FINGER_R_STOPPED,       /* by a write of 0 */
	FINGER_R_TIME_OUT,      /* not touched enough in the time there was */
	FINGER_R_NOT_QUIET,     /* a finger, or something else, was on the reader while it was started: ask to lift, try again */
	FINGER_R_FAILED,        /* kern.hakios.fptest_log says why; it can be tried again */
	FINGER_R_BROKEN         /* only a restart of the phone helps */
};

struct hakios_finger_status {
	uint32_t version;                       /* FINGER_VERSION */
	uint32_t size;                          /* of this struct */
	uint32_t state;                         /* enum fptest_state */
	uint32_t job;                           /* 1 to 4, or 7: what runs, or ran last. Another program's test shows here too */
	uint32_t runs;                          /* begun in this boot: tells one's own from another's */
	uint32_t phase;                         /* enum finger_phase */
	uint32_t percent;                       /* how much of the finger is saved: 0 to 100, never goes back in one run */
	uint32_t judged;                        /* touches judged: when it grows, last_touch is a new one's */
	uint32_t last_touch;                    /* enum finger_touch */
	uint32_t ms_left;                       /* while it is time to touch */
	uint32_t result;                        /* enum finger_result */
	uint32_t saved;                         /* 1: a finger is saved now. It stays over a restart */
};

/*
 * The lock screen (docs/fingerprint-unlock.md): the kernel looks for the saved finger while the phone is locked and lit, and unlocks by
 * itself. SpringBoard says whether it shall, and is told what happened, to show it.
 *
 *   kern.hakios.finger_unlock   write 1 or 0: the switch. Off after each start, until SpringBoard has read the setting
 *   kern.hakios.finger_event    struct hakios_finger_unlock. Read with a new value, the uint32_t `events` seen last, it waits for the next
 */
#define FINGER_UNLOCK_VERSION   2u

/* may the finger unlock now? The rules are MiniAppleKeyStore.cpp's */
enum finger_may {
	FINGER_M_YES = 0,
	FINGER_M_NOT_LOCKED,
	FINGER_M_OFF,
	FINGER_M_NONE,          /* no finger is saved */
	FINGER_M_NO_PASSCODE,
	FINGER_M_FIRST,         /* the passcode first: since the start, or since this was switched on */
	FINGER_M_NEW,           /* the passcode first: the finger was saved after it was entered last */
	FINGER_M_TOO_MANY,      /* the passcode: five other fingers, or a wrong passcode's delay */
	FINGER_M_TOO_LONG,      /* the passcode: 48 hours locked, or six and a half days without it */
	FINGER_M_BUSY           /* a passcode is being tried */
};

enum finger_event { FINGER_E_NONE = 0, FINGER_E_OPENED, FINGER_E_OTHER };

struct hakios_finger_unlock {
	uint32_t version;                       /* FINGER_UNLOCK_VERSION */
	uint32_t size;                          /* of this struct */
	uint32_t on;
	uint32_t may;                           /* enum finger_may */
	uint32_t ready;                         /* 1: the reader looks for a finger */
	uint32_t events;                        /* grows with each */
	uint32_t last;                          /* enum finger_event */
	uint32_t misses;                        /* other fingers in a row */
	uint32_t opened, missed;                /* since the start */
	uint32_t dark;                          /* the last: the panel was asleep, so SpringBoard has to light it */
};

#endif /* _HAKIOS_FPTEST_H_ */
