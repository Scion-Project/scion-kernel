/*
 * The Tensor G5's GPU from switched off to a core that has power, a clock and the identity this kernel knows, and
 * back: plain C with no kernel headers, so that tools/lga_gpu_test.c runs it against a model on a computer
 * (tools/lga-gpu-test.sh). The driver (hakios.lga_gpu.c) fills in struct lga_gpu_hw and calls:
 *
 *   lga_gpu_power_on()    the GPU's subsystem on (the CPM), its core logic's power gate opened and acknowledged,
 *                         the clock's state machine asked whether the clock is valid, the core's identity read,
 *                         then the table of how its requests use the chip's shared cache set to "not at all"
 *   lga_gpu_power_off()   the gate closed and acknowledged, the subsystem off
 *
 * The rule the order keeps: nothing inside the subsystem is read or written while the subsystem is off (the bus
 * does not answer and the kernel would take an error for it), the gate's register is written before it is read,
 * and the core is not touched before the gate is open and the clock is known to be valid.
 *
 * What goes wrong and what is then done: the subsystem refused: nothing else. The gate not acknowledged: nothing
 * more is written (Android has no recovery for it either) and the subsystem is left on. No valid clock, or a core
 * that is not the one known: the gate closed and the subsystem off again, in order.
 *
 * Left out, each of which Android does later and a register read does not need: the thermal sensors, a clock rate
 * asked of the state machine, the memory fabric's vote, the GPU's SMMU, interrupts.
 *
 * Sources: the registers, values and waits are facts from Google's GPL-2.0 modules (gpu_core_logic.c,
 * gpu_pf_state.c) and the phone's stock device tree; the order is the one the Pixel 10 Pro port ran on a phone, where
 * it passed (Scion-Project/scion-blazer research/ios26-gpu-r1/src/blazer_gpu.c, MIT, Anders Madsen, with his
 * permission; NOTICE). The table of the shared cache, cleared after every power-on, is a fact from omamobile's Linux,
 * which drew 3D on this chip (GPL-2.0, facts only); its address is the device tree's. Rewritten for Scion. Not yet run on a Pixel 10 by this code.
 */
#ifndef _HAKIOS_LGA_GPU_SEQ_H_
#define _HAKIOS_LGA_GPU_SEQ_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.pvr_core.h"

/* the device tree's addresses */
#define LGA_GPU_CONTROL_PA      0x3480a000ULL   /* gpu_core_logic_pd: gpu_control */
#define LGA_GPU_PFSM_PA         0x34813000ULL   /* gpu0: pfsm */
#define LGA_GPU_RGX_PA          0x34f00000ULL   /* gpu0: rgx, 1 MiB */
#define LGA_GPU_SLC_PA          0x34e08000ULL   /* gpu0: req_pbha_lut, 4 KiB */

/* gpu_control, the only register at LGA_GPU_CONTROL */
#define LGA_GPU_GATE_OPEN       0x0u
#define LGA_GPU_GATE_CLOSED     0x8u
#define LGA_GPU_GATE_ACK        0x3u            /* either acknowledgement */
#define LGA_GPU_GATE_POLLS      100u            /* of 100 us: the 10 ms Android gives it */
#define LGA_GPU_GATE_POLL_US    100u
/* the clock's state machine */
#define LGA_GPU_PFSM_STATUS     0x8u
#define   LGA_GPU_PFSM_VALID    (1u << 5)
#define   LGA_GPU_PFSM_ERRORS   ((1u << 8) | (1u << 9))

/* how a request uses the chip's shared cache, by the number its page carries: 0 passes the cache by */
#define LGA_GPU_SLC_ENTRIES     128u
#define LGA_GPU_SLC_STRIDE      0x20u

enum lga_gpu_space { LGA_GPU_CONTROL, LGA_GPU_PFSM, LGA_GPU_RGX, LGA_GPU_SLC, LGA_GPU_SPACES };

struct lga_gpu_hw {
	uint32_t (*rd32)(void *ctx, enum lga_gpu_space space, uint32_t off);
	void (*wr32)(void *ctx, enum lga_gpu_space space, uint32_t off, uint32_t v);
	const char *(*power)(void *ctx, bool on);       /* the subsystem, by the CPM: NULL when done, else why not */
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
};

struct lga_gpu_state {
	uint32_t control, pfsm;                         /* as last read */
	uint64_t id;                                    /* the core's identity */
	const struct pvr_core *core;
};

static inline uint32_t
lga_gpu_rgx_rd32(void *ctx, uint32_t off)
{
	const struct lga_gpu_hw *hw = ctx;
	return hw->rd32(hw->ctx, LGA_GPU_RGX, off);
}

static inline void
lga_gpu_rgx_wait(void *ctx, uint32_t us)
{
	const struct lga_gpu_hw *hw = ctx;
	hw->wait_us(hw->ctx, us);
}

/* the core's registers as hakios.pvr_core.h reads them */
static inline struct pvr_io
lga_gpu_core_io(const struct lga_gpu_hw *hw)
{
	return (struct pvr_io){ lga_gpu_rgx_rd32, lga_gpu_rgx_wait, (void *)(uintptr_t)hw };
}

/* true once the gate has acknowledged */
static inline bool
lga_gpu_gate(const struct lga_gpu_hw *hw, uint32_t value, uint32_t *seen)
{
	hw->wr32(hw->ctx, LGA_GPU_CONTROL, 0, value);
	for (unsigned n = 0; n < LGA_GPU_GATE_POLLS; n++) {
		*seen = hw->rd32(hw->ctx, LGA_GPU_CONTROL, 0);
		if (*seen & LGA_GPU_GATE_ACK) {
			return true;
		}
		hw->wait_us(hw->ctx, LGA_GPU_GATE_POLL_US);
	}
	return false;
}

/* NULL with the gate closed and the subsystem off; else why not */
static inline const char *
lga_gpu_power_off(const struct lga_gpu_hw *hw, struct lga_gpu_state *s)
{
	if (!lga_gpu_gate(hw, LGA_GPU_GATE_CLOSED, &s->control)) {
		return "the GPU's power gate did not acknowledge closing: its subsystem is left on";
	}
	return hw->power(hw->ctx, false);
}

/* NULL with the core powered, clocked and known, and *s filled; else why not (see the top for what is left how) */
static inline const char *
lga_gpu_power_on(const struct lga_gpu_hw *hw, struct lga_gpu_state *s)
{
	struct pvr_io io = lga_gpu_core_io(hw);
	const char *why = hw->power(hw->ctx, true);
	if (why != NULL) {
		return why;
	}
	if (!lga_gpu_gate(hw, LGA_GPU_GATE_OPEN, &s->control)) {
		return "the GPU's power gate did not acknowledge opening: nothing more is written, its subsystem is left on";
	}
	s->pfsm = hw->rd32(hw->ctx, LGA_GPU_PFSM, LGA_GPU_PFSM_STATUS);
	if (!(s->pfsm & LGA_GPU_PFSM_VALID) || (s->pfsm & LGA_GPU_PFSM_ERRORS)) {
		why = "the GPU's clock is not in a valid state: the core is not read";
	} else if ((why = pvr_core_id(&io, &s->id)) == NULL && (s->core = pvr_core_known(s->id)) == NULL) {
		why = "the GPU core is not one this kernel knows";
	}
	if (why != NULL) {
		(void)lga_gpu_power_off(hw, s);         /* what fails here is not said: the first failure was */
		return why;
	}
	for (uint32_t i = 0; i < LGA_GPU_SLC_ENTRIES; i++) {
		hw->wr32(hw->ctx, LGA_GPU_SLC, i * LGA_GPU_SLC_STRIDE, 0);      /* lost with the power: what it holds now is not known */
	}
	return NULL;
}

#endif /* _HAKIOS_LGA_GPU_SEQ_H_ */
