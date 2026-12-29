/*
 * The secure world's requests for the flash's RPMB unit: its reads are passed on, everything else is refused. Included by
 * hakios.exynos_tee_session.c only.
 *
 * The secure world keeps its rollback counters and the like in RPMB and cannot reach the flash itself: it writes a request
 * into a buffer the kernel gave it once, raises an interrupt, and the kernel does the transfer. Samsung's kernel does so
 * (drivers/scsi/scsi_srpmb.c and scsi_srpmb.h, GPL-2.0, read for facts), and gives the buffer when it finds the flash's units,
 * before the secure OS is started.
 *
 *   type 1, the write counter    one message to RPMB, one frame of answer
 *   type 3, a read               one message to RPMB, 1 to 64 frames of answer
 *   type 2, a WRITE              REFUSED, with the status Samsung's kernel gives while the phone goes to sleep (0x60C)
 *
 * The message is the secure world's own, passed on as it is, and so is the answer: RPMB signs it, and only the secure world
 * has the key. NOTHING IS EVER WRITTEN TO RPMB: the message's own kind is looked at here and again in the flash's driver, in
 * the memory the flash reads it from (ufshc_rpmb_read).
 *
 * The buffer is outside XNU's RAM and below 4 GB, as Android's is (a 32-bit DMA mask), and not cached, as Android's. It is the
 * secure world's until the phone restarts. The interrupt is not taken: its pending bit is polled and cleared.
 */
#ifndef _HAKIOS_EXYNOS_SRPMB_H_
#define _HAKIOS_EXYNOS_SRPMB_H_

#include "hakios.ufshc.h"

extern boolean_t pmap_valid_address(uint64_t addr);

#define SMC_SRPMB_WSM           0x82003811ull   /* x1: the buffer's physical address; x2: the interrupt's number at the GIC */
#define SRPMB_IRQ               492u            /* SPI 460 (the device tree's ufs-srpmb node) */
#define SRPMB_BUFFER            (24u + 32u * 1024u)
#define SRPMB_ASLEEP            0x60Cu          /* RPMB_FAIL_SUSPEND_STATUS */
#define SRPMB_IN_PROGRESS       0xDCDCu
#define SRPMB_PASSED            0xBABAu
#define SRPMB_COUNTER_LENGTH    0x601u          /* the errors, by what was asked and where it ended */
#define SRPMB_COUNTER_FAILED    0x602u
#define SRPMB_READ_LENGTH       0x608u
#define SRPMB_READ_FAILED       0x609u
#define SRPMB_FRAME             512u
#define SRPMB_FRAMES_MAX        64u
#define SRPMB_QUIET_LOOKS       20u             /* about a millisecond each */
#define SRPMB_KEPT              32u             /* requests whose words are kept for the log */

#define SRPMB_GICD_PA           (0x10100000ull + 0x1000)        /* the page of the pending words */
#define SRPMB_PENDING           (0x200u + SRPMB_IRQ / 32 * 4)
#define SRPMB_PENDING_CLEAR     (0x280u + SRPMB_IRQ / 32 * 4)
#define SRPMB_PENDING_BIT       (1u << (SRPMB_IRQ % 32))

_Static_assert(SRPMB_BUFFER <= EXYNOS9810_MEM_SIZE(SRPMB), "exynos_srpmb: the buffer is more than its memory");

/* the request's words, before its data */
enum { SRPMB_CMD, SRPMB_STATUS, SRPMB_TYPE, SRPMB_DATA_LEN, SRPMB_IN_LEN, SRPMB_OUT_LEN, SRPMB_WORDS };
enum { SRPMB_TYPE_COUNTER = 1, SRPMB_TYPE_WRITE, SRPMB_TYPE_READ };

/* a request, for the log. Of the messages only the kind and the result: the rest is the secure world's */
struct srpmb_request {
	uint32_t type, length, status;  /* as asked, and the status it was given */
	uint32_t kind;                  /* the message's */
	uint32_t answered, result;      /* the answer's kind and result; 0 with none */
	int error;                      /* the flash driver's */
	struct ufshc_rpmb_said said;    /* and what the flash said last */
};

static struct {
	volatile uint32_t *buffer;      /* the secure world's too once `given` */
	vm_offset_t gicd;
	bool tried, given;
	volatile uint32_t asked;        /* requests so far in this boot */
	uint32_t told;                  /* of them, those in the log */
	uint32_t last;                  /* the status last given */
	uint32_t looks;                 /* in a row, at a request that raised no interrupt */
	volatile uint32_t passed, refused, failed;
	struct srpmb_request kept[SRPMB_KEPT];
	uint32_t message[SRPMB_FRAME / 4], answer[SRPMB_FRAMES_MAX * SRPMB_FRAME / 4];
} srpmb;

/* An RPMB frame's last two 16-bit words, big-endian: its result and its kind */
static uint32_t
srpmb_half(const uint32_t *frame, uint32_t at)
{
	const uint8_t *b = (const uint8_t *)frame + at;

	return (uint32_t)b[0] << 8 | b[1];
}

static void
srpmb_status(uint32_t status)
{
	__asm__ volatile ("dsb sy" ::: "memory");       /* the answer is there before its status */
	srpmb.buffer[SRPMB_STATUS] = status;
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* The status for one request, which is done here if it is a read. The buffer's words are read once, into r. */
static uint32_t
srpmb_do(struct srpmb_request *r)
{
	volatile uint32_t *data = srpmb.buffer + SRPMB_WORDS;
	bool counter = r->type == SRPMB_TYPE_COUNTER;

	if (!counter && r->type != SRPMB_TYPE_READ) {
		return SRPMB_ASLEEP;
	}
	if (r->length < SRPMB_FRAME || r->length % SRPMB_FRAME != 0 || r->length > (counter ? 1 : SRPMB_FRAMES_MAX) * SRPMB_FRAME) {
		return counter ? SRPMB_COUNTER_LENGTH : SRPMB_READ_LENGTH;
	}
	for (uint32_t i = 0; i < SRPMB_FRAME / 4; i++) {
		srpmb.message[i] = data[i];
	}
	r->kind = srpmb_half(srpmb.message, 510);
	if (r->kind != (counter ? 2 : 4)) {
		return SRPMB_ASLEEP;    /* the message is not the read it was said to be */
	}
	srpmb_status(SRPMB_IN_PROGRESS);
	r->error = ufshc_rpmb_read((const uint8_t *)srpmb.message, (uint8_t *)srpmb.answer, r->length, &r->said);
	if (r->error != 0) {
		return counter ? SRPMB_COUNTER_FAILED : SRPMB_READ_FAILED;
	}
	r->result = srpmb_half(srpmb.answer, 508);
	r->answered = srpmb_half(srpmb.answer, 510);
	for (uint32_t i = 0; i < r->length / 4; i++) {
		data[i] = srpmb.answer[i];
	}
	return SRPMB_PASSED;
}

/* One look: a request is done or refused, and written down. Only the listening thread's. */
static bool
srpmb_look(void)
{
	volatile uint32_t *pending = (volatile uint32_t *)(srpmb.gicd + SRPMB_PENDING);
	bool raised = (*pending & SRPMB_PENDING_BIT) != 0;
	uint32_t asked = srpmb.asked;
	struct srpmb_request r = { 0 };

	__asm__ volatile ("dsb sy" ::: "memory");
	if (!raised) {
		/* should the interrupt not show: a kind of request whose status is not ours, and stays so while it may be being written */
		if (srpmb.buffer[SRPMB_TYPE] == 0 || srpmb.buffer[SRPMB_STATUS] == srpmb.last) {
			srpmb.looks = 0;
			return false;
		}
		if (++srpmb.looks < SRPMB_QUIET_LOOKS) {
			return false;
		}
	} else {
		*(volatile uint32_t *)(srpmb.gicd + SRPMB_PENDING_CLEAR) = SRPMB_PENDING_BIT;
		__asm__ volatile ("dsb sy" ::: "memory");
	}
	srpmb.looks = 0;
	r.type = srpmb.buffer[SRPMB_TYPE];
	r.length = srpmb.buffer[SRPMB_DATA_LEN];
	r.status = srpmb_do(&r);
	srpmb.last = r.status;
	srpmb_status(r.status);
	if (r.status == SRPMB_PASSED) {
		srpmb.passed++;
	} else if (r.status == SRPMB_ASLEEP) {
		srpmb.refused++;
	} else {
		srpmb.failed++;
	}
	if (asked < SRPMB_KEPT) {
		srpmb.kept[asked] = r;
	}
	__atomic_store_n(&srpmb.asked, asked + 1, __ATOMIC_RELEASE);
	return true;
}

static const char *
srpmb_kind(uint32_t type)
{
	return type == SRPMB_TYPE_COUNTER ? "the write counter" : type == SRPMB_TYPE_WRITE ? "a WRITE" :
	       type == SRPMB_TYPE_READ ? "a read" : "something unknown";
}

/* What was asked in this boot, all of it at each test, as the application's log begins anew with each. Only the test's thread's. */
static void
srpmb_tell(const char *when, bool all)
{
	uint32_t asked = __atomic_load_n(&srpmb.asked, __ATOMIC_ACQUIRE);

	for (uint32_t i = all ? 0 : srpmb.told; i < asked && i < SRPMB_KEPT; i++) {
		const struct srpmb_request *r = &srpmb.kept[i];

		if (r->status == SRPMB_PASSED) {
			tee_say("tee_probe: PROTECTED STORAGE: %s: request %u, %s, %u bytes: read, the flash's result %#x (answer %#x)\n", when,
			    i + 1, srpmb_kind(r->type), r->length, r->result, r->answered);
		} else if (r->status == SRPMB_ASLEEP) {
			tee_say("tee_probe: PROTECTED STORAGE: %s: request %u, %s (type %u, %u bytes, message %#x): REFUSED, nothing sent to the "
			    "flash\n", when, i + 1, srpmb_kind(r->type), r->type, r->length, r->kind);
		} else {
			tee_say("tee_probe: PROTECTED STORAGE: %s: request %u, %s, %u bytes: it did not work, status %#x, error %d\n", when,
			    i + 1, srpmb_kind(r->type), r->length, r->status, r->error);
			if (r->error != 0) {
				const uint8_t *b = r->said.response;

				tee_say("tee_probe: PROTECTED STORAGE: the flash, to command %#x, try %u: controller %#x, sense %x/%02x/%02x, "
				    "response %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
				    r->said.command, r->said.tries, r->said.ocs, r->said.key, r->said.asc, r->said.ascq, b[0], b[1], b[2],
				    b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
			}
		}
	}
	srpmb.told = asked;
}

/* Why Samsung's newest file was called too old, as far as the storage tells */
static const char *
srpmb_why(void)
{
	return srpmb.asked == 0 ? "it refused Samsung's newest file as too old, so the cause is something else" :
	       srpmb.failed != 0 ? "its protected storage could not be read, and it called Samsung's newest file too old" :
	       srpmb.refused != 0 ? "it asked to write its protected storage, was refused, and called Samsung's newest file too old" :
	       "it read its protected storage and still called Samsung's newest file too old";
}

/* Gives the buffer, once a boot, before the secure OS is started. On core 0, watched. */
static void
srpmb_give(void)
{
	uint64_t answer[4];

	if (srpmb.tried) {
		return;
	}
	srpmb.tried = true;
	if (pmap_valid_address(EXYNOS9810_MEM_SRPMB_PA) || pmap_valid_address(EXYNOS9810_MEM_SRPMB_END - 1)) {
		tee_say("tee_probe: PROTECTED STORAGE: its memory is XNU's: no buffer given\n");
		return;
	}
	srpmb.gicd = ml_io_map(SRPMB_GICD_PA, 0x1000);
	srpmb.buffer = (volatile uint32_t *)hakios_physmap_wc(EXYNOS9810_MEM_SRPMB_PA, EXYNOS9810_MEM_SIZE(SRPMB));
	if (srpmb.gicd == 0 || srpmb.buffer == NULL) {
		tee_say("tee_probe: PROTECTED STORAGE: its memory could not be mapped: no buffer given\n");
		return;
	}
	for (uint32_t i = 0; i < SRPMB_BUFFER / 4; i++) {
		srpmb.buffer[i] = 0;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	if (!tee_call("SRPMB_WSM", SMC_SRPMB_WSM, EXYNOS9810_MEM_SRPMB_PA, SRPMB_IRQ, 0, answer, NULL)) {
		return;
	}
	if (answer[0] != 0) {
		tee_say("tee_probe: PROTECTED STORAGE: the buffer was not taken (%#llx)\n", answer[0]);
		return;
	}
	__atomic_store_n(&srpmb.given, true, __ATOMIC_RELEASE);
	tee_say("tee_probe: PROTECTED STORAGE: the buffer was taken; its reads are passed on, its writes refused\n");
}

#endif /* _HAKIOS_EXYNOS_SRPMB_H_ */
