// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/wave6/hakios.wave6_cmd.h: talking to the firmware inside a Wave6 video codec: a command and its answer,
 * the start, the sleep, what the block says it is, and the interrupts. Plain C over a few callbacks, run on a computer
 * against a model (tools/wave6-cmd-test.sh). Where the numbers are from: hakios.wave6_regs.h.
 *
 * A command: its arguments in the registers from 0x204 on, whose it is in W6_INSTANCE, W6_CMD_BUSY set, the command's
 * bit in W6_COMMAND, the request. The firmware clears W6_CMD_BUSY when it has taken it (that is not when it is done),
 * with 1 in W6_RET_SUCCESS or the reason in W6_RET_FAIL_REASON. The long ones (a header, a picture, the encoder's
 * parameters) are done with an interrupt, and their result is then asked for with a W6_CMD_QUERY.
 *
 * What the start needs is not here: the firmware has to be in memory where the block's processor sees address 0, and
 * nothing in this kernel can put it there on a Pixel 10 yet (docs/ios27/VIDEO-LGA.md).
 */
#ifndef HAKIOS_WAVE6_CMD_H
#define HAKIOS_WAVE6_CMD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.vcodec.h"
#include "hakios.wave6_regs.h"

#define W6_POLL_US              10u
#define W6_POLL_MAX             30000u          /* 300 ms for a command to be taken, as both public drivers allow at least */
#define W6_WAIT_MS              3000u           /* for an interrupt: a picture is milliseconds, a lost one is for ever */
#define W6_SLEEP_TRIES          4u

struct wave6_io {
	void *ctx;
	uint32_t (*rd)(void *ctx, uint32_t reg);
	void (*wr)(void *ctx, uint32_t reg, uint32_t value);
	void (*nap)(void *ctx, uint32_t us);
	/*
	 * Sleep until the interrupt handler has seen `reason` for this instance (W6_ANY: whichever), and forget it; the
	 * reasons seen, 0 when `ms` went by. The handler is wave6_interrupt() below.
	 */
	uint32_t (*wait)(void *ctx, uint32_t reason, uint32_t instance, uint32_t ms);
	void (*say)(void *ctx, const char *text);
};
#define W6_ANY                  0xffffffffu

/* what differs from one Wave6 to the next; `sized`: the work areas are known for this core, not guessed from its siblings */
struct wave6_chip {
	const char *name;
	uint32_t work_dec, work_enc;    /* an instance's work area */
	uint32_t temp;                  /* the block's one scratch area */
	uint32_t firmware_max;
	uint32_t instances;
	bool sized;
	const struct vcodec_caps *caps;
};

struct wave6_info {
	char product[5];
	uint32_t version, firmware, revision, date;
	uint32_t std0, std1, feature;
};

enum wave6_state { W6_OFF = 0, W6_AWAKE, W6_ASLEEP, W6_DEAD };

struct wave6_block {
	struct wave6_io io;
	const struct wave6_chip *chip;
	enum wave6_state state;
	uint64_t temp_at;
	struct wave6_info info;
	uint32_t why;                   /* W6_RET_FAIL_REASON of the last command refused */
};

/* what the firmware's reason means, for the log */
static inline const char *
wave6_why(uint32_t why)
{
	static const struct { uint32_t bit; const char *text; } known[] = {
		{ W6_WHY_WATCHDOG, "the block's own watchdog" }, { W6_WHY_TIMEOUT, "the firmware gave up waiting" },
		{ W6_WHY_BUS, "a bus error" }, { W6_WHY_NO_ACCESS, "an instruction it may not fetch" },
		{ W6_WHY_PRIVILEGE, "a privilege violation" }, { W6_WHY_DATA_ACCESS, "data it may not reach" },
		{ W6_WHY_MEMORY, "the scratch memory is too small" }, { W6_WHY_PROFILE, "a profile it does not have" },
		{ W6_WHY_NOT_SUPPORTED, "a stream it does not support" }, { W6_WHY_CODEC, "a codec it does not have" },
		{ W6_WHY_COMMAND, "a command it does not have" }, { W6_WHY_QUERY, "a question it does not have" },
		{ W6_WHY_RUNNING, "still running" }, { W6_WHY_NOT_READY, "no result yet" }, { W6_WHY_QUEUE, "its queue is full" },
	};

	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		if (why & known[i].bit) {
			return known[i].text;
		}
	}
	return why == 0 ? "no reason given" : "a reason with no name here";
}

static inline void
wave6_say(const struct wave6_block *b, const char *text)
{
	if (b->io.say != NULL) {
		b->io.say(b->io.ctx, text);
	}
}

static inline uint32_t
wave6_rd(const struct wave6_block *b, uint32_t reg)
{
	return b->io.rd(b->io.ctx, reg);
}

static inline void
wave6_wr(const struct wave6_block *b, uint32_t reg, uint32_t value)
{
	b->io.wr(b->io.ctx, reg, value);
}

static inline bool
wave6_settle(const struct wave6_block *b, uint32_t reg)
{
	for (uint32_t i = 0; i < W6_POLL_MAX; i++) {
		if (wave6_rd(b, reg) == 0) {
			return true;
		}
		b->io.nap(b->io.ctx, W6_POLL_US);
	}
	return false;
}

/* whether the last command was taken: VCODEC_OK, VCODEC_E_STREAM (refused, b->why), VCODEC_E_DEAD */
static inline int
wave6_taken(struct wave6_block *b)
{
	if (!wave6_settle(b, W6_CMD_BUSY)) {
		b->state = W6_DEAD;
		wave6_say(b, "a command was not taken");
		return VCODEC_E_DEAD;
	}
	if (wave6_rd(b, W6_RET_SUCCESS) != 1) {
		b->why = wave6_rd(b, W6_RET_FAIL_REASON);
		return VCODEC_E_STREAM;
	}
	b->why = 0;
	return VCODEC_OK;
}

/* one command of an instance (CREATE has none yet: 0). Its arguments are in their registers already. */
static inline int
wave6_send(struct wave6_block *b, uint32_t std, uint32_t instance, uint32_t cmd)
{
	if (b->state != W6_AWAKE) {
		return b->state == W6_DEAD ? VCODEC_E_DEAD : VCODEC_E_STATE;
	}
	wave6_wr(b, W6_INSTANCE, std << 16 | (instance & 0xffff));
	wave6_wr(b, W6_CMD_BUSY, 1);
	wave6_wr(b, W6_COMMAND, cmd);
	wave6_wr(b, W6_HOST_INT_REQ, 1);
	return wave6_taken(b);
}

/* the end of a long command: VCODEC_OK, or the block is dead */
static inline int
wave6_wait(struct wave6_block *b, uint32_t reason, uint32_t instance)
{
	if (b->io.wait(b->io.ctx, reason, instance, W6_WAIT_MS) == 0) {
		b->state = W6_DEAD;
		wave6_say(b, "no interrupt came for a command that was taken");
		return VCODEC_E_DEAD;
	}
	return VCODEC_OK;
}

static inline int
wave6_query(struct wave6_block *b, uint32_t std, uint32_t instance, uint32_t question)
{
	wave6_wr(b, W6_OPTION, question);
	return wave6_send(b, std, instance, W6_CMD_QUERY);
}

/* ---- the interrupt handler's part ---- */

/* read and acknowledge: the reasons, and for which instances (bit i). 0: the line was not this block's. */
static inline uint32_t
wave6_interrupt(const struct wave6_io *io, uint32_t *instances)
{
	uint32_t reason = io->rd(io->ctx, W6_VINT_REASON);

	*instances = 0;
	if (reason == 0) {
		return 0;
	}
	*instances = io->rd(io->ctx, W6_CMD_DONE_INST);
	io->wr(io->ctx, W6_VINT_REASON_CLR, reason);
	io->wr(io->ctx, W6_VINT_CLEAR, 1);
	return reason;
}

/* ---- the block as a whole ---- */

/* INIT and WAKEUP start the block's processor, so there is nobody to request anything of */
static inline int
wave6_boot(struct wave6_block *b, uint32_t cmd)
{
	uint32_t want = W6_INT_INIT | W6_INT_WAKEUP | W6_INT_SLEEP | W6_INT_INIT_SEQ | W6_INT_PICTURE | W6_INT_ENC_SET_PARAM |
	    W6_INT_STREAM | W6_INT_SLEEP_DONE | W6_INT_SLEEP_IDLE;

	wave6_wr(b, W6_VINT_ENABLE, want);
	wave6_wr(b, W6_OPTION, 0);
	wave6_wr(b, W6_CMD_BUSY, 1);
	wave6_wr(b, W6_COMMAND, cmd);
	wave6_wr(b, W6_CORE_START, 1);
	if (wave6_taken(b) != VCODEC_OK) {
		b->state = W6_DEAD;             /* a processor that did not come up is not asked anything more */
		return VCODEC_E_DEAD;
	}
	b->state = W6_AWAKE;
	return VCODEC_OK;
}

/* what the block says it is; VCODEC_E_NOTSUP when that is not a Wave6 */
static inline int
wave6_identify(struct wave6_block *b)
{
	struct wave6_info *i = &b->info;
	uint32_t name;
	int e;

	if ((e = wave6_query(b, 0, 0, W6_QUERY_INFO)) != VCODEC_OK) {
		return e;
	}
	name = wave6_rd(b, W6_INFO_PRODUCT);
	for (uint32_t n = 0; n < 4; n++) {
		char c = (char)(name >> (24 - 8 * n));

		i->product[n] = c >= 0x20 && c < 0x7f ? c : '?';
	}
	i->product[4] = 0;
	i->version = wave6_rd(b, W6_INFO_VERSION);
	i->firmware = wave6_rd(b, W6_INFO_FW_VERSION);
	i->revision = wave6_rd(b, W6_INFO_REVISION);
	i->date = wave6_rd(b, W6_INFO_DATE);
	i->std0 = wave6_rd(b, W6_INFO_STD0);
	i->std1 = wave6_rd(b, W6_INFO_STD1);
	i->feature = wave6_rd(b, W6_INFO_FEATURE);
	return (i->version >> 12) == 6 ? VCODEC_OK : VCODEC_E_NOTSUP;
}

/* start a block whose firmware is where its processor looks for it */
static inline int
wave6_init(struct wave6_block *b, const struct wave6_io *io, const struct wave6_chip *chip, uint64_t temp_at)
{
	struct wave6_block zero = { .state = W6_OFF };
	int e;

	if (b->state != W6_OFF && b->state != W6_DEAD) {
		return VCODEC_E_STATE;
	}
	if ((temp_at & 4095) != 0 || temp_at == 0) {
		return VCODEC_E_ARG;
	}
	*b = zero;
	b->io = *io;
	b->chip = chip;
	b->temp_at = temp_at;
	if ((e = wave6_boot(b, W6_CMD_INIT)) != VCODEC_OK) {
		return e;
	}
	return wave6_identify(b);
}

/*
 * Before the block's power goes: its firmware saves what it knows. The first SLEEP is refused as "still running" while
 * something is, and the interrupt says when to ask again. VCODEC_E_BUSY: it would not, and is as awake as it was.
 */
static inline int
wave6_sleep(struct wave6_block *b)
{
	int e = VCODEC_E_STATE;

	for (uint32_t i = 0; i < W6_SLEEP_TRIES; i++) {
		e = wave6_send(b, 0, 0, W6_CMD_SLEEP);
		if (e == VCODEC_OK) {
			if (!wave6_settle(b, W6_VPU_BUSY)) {
				b->state = W6_DEAD;
				return VCODEC_E_DEAD;
			}
			b->state = W6_ASLEEP;
			return VCODEC_OK;
		}
		if (e != VCODEC_E_STREAM) {
			return e;
		}
		if (!(b->why & W6_WHY_RUNNING)) {
			return VCODEC_E_BROKEN;
		}
		(void)b->io.wait(b->io.ctx, W6_INT_SLEEP_IDLE, W6_ANY, W6_WAIT_MS);
	}
	return VCODEC_E_BUSY;
}

static inline int
wave6_wake(struct wave6_block *b)
{
	if (b->state != W6_ASLEEP) {
		return b->state == W6_DEAD ? VCODEC_E_DEAD : VCODEC_E_STATE;
	}
	return wave6_boot(b, W6_CMD_WAKEUP);
}

/* whether this very core, by its own word, codes this. A core that says nothing of itself (std1 0) is taken at the table's. */
static inline bool
wave6_has(const struct wave6_block *b, uint32_t std, bool ten_bits)
{
	static const uint32_t bit[4] = {
		[W6_STD_HEVC_DEC] = W6_STD1_HEVC_DEC, [W6_STD_HEVC_ENC] = W6_STD1_HEVC_ENC,
		[W6_STD_H264_DEC] = W6_STD1_H264_DEC, [W6_STD_H264_ENC] = W6_STD1_H264_ENC,
	};

	if (std > W6_STD_H264_ENC) {
		return false;
	}
	if (b->info.std1 == 0) {
		return true;
	}
	if (!(b->info.std1 & bit[std])) {
		return false;
	}
	if (ten_bits && std == W6_STD_HEVC_ENC) {
		return (b->info.feature & W6_FEATURE_HEVC10_ENC) != 0;
	}
	if (ten_bits && std == W6_STD_H264_ENC) {
		return (b->info.feature & W6_FEATURE_H264_10_ENC) != 0;
	}
	return true;
}

/* end an instance; one still running is asked again. VCODEC_E_BROKEN: the firmware keeps it. */
static inline int
wave6_destroy(struct wave6_block *b, uint32_t std, uint32_t instance)
{
	int e = VCODEC_E_BROKEN;

	for (uint32_t i = 0; i < W6_SLEEP_TRIES; i++) {
		e = wave6_send(b, std, instance, W6_CMD_DESTROY);
		if (e != VCODEC_E_STREAM) {
			return e;
		}
		if (!(b->why & W6_WHY_RUNNING)) {
			return VCODEC_E_BROKEN;
		}
		(void)b->io.wait(b->io.ctx, W6_INT_PICTURE, instance, 100);
		/* a result not fetched keeps the instance running */
		(void)wave6_query(b, std, instance, W6_QUERY_RESULT);
	}
	return VCODEC_E_BROKEN;
}

#endif /* HAKIOS_WAVE6_CMD_H */
