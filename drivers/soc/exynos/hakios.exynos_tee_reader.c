#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_tee_reader.c: the fingerprint reader: power, clocks, the link to its application, its calibration. Part of hakios.exynos_tee.c,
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
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_tee_priv.h"
#include "hakios.pcal6524.h"

/* Runs with the secure OS initialised, on core 0: the fingerprint reader's driver and application, opened and closed. */
void
tee_fingerprint_round(void)
{
	uint8_t *driver = NULL, *ta = NULL;
	uint32_t driver_length = 0, ta_length = 0, payload, driver_session, session;
	bool said;

	driver_session = tee_session_open(TA_FP_DRIVER, 0, &driver, &driver_length);
	if (driver_session == 0) {
		tee_say("tee_probe: FINGERPRINT: its secure driver was NOT opened: the reader cannot be used this way as it is\n");
		return;
	}
	session = tee_session_open(TA_FP, 1, &ta, &ta_length);
	if (session == 0) {
		tee_say("tee_probe: FINGERPRINT: the driver opened, its application did NOT: the result above says why\n");
	} else {
		/* no command: only time to start, and whether it gives up by itself (an exit comes as a notification) */
		said = tee_wait_notification(session, &payload);
		if (said) {
			tee_say("tee_probe: FINGERPRINT: the application opened and then said %#x (an exit code) without being asked\n", payload);
		} else {
			tee_say("tee_probe: FINGERPRINT: THE DRIVER AND THE APPLICATION BOTH RUN\n");
		}
		tee_session_close(session, ta, ta_length);
	}
	tee_session_close(driver_session, driver, driver_length);
}

/*
 * tee_probe=6: the reader's power, clocks and interrupt pin. Everything found is put back by fp_power(false).
 */
#define FP_ALIVE_PA             EXYNOS_GPIO_ALIVE_PA
#define FP_GPA1                 0x040u          /* CON, +4 DAT, +8 PUD, +0xc DRV: written through hakios.exynos_gpio.h only */
#define FP_GPA1_PA              (FP_ALIVE_PA + FP_GPA1)
#define FP_GPA1_EINT_CON        0x704u          /* four bits a pin, 2 a falling edge */
#define FP_GPA1_EINT_PEND       0xA04u          /* a bit a pin, cleared by writing it */
#define FP_IRQ_PIN              3u
#define FP_CMGP_GPIO_PA         0x14220000UL
#define FP_GPM43                0x260u          /* pin 0: the supply */
#define FP_GPM43_PA             (FP_CMGP_GPIO_PA + FP_GPM43)
#define FP_RESET_BIT            6u              /* PCAL6524, port 0 */
#define FP_CMU_PA               EXYNOS_CMU_PERIC0_PA
#define FP_CMU_DIV              0x1804u
#define FP_CMU_DIV_BUSY         (1u << 16)
#define FP_CMU_DIV_MASK         0x7fu
#define FP_CMU_DIV_RATIO        7u              /* 400 MHz / 8 = 50 MHz */
#define FP_CMU_DIV_SLOW         24u             /* 400 MHz / 25 = 16 MHz */
#define FP_CMU_QCH              0x3020u
#define FP_CMU_GATE             ((1u << 20) | (1u << 21))       /* by hand, on */
#define MC_FC_FP_CS_SET         0x83000027ull
#define FP_COMMAND_S            90u             /* and in all */
#define FP_CALIBRATION_FILE     "/private/var/hakios-fp-calibration"

static const uint16_t fp_gates[] = { 0x200C, 0x2054, 0x20AC, 0x20B0 };  /* USI00: GATE_CLK, RSTNSYNC, IPCLK, PCLK */
#define FP_GATES                (sizeof(fp_gates) / sizeof(fp_gates[0]))
static vm_offset_t fp_alive, fp_cmgp, fp_cmu;
static uint32_t fp_gates_found[FP_GATES], fp_qch_found, fp_div_found, fp_irq_type_found;
static bool fp_on;

static inline uint32_t
reg_get(vm_offset_t base, uint32_t offset)
{
	return *(volatile uint32_t *)(base + offset);
}

static inline void
reg_put(vm_offset_t base, uint32_t offset, uint32_t value)
{
	*(volatile uint32_t *)(base + offset) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* what the interrupt pin answers to: not one of its bank's registers, so not hakios.exynos_gpio.h's */
static void
fp_irq_type(uint32_t type)
{
	reg_put(fp_alive, FP_GPA1_EINT_CON,
	    (reg_get(fp_alive, FP_GPA1_EINT_CON) & ~(0xfu << (4 * FP_IRQ_PIN))) | (type << (4 * FP_IRQ_PIN)));
}

static void
fp_clock_divider(uint32_t ratio)
{
	reg_put(fp_cmu, FP_CMU_DIV, (reg_get(fp_cmu, FP_CMU_DIV) & ~FP_CMU_DIV_MASK) | ratio);
	for (int i = 0; i < 1000 && (reg_get(fp_cmu, FP_CMU_DIV) & FP_CMU_DIV_BUSY) != 0; i++) {
		delay(1);
	}
}

static bool
fp_supply(bool on)
{
	return hakios_exynos_gpio_out(FP_GPM43_PA, 0, on) &&
	       hakios_exynos_gpio_pull(FP_GPM43_PA, 0, 1);      /* the pull-down of its device tree node */
}

static bool
fp_reader_on(void)
{
	if (!fp_supply(true)) {
		return false;
	}
	delay(1100);
	if (!hakios_pcal6524_p0(FP_RESET_BIT, true)) {
		(void)fp_supply(false);
		return false;
	}
	IOSleep(10);
	return true;
}

static void
fp_reader_off(void)
{
	uint64_t answer[4];

	(void)tee_call("FP_CS_SET", MC_FC_FP_CS_SET, 0, 0, 0, answer, NULL);
	if (!hakios_pcal6524_p0(FP_RESET_BIT, false)) {
		tee_say("tee_probe: FINGERPRINT: its reset pin could not be set low\n");
	}
	(void)fp_supply(false);
}

bool
tee_fp_power(bool on)
{
	if (on == fp_on) {
		return true;
	}
	if (on) {
		if (fp_alive == 0) {
			fp_alive = ml_io_map(FP_ALIVE_PA, 0x1000);
			fp_cmgp = ml_io_map(FP_CMGP_GPIO_PA, 0x1000);
			fp_cmu = ml_io_map(FP_CMU_PA, 0x4000);
		}
		if (fp_alive == 0 || fp_cmgp == 0 || fp_cmu == 0) {
			tee_say("tee_probe: FINGERPRINT: a register block could not be mapped\n");
			return false;
		}
		/* the reset pin first, held low: with no answer from its chip nothing else is touched */
		if (!hakios_pcal6524_p0(FP_RESET_BIT, false)) {
			tee_say("tee_probe: FINGERPRINT: the chip that holds the reader's reset pin does not answer: not powered\n");
			return false;
		}
		for (unsigned int i = 0; i < FP_GATES; i++) {
			fp_gates_found[i] = reg_get(fp_cmu, fp_gates[i]);
		}
		fp_qch_found = reg_get(fp_cmu, FP_CMU_QCH);
		fp_div_found = reg_get(fp_cmu, FP_CMU_DIV);
		fp_irq_type_found = (reg_get(fp_alive, FP_GPA1_EINT_CON) >> (4 * FP_IRQ_PIN)) & 0xf;
		tee_say("tee_probe: FINGERPRINT: found: gates %#x %#x %#x %#x, Q-channel %#x, divider %#x, interrupt pin %#x level %u, "
		    "supply pin %#x level %u\n", fp_gates_found[0], fp_gates_found[1], fp_gates_found[2], fp_gates_found[3], fp_qch_found,
		    fp_div_found, (reg_get(fp_alive, FP_GPA1) >> (4 * FP_IRQ_PIN)) & 0xf, (reg_get(fp_alive, FP_GPA1 + 4) >> FP_IRQ_PIN) & 1,
		    reg_get(fp_cmgp, FP_GPM43) & 0xf, reg_get(fp_cmgp, FP_GPM43 + 4) & 1);
		for (unsigned int i = 0; i < FP_GATES; i++) {
			reg_put(fp_cmu, fp_gates[i], fp_gates_found[i] | FP_CMU_GATE);
		}
		reg_put(fp_cmu, FP_CMU_QCH, fp_qch_found | 3);
		fp_clock_divider(FP_CMU_DIV_RATIO);
		(void)hakios_exynos_gpio_in(FP_GPA1_PA, FP_IRQ_PIN);
		(void)hakios_exynos_gpio_pull(FP_GPA1_PA, FP_IRQ_PIN, 0);
		fp_on = true;
		if (!fp_reader_on()) {
			tee_say("tee_probe: FINGERPRINT: the reader's supply or its reset pin could not be set high\n");
			(void)tee_fp_power(false);
			return false;
		}
		tee_say("tee_probe: FINGERPRINT: powered: divider %#x, interrupt pin's level %u\n", reg_get(fp_cmu, FP_CMU_DIV),
		    (reg_get(fp_alive, FP_GPA1 + 4) >> FP_IRQ_PIN) & 1);
		return true;
	}
	fp_reader_off();
	(void)hakios_exynos_gpio_in(FP_GPA1_PA, FP_IRQ_PIN);
	(void)hakios_exynos_gpio_pull(FP_GPA1_PA, FP_IRQ_PIN, 1);
	fp_irq_type(fp_irq_type_found);
	fp_clock_divider(fp_div_found & FP_CMU_DIV_MASK);
	reg_put(fp_cmu, FP_CMU_QCH, fp_qch_found);
	for (unsigned int i = FP_GATES; i-- > 0;) {
		reg_put(fp_cmu, fp_gates[i], fp_gates_found[i]);
	}
	fp_on = false;
	tee_say("tee_probe: FINGERPRINT: the reader is off again\n");
	return true;
}

/*
 * The reader's interrupt, polled for ms: its latch or its level, as the line may only pulse. Its line is low while it has something
 * to say (Android asks for IRQF_TRIGGER_LOW) and high at rest. Its GIC interrupt is not used, so its mask is left as it is.
 */
bool
tee_fp_interrupt(uint32_t ms)
{
	uint64_t span, deadline;
	bool seen = false;

	nanoseconds_to_absolutetime((uint64_t)ms * NSEC_PER_MSEC, &span);
	deadline = mach_absolute_time() + span;
	fp_irq_type(2);
	(void)hakios_exynos_gpio_function(FP_GPA1_PA, FP_IRQ_PIN, 0xf);
	delay(10);
	reg_put(fp_alive, FP_GPA1_EINT_PEND, 1u << FP_IRQ_PIN);     /* what the change itself may have latched */
	do {
		seen = ((reg_get(fp_alive, FP_GPA1_EINT_PEND) | ~reg_get(fp_alive, FP_GPA1 + 4)) >> FP_IRQ_PIN) & 1;
		if (!seen) {
			IOSleep(tee_unlock.rests ? 8 : 1);
		}
	} while (!seen && mach_absolute_time() < deadline);
	(void)hakios_exynos_gpio_in(FP_GPA1_PA, FP_IRQ_PIN);
	reg_put(fp_alive, FP_GPA1_EINT_PEND, 1u << FP_IRQ_PIN);
	return seen;
}

bool
tee_bio_map_one(uint32_t session, uint8_t *buffer, uint32_t size, uint64_t *table, uint32_t *secure)
{
	uint32_t result = 0;
	uint64_t pa = tee_wsm_table(table, buffer, size, PTE_RW);

	if (pa == 0) {
		return false;
	}
	tee_message_clear();
	tee_put32(MCI_MESSAGE + 4, session);
	tee_put32(MCI_MESSAGE + 8, WSM_L2);
	tee_put64(MCI_MESSAGE + 16, pa);
	tee_put32(MCI_MESSAGE + 24, size);
	if (!tee_mcp_command("MAP", MCP_MAP, &result) || result != 0) {
		return false;
	}
	*secure = tee_get32(MCI_MESSAGE + 8);
	return *secure != 0;
}

bool
tee_bio_link_open(struct bio_link *link)
{
	link->request = IOMallocAligned(link->size, PTE_LEN);
	link->answer = IOMallocAligned(link->size, PTE_LEN);
	if (link->request == NULL || link->answer == NULL) {
		tee_say("tee_probe: %s: no memory for its buffers\n", link->who);
		return false;
	}
	bzero(link->request, link->size);
	bzero(link->answer, link->size);
	if (!tee_bio_map_one(link->session, link->request, link->size, tee_table_in, &link->request_secure) ||
	    !tee_bio_map_one(link->session, link->answer, link->size, tee_table_out, &link->answer_secure)) {
		tee_say("tee_probe: %s: its buffers could NOT be mapped\n", link->who);
		return false;
	}
	tee_say("tee_probe: %s: its buffers are at secure %#x and %#x\n", link->who, link->request_secure, link->answer_secure);
	return true;
}

/* After the session is closed for certain. Otherwise the buffers stay: the secure OS may still have them. */
void
tee_bio_link_free(struct bio_link *link, bool closed)
{
	if (closed && link->request != NULL) {
		bzero(link->request, link->size);
		IOFreeAligned(link->request, link->size);
	}
	if (closed && link->answer != NULL) {
		bzero(link->answer, link->size);
		IOFreeAligned(link->answer, link->size);
	}
	link->request = link->answer = NULL;
}

/* The request is in the buffer. False: no answer. *code: what the application returned, 0 ok. */
bool
tee_bio_command(struct bio_link *link, const char *name, uint32_t command, uint32_t *code)
{
	uint64_t answer[4], usual[4] = { 0 };    /* such an answer is not logged each time */
	uint32_t payload = 0;

	*code = ~0u;
	if (link->lost) {
		return false;
	}
	bzero(link->answer, link->size);
	if (link->room != 0) {
		bio_put32(link->answer, FP_CONTROL_OUT_LENGTH, link->room);
		link->room = 0;
	}
	bio_tci(tee_tci[link->slot], command, link->request_secure, link->answer_secure);
	tee_time_now();
	__asm__ volatile ("dsb sy" ::: "memory");
	if (!tee_notify(link->session, 0) || !tee_call(name, MC_SMC_N_SIQ, 0, 0, 0, answer, usual) || answer[1] != 0 ||
	    !tee_wait_notification(link->session, &payload)) {
		tee_say("tee_probe: %s: %s: NO ANSWER\n", link->who, name);
		tee_lost();
		link->lost = true;
		return false;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	if (payload != 0) {
		tee_say("tee_probe: %s: %s: the application has EXITED, code %#x\n", link->who, name, payload);
		link->lost = true;
		return false;
	}
	if (!bio_answered(tee_tci[link->slot], command, code)) {
		tee_say("tee_probe: %s: %s: the answer is not to this command (%#x)\n", link->who, name,
		    bio_get32(tee_tci[link->slot], BIO_TCI_ANSWERED));
		return false;
	}
	return true;
}

/* What the answer's opcode asks for, before the same command goes again. False: stop. *interrupt: it came, if it was waited for. */
bool
tee_fp_do_step(const char *name, uint32_t opcode, uint32_t timeout, bool *interrupt)
{
	uint32_t ms;
	enum fp_step step = fp_step_of(opcode, timeout, &ms);

	switch (step) {
	case FP_STEP_WAIT:
		*interrupt = ms != 0 && tee_fp_interrupt(ms);
		if (*interrupt || ms != FP_LIFT_ASK_MS) {       /* not each time it is asked whether the finger is gone */
			tee_say("tee_probe: FINGERPRINT: %s: opcode %#x: the reader's interrupt %s within %u ms\n", name, opcode,
			    *interrupt ? "came" : "did not come", ms);
		}
		return true;
	case FP_STEP_SLEEP:
		IOSleep(ms);
		return true;
	case FP_STEP_RESET:
		return hakios_pcal6524_p0(FP_RESET_BIT, false) && (delay(1050), hakios_pcal6524_p0(FP_RESET_BIT, true));
	case FP_STEP_POWER:
		fp_reader_off();
		IOSleep(20);
		return fp_reader_on();
	case FP_STEP_SLOW:
	case FP_STEP_FAST:              /* the secure world is not using the SPI now: it waits for the next command */
		fp_clock_divider(step == FP_STEP_SLOW ? FP_CMU_DIV_SLOW : FP_CMU_DIV_RATIO);
		return true;
	case FP_STEP_GO_ON:
		return true;
	case FP_STEP_DONE:
	case FP_STEP_UNKNOWN:
	default:
		tee_say("tee_probe: FINGERPRINT: %s: opcode %#x is not one known here: stopping\n", name, opcode);
		return false;
	}
}

/*
 * The reader's calibration, made with no finger on it and sealed by the application, which takes it back in later tests instead of
 * making a new one. A new one is kept only once the reader was quiet with it, so not one made under a finger.
 */
struct tee_fp_known tee_fp_known;

static void
fp_calibration_load(void)
{
	static bool looked;
	uint32_t length = 0;

	/* (the lock screen looks again: a test forgets it in memory when a finger was in its way, and it makes no new one) */
	if (tee_fp_known.length != 0 || (looked && !tee_unlock.busy)) {
		return;
	}
	looked = true;
	if (tee_blob_file(FP_CALIBRATION_FILE, UIO_READ, tee_fp_known.data, sizeof(tee_fp_known.data), &length) == 0) {
		tee_fp_known.length = fp_sealed(tee_fp_known.data, length, sizeof(tee_fp_known.data));
		tee_fp_known.kept = tee_fp_known.length != 0;
	}
}

void
tee_fp_calibration_keep(void)
{
	int error;

	if (tee_fp_known.length == 0 || tee_fp_known.kept) {
		return;
	}
	tee_fp_known.kept = true;
	error = tee_blob_file(FP_CALIBRATION_FILE, UIO_WRITE, tee_fp_known.data, sizeof(tee_fp_known.data), &tee_fp_known.length);
	tee_say("tee_probe: FINGERPRINT: the no-finger calibration is kept for the next tests (its file: %d)\n", error);
}

/* prepare, until it says done: the reader started, and calibrated by the application unless `known` is a calibration of before */
static bool
fp_prepare_with(struct bio_link *link, bool known, uint32_t *code)
{
	uint32_t first = known ? FP_FIRST_SAVED : FP_FIRST_FRESH, opcode = first, timeout, next, made;
	uint64_t span, deadline;
	bool interrupt = false;

	nanoseconds_to_absolutetime((uint64_t)FP_COMMAND_S * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (unsigned int round = 1; round <= FP_ROUNDS && mach_absolute_time() < deadline && !tee_fpt_stop; round++) {
		fp_request(link->request, FP_PREPARE_BYTES, FP_CMD_PREPARE, opcode);
		if (known) {
			memcpy(link->request + FP_CALIBRATION, tee_fp_known.data, tee_fp_known.length);
			bio_put32(link->request, FP_CALIBRATION_LEN, tee_fp_known.length);
		}
		if (!tee_bio_command(link, "prepare", FP_CMD_PREPARE, code)) {
			return false;
		}
		next = bio_get32(link->answer, 0);
		timeout = bio_get32(link->answer, 8);
		tee_say("tee_probe: FINGERPRINT: prepare %u: sent opcode %#x; returned %#x, opcode %#x, timeout %u ms\n", round, opcode, *code,
		    next, timeout);
		if (*code != 0) {
			tee_say("tee_probe: FINGERPRINT: prepare FAILED with %#x%s\n", *code,
			    *code == FP_RET_READER_FAILED ? " (the application says the reader does not work)" :
			    *code == FP_RET_CALIBRATION_HMAC ? " (the calibration is not one it made)" : "");
			return false;
		}
		if (next == 0) {
			made = fp_calibration(link->answer);
			tee_say("tee_probe: FINGERPRINT: THE READER IS PREPARED (%s calibration: %u bytes)\n", known ? "with the kept" : "its new",
			    known ? tee_fp_known.length : made);
			if (!known && made != 0) {
				memcpy(tee_fp_known.data, link->answer + FP_CALIBRATION, made);
				tee_fp_known.length = made;
				tee_fp_known.kept = false;
			}
			return true;
		}
		if (!tee_fp_do_step("prepare", next, timeout, &interrupt)) {
			return false;
		}
		opcode = fp_prepare_next(next, first);
	}
	tee_say("tee_probe: FINGERPRINT: prepare did not finish in %u rounds or %u s\n", FP_ROUNDS, FP_COMMAND_S);
	return false;
}

bool
tee_fp_prepare(struct bio_link *link)
{
	uint32_t code = 0;

	fp_calibration_load();
	if (tee_fp_known.length != 0) {
		if (fp_prepare_with(link, true, &code)) {
			return true;
		}
		if (link->lost || tee_fpt_stop || tee_unlock.busy || tee_fpt.test == FPTEST_MATCH) {
			return false;
		}
		tee_say("tee_probe: FINGERPRINT: the kept calibration did not do: a new one is made\n");
		tee_fp_known.length = 0;
		fp_reader_off();
		IOSleep(20);
		if (!fp_reader_on()) {
			return false;
		}
	}
	if (tee_unlock.busy || tee_fpt.test == FPTEST_MATCH) {
		tee_say("tee_probe: FINGERPRINT: no calibration is kept, and a finger may be on the reader: none is made now\n");
		return false;
	}
	if (!fp_prepare_with(link, false, &code)) {
		tee_fpt.code = code == ~0u ? 0 : code;
		return false;
	}
	return true;
}

bool
tee_fp_line(void)
{
	return (reg_get(fp_alive, FP_GPA1 + 4) >> FP_IRQ_PIN) & 1;
}
