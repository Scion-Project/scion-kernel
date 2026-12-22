// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/lga/hakios.lga_vpu_seq.h: the Tensor G5's video codec from switched off to looked at, and back. Plain C
 * over a few callbacks, so that tools/lga_vpu_test.c runs it against a model on a computer (tools/lga-vpu-test.sh); the
 * driver is hakios.lga_vpu.c.
 *
 *   lga_vpu_look()    the codec's subsystem on (the CPM), its status registers read, its processor found idle, the
 *                     subsystem off again
 *   lga_vpu_verdict() what those registers say, as a sentence for the log
 *   lga_vpu_untouched() ... and whether they say that the processor was never started
 *
 * The order it keeps: no register is read while the subsystem is off (the bus does not answer, and the kernel takes an
 * error for it), and the power goes only when the block says it is idle: it shares its SMMU with storage, and a block
 * that loses its power in the middle of an access can leave the bus hanging. A block that does not become idle is left on
 * and said so. Nothing is written to the block at all: without firmware nothing in it would act on it, and Google's
 * driver, for one, writes nothing between the power and the firmware's start either.
 *
 * A Wave6 has no register that names it before its firmware runs: product and version are the firmware's own answer to a
 * question (wave6_init in hakios.wave6_cmd.h). So this shows that the block has power and answers, not which one it is.
 *
 * Sources: hakios.lga_vpu_hw.h. The idle check, both registers at 0, is what Google's driver does before it takes the
 * power away. This has not run on a phone.
 */
#ifndef HAKIOS_LGA_VPU_SEQ_H
#define HAKIOS_LGA_VPU_SEQ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.lga_vpu_hw.h"
#include "hakios.wave6_regs.h"

/* the registers that mean something with no firmware running */
static const struct lga_vpu_reg { uint16_t off; const char *name; } lga_vpu_regs[] = {
	{ W6_VCPU_PC, "processor at" }, { W6_CORE_START, "core start" }, { W6_CMD_BUSY, "command busy" },
	{ W6_HALT_STATUS, "halt status" }, { W6_VCPU_STATUS, "processor status" }, { W6_VPU_BUSY, "block busy" },
	{ W6_VCPU_CONFIG, "processor config" }, { W6_VINT_ENABLE, "interrupts on" }, { W6_VINT_REASON, "interrupt reasons" },
};
#define LGA_VPU_REGS            (sizeof(lga_vpu_regs) / sizeof(lga_vpu_regs[0]))

struct lga_vpu_hw {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	const char *(*power)(void *ctx, bool on);       /* the subsystem, by the CPM: NULL when done, else why not */
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
};

struct lga_vpu_state {
	uint32_t value[LGA_VPU_REGS];                   /* as lga_vpu_regs has them */
	bool read;                                      /* they are there */
	bool left_on;                                   /* the subsystem still has its power */
};

static inline bool
lga_vpu_idle(const struct lga_vpu_hw *hw)
{
	for (unsigned n = 0; n < LGA_VPU_IDLE_POLLS; n++) {
		if (hw->rd32(hw->ctx, W6_VPU_BUSY) == 0 && hw->rd32(hw->ctx, W6_CMD_BUSY) == 0) {
			return true;
		}
		hw->wait_us(hw->ctx, LGA_VPU_IDLE_POLL_US);
	}
	return false;
}

/* NULL with *s read and the subsystem off again; else why not, and s->left_on says how it was left */
static inline const char *
lga_vpu_look(const struct lga_vpu_hw *hw, struct lga_vpu_state *s)
{
	struct lga_vpu_state zero = { .read = false };
	const char *why = hw->power(hw->ctx, true);

	*s = zero;
	if (why != NULL) {
		return why;
	}
	s->left_on = true;
	for (size_t i = 0; i < LGA_VPU_REGS; i++) {
		s->value[i] = hw->rd32(hw->ctx, lga_vpu_regs[i].off);
	}
	s->read = true;
	if (!lga_vpu_idle(hw)) {
		return "the codec does not become idle: its power is left on";
	}
	why = hw->power(hw->ctx, false);
	s->left_on = why != NULL;
	return why;
}

/* what the registers say of the block; only of a state that was read */
static inline const char *
lga_vpu_verdict(const struct lga_vpu_state *s)
{
	uint32_t ones = 0xffffffffu, any = 0;

	for (size_t i = 0; i < LGA_VPU_REGS; i++) {
		ones &= s->value[i];
		any |= s->value[i];
	}
	if (ones == 0xffffffffu) {
		return "every register reads as ones: the block has no power or no clock";
	}
	if (any == 0) {
		return "every register reads 0: the block may answer, or the bus answers for it";
	}
	if (s->value[0] != 0 || s->value[1] != 0) {
		return "its processor has been somewhere: something before this kernel started it";
	}
	return "the block answers, and its processor has not run";
}

/*
 * The processor was never started since the block got its power: no place it stands at, no start asked. (Every register at 0
 * says the same; whether the block or the bus answered makes no difference to that.)
 */
static inline bool
lga_vpu_untouched(const struct lga_vpu_state *s)
{
	return s->read && s->value[0] == 0 && s->value[1] == 0;
}

#endif /* HAKIOS_LGA_VPU_SEQ_H */
