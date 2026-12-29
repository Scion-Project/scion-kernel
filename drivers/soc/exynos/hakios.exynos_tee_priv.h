/*
 * hakios.exynos_tee_priv.h: what the parts of the Galaxy S9's secure-OS driver (hakios.exynos_tee*.c) share; for them alone.
 *
 *   hakios.exynos_tee.c               the way to the secure OS and the threads that use it
 *   hakios.exynos_tee_session.c       the applications of the phone's own firmware, opened and closed; the start-up drivers; the RPMB requests
 *   hakios.exynos_tee_keymaster.c     tee_probe=4, one test of Samsung's keymaster
 *   hakios.exynos_tee_reader.c        the fingerprint reader: power, clocks, the link to its application, its calibration
 *   hakios.exynos_tee_finger.c        a finger saved, kept, and recognised
 *   hakios.exynos_tee_unlock.c        the lock screen: the saved finger unlocks (docs/fingerprint-unlock.md)
 *   hakios.exynos_tee_test.c          the test and the page in Settings: their steps, and the names under kern.hakios
 *
 * hakios.exynos_tee.c has the whole description. One thread has the secure OS at a time (tee_busy): nothing here has a lock of its own.
 */
#ifndef _HAKIOS_EXYNOS_TEE_PRIV_H_
#define _HAKIOS_EXYNOS_TEE_PRIV_H_

#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/cdefs.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/uio.h>
#include "hakios.exynos_tee_bio.h"
#include "hakios.fptest.h"

/* XNU's own, with no header a driver may include */
extern void IOSleep(unsigned milliseconds);
extern void *IOMallocAligned(size_t size, size_t alignment);
extern void IOFreeAligned(void *address, size_t size);

#define MC_SMC_N_YIELD          3ull
#define MC_SMC_N_SIQ            4ull
#define FP_MATCH_S              90u             /* for iOS's Touch ID window */
#define FP_ENROL_S              300u            /* to save it */
#define FP_LIFT_ASK_MS          200u            /* it is asked this often: nothing says that a lift makes an interrupt */
#define FP_LIFT_S               8u              /* a finger that stays on the reader */
#define FP_ROUNDS               300u            /* of one command, at most */
#define FP_TOUCHES              5u              /* enough of them, once it is saved */
#define FP_QUIET_KNOWN_MS       500u            /* and with one kept from before */
#define FP_DO_S                 20u             /* identify do, to its next stop */
#define FP_ENROL_TOUCHES        60u
#define FP_KNOW_TRIES           3u
#define FP_LOOK_ROUNDS          20u
#define FP_FINGER_FILE          "/private/var/hakios-fp-finger"
#define FP_SAME_ROUNDS          40u             /* identify do with the same "go on" again and again: it goes nowhere */
#define FP_QUIET_MS             3000u           /* with no finger there, after a new calibration */
#define FP_TOUCH_S              60u             /* to recognise the finger */
#define TEE_LOG_CALLS           80
#define FPT_WAIT_S              20      /* the same when the application asks: the phone has long started */

/* the MCI block, in hakios.exynos_tee.c's head */
#define MCI_BYTES               (32u * 1024)
#define MCI_QUEUE_ELEMENTS      64u
#define MCI_QUEUE_RX            524u
#define MCI_QUEUES_LEN          1048u
#define MCI_MCP                 1048u
#define MCI_MCP_LEN             160u
#define MCI_INIT_VALUES         (MCI_MCP + 16)
#define MCI_SESSIONS            1208u
#define MCI_SESSIONS_LEN        (256u * 112)
#define MCI_TIME                29880u
#define MCI_TIME_LEN            32u
#define IV_FLAG_TIME            (1u << 1)
#define IV_FLAG_IWP             (1u << 2)
#define SSIQ_GIC_NUMBER         EXYNOS_TEE_SSIQ_GIC_NUMBER
_Static_assert(MCI_SESSIONS == MCI_MCP + MCI_MCP_LEN && MCI_TIME == MCI_SESSIONS + MCI_SESSIONS_LEN &&
    MCI_TIME + MCI_TIME_LEN <= MCI_BYTES, "the MCI block's layout");

/* MCP (tee_probe=3) */
#define MCI_FLAGS_SCHEDULE      MCI_MCP                 /* MCP's flags: 0 idle, 1 not */
#define MCI_FLAGS_TIMEOUT       (MCI_MCP + 8)           /* ms it may be left idle, -1: any time */
#define MCI_MESSAGE             MCI_INIT_VALUES         /* a command and its answer, in place of the init values */
#define MCI_MESSAGE_LEN         (MCI_MCP_LEN - 16)
#define NQ_HEADER               12u                     /* { write count, read count, size } */
#define NQ_ELEMENT              8u                      /* { session, payload } */
#define SID_MCP                 0u
#define MCP_RESPONSE            (1u << 31)
#define MCP_OPEN_SESSION        1u
#define MCP_CLOSE_SESSION       3u
#define MCP_GET_VERSION         9u
#define MCP_MAP                 4u
#define MCP_DOWNGRADE           32u                     /* MC_MCP_RET_ERR_DOWNGRADE_NOT_AUTHORIZED */
#define WSM_L2                  2u
#define GP_LOGIN_MAGIC          0x47504131u             /* "GPA1" */
#define MCP_WAIT_S              30                      /* an answer not there after this: stop asking */
#define SCHEDULE_NSIQ_EVERY     5                       /* N_YIELDs to one N-SIQ, as Android's */
#define PTE_LEN                 4096u
#define L2_ENTRIES              256u
#define WSM_MAX                 (L2_ENTRIES * PTE_LEN)
#define PTE_RW                  (((uint64_t)1 << 54) /* XN */ | (1u << 11) /* nG, as Android's */ | (1u << 10) /* AF */ | (3u << 8) /* inner shareable */ | \
	                        (1u << 6) /* any level */ | (1u << 5) /* NS */ | (1u << 3) | (1u << 2) /* cacheable */ | 3u /* page */)
#define PTE_RO                  (PTE_RW | (1u << 7))
#define MCLF_SERVICE_DRIVER     1u
#define MCLF_SERVICE_SYSTEM     3u
#define FP_TCI_LEN              BIO_TCI_LEN             /* the reader's two parts, as Samsung's client library opens them */
#define TA_MAX                  (16u * 1024 * 1024)     /* more than any on the list below */
#define TA_TABLES               (TA_MAX / WSM_MAX)

/* The TAs of tee_allowed[] (hakios.exynos_tee_session.c), by their place there */
#define TA_BIO                  0
#define TA_KEYMASTER            1
#define TA_FP_DRIVER            2
#define TA_FP                   3
#define TA_START_FIRST          4
#define TA_START_CRYPTO         5
#define TA_START_KEYMAN         6
#define TA_START_LAST           7
#define TA_GATEKEEPER           8

/* three slots: a secure driver, its application, and the gatekeeper next to both */
#define TA_SLOTS                3

/*
 * The lock screen (tee_fp_unlock(), unlock_thread()). Its work is done by the same functions as a test's, but it says nothing: what they say is
 * kept here, and once something went wrong it stays, to be told at the end of the next test.
 */
#define UNLOCK_LOG              1536u
struct tee_unlock {
	struct hakios_finger_unlock now;        /* what SpringBoard reads */
	bool started;                           /* its thread */
	bool loaded;                            /* the finger's file was looked at */
	bool busy;                              /* it has the secure OS (tee_busy) */
	bool rests;                             /* no call is under way or near: it waits for a finger */
	bool wrong;                             /* this time something failed; the log below is that time's */
	uint32_t kicked;                        /* look again */
	uint64_t lit_at;                        /* the panel began to wake */
	uint64_t broke_at;                      /* the last session that was broken rather than a finger */
	uint32_t times, failed, in_a_row, unclear;
	uint32_t ready_ms, answer_ms;           /* the last: from the start of it to a reader that looks, from a touch to its answer */
	uint32_t length;
	char log[UNLOCK_LOG];
};

/* An application opened, with its request and answer buffers mapped into it. */
struct bio_link {
	const char *who;
	uint32_t session;
	unsigned int slot;              /* of tci[] */
	uint32_t size;                  /* of each buffer */
	uint8_t *request, *answer;
	uint32_t request_secure, answer_secure;
	uint32_t room;                  /* for the next control command's answer; 0: not one that has any */
	bool lost;                      /* it did not answer once, or it exited: nothing more is asked of it */
};

struct tee_fp_known {
	uint32_t length;                        /* 0: none */
	bool kept;                              /* it is the file's too, or need not be */
	uint8_t data[FP_CALIBRATION_MAX];
};

/*
 * One of the application's loops (identify do and final, enrol do and final) until the reader looks for a finger (FP_LOOKS), or it is
 * over (FP_JUDGED: *code is what the application returned). FP_NEITHER: it did not answer, asked for something unknown, or came to
 * no end. A final waits for the finger to go: "wait, however long it takes" is part of it there, and it is asked again until it says
 * that it is over. Left before that, the application is still at this touch, and every later do only says "go on" (opcode 6).
 */
enum fp_doing { FP_NEITHER, FP_LOOKS, FP_JUDGED };

/* What is asked of the finger that comes: nothing (nobody is enrolled), to be enrolled, or to be the enrolled one. */
enum fp_aim { FP_TO_FEEL, FP_TO_SAVE, FP_TO_KNOW };

/* hakios.exynos_tee.c: the way to the secure OS and the threads that use it */
/*
 * The block shared with the secure OS. Its address is found when it is used: the kernel's link gives a global's section
 * 4 KB of alignment, whatever the variable asks for, and the secure OS wants 16 KB.
 */
#define MCI_ALIGN               16384u
extern uint8_t tee_mci_space[MCI_BYTES + MCI_ALIGN];

static inline uint8_t *
tee_mci(void)
{
	return tee_mci_space + (-(uintptr_t)tee_mci_space & (MCI_ALIGN - 1));
}

extern struct hakios_fptest_status tee_fpt;
extern struct tee_unlock tee_unlock;
extern volatile uint32_t tee_fpt_stop;
extern volatile uint32_t tee_finished;
extern struct hakios_finger_status tee_finger;
extern uint64_t tee_fpt_touch_ends;
extern uint32_t tee_calls_logged;
extern uint32_t tee_busy;
extern char tee_fpt_log[FPTEST_LOG];
extern uint32_t tee_fpt_log_end;
bool tee_mcp_command(const char *name, uint32_t id, uint32_t *result);
void tee_why(uint32_t code, const char *format, ...) __printflike(2, 3);
bool tee_wait_notification(uint32_t session, uint32_t *payload);
int tee_say(const char *format, ...) __printflike(1, 2);
void tee_message_clear(void);
void tee_bind_to(int cpu);
void tee_lost(void);
void tee_time_now(void);
bool tee_call(const char *name, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t answer[4], uint64_t last[4]);
bool tee_notify(uint32_t session, uint32_t payload);
void tee_fpt_step(enum fptest_step step, enum fptest_result result);
uint32_t tee_ms_since(uint64_t from);
void tee_run(uint32_t on, unsigned int wait_s, unsigned int settle_s);

/* hakios.exynos_tee_session.c: the applications of the phone's own firmware, opened and closed; the start-up drivers; the RPMB requests */
extern uint8_t tee_tci[TA_SLOTS][PTE_LEN];
void tee_srpmb_thread(void *arg, __unused wait_result_t wr);
bool tee_mcp_round(bool with_ta);
void tee_android_start(void);
uint32_t tee_session_open(unsigned int which, unsigned int slot, uint8_t **ta, uint32_t *ta_length);
bool tee_session_close(uint32_t session, uint8_t *ta, uint32_t ta_length);
int tee_blob_file(const char *path, enum uio_rw rw, uint8_t *blob, uint32_t max, uint32_t *length);
uint64_t tee_wsm_table(uint64_t *table, const void *buffer, uint32_t length, uint64_t flags);
const char *tee_what(unsigned int which);
void tee_srpmb_give(void);
void tee_srpmb_tell(const char *when, bool again);

/* hakios.exynos_tee_keymaster.c: tee_probe=4, one test of Samsung's keymaster */
extern uint64_t tee_table_out[PTE_LEN / sizeof(uint64_t)];
extern uint64_t tee_table_in[PTE_LEN / sizeof(uint64_t)];
void tee_keymaster_test(void);

/* hakios.exynos_tee_reader.c: the fingerprint reader: power, clocks, the link to its application, its calibration */
extern struct tee_fp_known tee_fp_known;
void tee_fingerprint_round(void);
bool tee_bio_command(struct bio_link *link, const char *name, uint32_t command, uint32_t *code);
void tee_fp_calibration_keep(void);
bool tee_fp_line(void);
bool tee_fp_interrupt(uint32_t ms);
bool tee_bio_map_one(uint32_t session, uint8_t *buffer, uint32_t size, uint64_t *table, uint32_t *secure);
bool tee_fp_do_step(const char *name, uint32_t opcode, uint32_t timeout, bool *interrupt);
bool tee_bio_link_open(struct bio_link *link);
void tee_bio_link_free(struct bio_link *link, bool closed);
bool tee_fp_power(bool on);
bool tee_fp_prepare(struct bio_link *link);

/* hakios.exynos_tee_finger.c: a finger saved, kept, and recognised */
extern uint32_t tee_fp_refused;
extern bool tee_fp_sure;
extern uint32_t tee_fp_file_length;
extern int tee_fp_file_error;
bool tee_fp_look_no_more(struct bio_link *link);
enum fp_doing tee_fp_do(struct bio_link *link, enum fp_aim aim, uint32_t *code);
bool tee_fp_look(struct bio_link *link, enum fp_aim aim);
bool tee_fp_have(void);
bool tee_fp_finger_load(void);
enum fp_doing tee_fp_loop(struct bio_link *link, const char *name, uint32_t command, uint32_t *code);
void tee_fp_touch(struct bio_link *link);
void tee_fp_match(struct bio_link *link);
int tee_fp_finger_keep(uint32_t length);

/* hakios.exynos_tee_unlock.c: the lock screen: the saved finger unlocks (docs/fingerprint-unlock.md) */
void tee_fp_unlock(struct bio_link *link, uint64_t began);
void tee_unlock_tell(void);

/* hakios.exynos_tee_test.c: the test and the page in Settings: their steps, and the names under kern.hakios */
void tee_fpt_end(void);
void tee_fingerprint_reader(void);
bool tee_stages_fingerprint(void);
void tee_stages_end(void);
void tee_fpt_begin(uint32_t test);
void tee_stages_off(void);

static inline void
tee_put32(uint32_t offset, uint32_t value)
{
	*(volatile uint32_t *)(void *)(tee_mci() + offset) = value;
}

static inline uint32_t
tee_get32(uint32_t offset)
{
	return *(volatile uint32_t *)(void *)(tee_mci() + offset);
}

static inline void
tee_put64(uint32_t offset, uint64_t value)
{
	*(volatile uint64_t *)(void *)(tee_mci() + offset) = value;
}

#endif
