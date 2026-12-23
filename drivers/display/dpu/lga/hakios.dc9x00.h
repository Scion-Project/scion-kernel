/* SPDX-License-Identifier: MIT-0 */
/*
 * The DC9x00 display controller driven for a command-mode panel the boot loader already lit, in plain C with no kernel
 * header, so that tools/dc9x00_test.c runs it against a model of the controller on a computer (tools/dc9x00-test.sh). It
 * keeps no state and says nothing; the phone's driver (hakios.lga_dpu.c) gives it the registers (struct dc9x00).
 *
 *   dc9x00_look()         is this the controller, in command mode? Reads only
 *   dc9x00_smmu_state()   is a layer's address physical, or the SMMU's (from the SMMU's control words, read elsewhere)
 *   dc9x00_layer_read()   one layer as the hardware is using it now (the read selector set and put back)
 *   dc9x00_takeover()     the one layer the boot loader left on, if it is a plain 32-bit picture a processor can draw:
 *                         nothing is written, so the panel never goes blank
 *   dc9x00_show()         another buffer of the same size and layout on that layer, from the next frame on
 *   dc9x00_frame_start()  one frame sent to the panel (command mode: a frame is sent only when told)
 *   dc9x00_events()       what output 0 reported since last asked (frame start, frame done, underrun, the panel's
 *                         tearing-effect edges), cleared as read; as the display core's DISP_EV_*
 *
 * The sequences are facts from Google's driver (hakios.dc9x00_regs.h says where): a frame's registers are written with
 * the switches off, the switches are set, then output 0 is started and, in command mode, the software's start of frame
 * given (vs_dc_post.c vs_dc_commit, vs_dc_hw.c dc_hw_enable_shadow_register, dc_hw_start_trigger). The same order of
 * stores is what github.com/hesm4tt/ios-cubs (MIT) replays for every frame on the Pixel 11, whose controller is of this
 * family at the same offsets, and its panel refreshes: the nearest thing to a run there is, on another phone. What is left
 * out on purpose: the output mux and each layer's output path (the boot loader's stay), the interrupt enables, every
 * clock, power domain and timing.
 *
 * Every store goes through dc9x00_put(), which takes only the registers of dc9x00_may_write(); a layer's enable, size
 * and format are never written. Not yet run on a phone.
 */
#ifndef HAKIOS_DC9X00_H
#define HAKIOS_DC9X00_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.dc9x00_regs.h"
#include "hakios.disp_pacing.h"

struct dc9x00 {
	uint32_t (*rd)(void *ctx, uint32_t offset);
	void (*wr)(void *ctx, uint32_t offset, uint32_t value);
	void *ctx;
};

struct dc9x00_ident {
	uint32_t chip, rev, customer, product;
	uint32_t out0_mode, out0_start, out0_sw_config, out0_clk_en, frames;
	uint32_t intr_enable;           /* the back end's interrupt enables as the boot loader left them: read, never written */
	bool is_dc9x00, command_mode;
};

/* the layer taken over: which, and what the hardware reads for it */
struct dc9x00_scanout {
	uint32_t layer;
	struct lga_fb_layer_info info;
};

/* the controller's SMMU, from its two control words: off (a layer's address is physical), on (it is the SMMU's own),
 * or between the two (asked for and not yet acknowledged, or the other way: taken as on) */
#define DC9X00_SMMU_OFF         0u
#define DC9X00_SMMU_ON          1u
#define DC9X00_SMMU_BETWEEN     2u

static inline uint32_t
dc9x00_smmu_state(uint32_t cr0, uint32_t cr0ack)
{
	if (((cr0 ^ cr0ack) & DC9X00_SMMU_CR0_SMMUEN) != 0) {
		return DC9X00_SMMU_BETWEEN;
	}
	return (cr0 & DC9X00_SMMU_CR0_SMMUEN) != 0 ? DC9X00_SMMU_ON : DC9X00_SMMU_OFF;
}

/* a store, if the register is one this kernel may write; false and nothing written otherwise */
static inline bool
dc9x00_put(const struct dc9x00 *dc, uint32_t offset, uint32_t value)
{
	if (!dc9x00_may_write(offset)) {
		return false;
	}
	dc->wr(dc->ctx, offset, value);
	return true;
}

static inline void
dc9x00_look(const struct dc9x00 *dc, struct dc9x00_ident *id)
{
	id->chip = dc->rd(dc->ctx, DC9X00_CHIP_ID);
	id->rev = dc->rd(dc->ctx, DC9X00_CHIP_REV);
	id->customer = dc->rd(dc->ctx, DC9X00_CHIP_CUSTOMER);
	id->product = dc->rd(dc->ctx, DC9X00_PRODUCT_ID);
	id->is_dc9x00 = id->chip == DC9X00_CHIP_ID_9400;
	/* nothing past the identity is read from a block that is not the controller */
	id->out0_mode = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_OUT0_MODE) : 0;
	id->out0_start = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_OUT0_START) : 0;
	id->out0_sw_config = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_OUT0_SW_CONFIG) : 0;
	id->out0_clk_en = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_OUT0_CLK_EN) : 0;
	id->frames = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_DSI0_FRAME_CNT) : 0;
	id->intr_enable = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_BE_INTR_ENABLE) : 0;
	id->command_mode = id->is_dc9x00 && (id->out0_mode & DC9X00_OUT0_MODE_COMMAND) != 0;
}

/* which selector says what a read of this layer returns */
static inline uint32_t
dc9x00_read_selector(uint32_t layer)
{
	return layer < 8u ? LGA_DPU_FE0_REG_READ_SRC : LGA_DPU_FE1_REG_READ_SRC;
}

/* one layer's registers as the hardware is using them: the selector is set for the read and put back as it was. False
 * for a layer the controller does not have. */
static inline bool
dc9x00_layer_read(const struct dc9x00 *dc, uint32_t layer, struct lga_fb_layer_raw *raw)
{
	uint32_t base = lga_fb_layer_base(layer), selector_offset = dc9x00_read_selector(layer), selector;

	if (base == 0) {
		return false;
	}
	selector = dc->rd(dc->ctx, selector_offset);
	if ((selector & LGA_DPU_READ_BANK_ACTIVE) == 0) {
		(void)dc9x00_put(dc, selector_offset, selector | LGA_DPU_READ_BANK_ACTIVE);
	}
	raw->address_low = dc->rd(dc->ctx, base + LGA_DPU_LAYER_ADDRESS_OFFSET);
	raw->address_high = dc->rd(dc->ctx, base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET);
	raw->stride = dc->rd(dc->ctx, base + LGA_DPU_LAYER_STRIDE_OFFSET);
	raw->size = dc->rd(dc->ctx, base + LGA_DPU_LAYER_SIZE_OFFSET);
	raw->config = dc->rd(dc->ctx, base + LGA_DPU_LAYER_CONFIG_OFFSET);
	if ((selector & LGA_DPU_READ_BANK_ACTIVE) == 0) {
		(void)dc9x00_put(dc, selector_offset, selector);
	}
	return true;
}

/*
 * The layer the boot loader left on. NULL and *out filled when exactly one layer is on and it is a linear, unrotated
 * 32-bit picture; else why not, and nothing can be shown on it (frames are still started: the boot loader's picture, and
 * what is drawn into its buffer, reach the panel as they are). Nothing is written but the read selectors, put back.
 */
static inline const char *
dc9x00_takeover(const struct dc9x00 *dc, struct dc9x00_scanout *out)
{
	uint32_t on = 0;

	for (uint32_t layer = 0; layer < 8u + LGA_DPU_FE_LAYER_COUNT; layer++) {
		struct lga_fb_layer_raw raw;
		struct lga_fb_layer_info info;

		if (!dc9x00_layer_read(dc, layer, &raw) || (raw.config & LGA_DPU_LAYER_ENABLE) == 0) {
			continue;
		}
		if (++on > 1) {
			return "more than one layer is on";
		}
		if (!lga_fb_layer_decode(&raw, &info)) {
			return "the layer that is on has no buffer or no size";
		}
		out->layer = layer;
		out->info = info;
	}
	if (on == 0) {
		return "no layer is on";
	}
	if (!lga_fb_layer_cpu_32(&out->info)) {
		return "the layer that is on is not a linear, unrotated 32-bit picture";
	}
	return NULL;
}

/* one switch register: bit 0 changed, every other bit kept */
static inline void
dc9x00_switch(const struct dc9x00 *dc, uint32_t offset, bool on)
{
	uint32_t value = dc->rd(dc->ctx, offset);

	(void)dc9x00_put(dc, offset, on ? (value | DC9X00_REG_SWITCH) : (value & ~DC9X00_REG_SWITCH));
}

/* the three switches a frame's registers sit behind: the layer's, the panel's, the output's */
static inline void
dc9x00_switches(const struct dc9x00 *dc, uint32_t layer, bool on)
{
	dc9x00_switch(dc, lga_fb_layer_base(layer) + DC9X00_LAYER_CONFIG_OFFSET, on);
	dc9x00_switch(dc, DC9X00_PANEL0_CONFIG, on);
	dc9x00_switch(dc, DC9X00_OUT0_CONFIG, on);
}

/*
 * Another buffer on the layer taken over, from the next frame on: `address` as the controller reads it (physical, or the
 * SMMU's if that is on: the caller knows which), `stride` bytes a row. The size, the format and the enable are not
 * written, so the buffer has to be laid out as the boot loader's is. NULL, or why it was refused (nothing written).
 */
static inline const char *
dc9x00_show(const struct dc9x00 *dc, const struct dc9x00_scanout *s, uint64_t address, uint32_t stride)
{
	uint32_t base = lga_fb_layer_base(s->layer);

	if (base == 0) {
		return "no such layer";
	}
	if (address == 0 || (address >> 32) > LGA_DPU_LAYER_ADDRESS_HI_MASK) {
		return "the buffer is outside what the controller can address";
	}
	if (stride < s->info.width * 4u || stride > LGA_DPU_LAYER_STRIDE_MASK || (stride & 3u) != 0) {
		return "the row length does not hold the layer's width";
	}
	dc9x00_switches(dc, s->layer, false);
	(void)dc9x00_put(dc, base + LGA_DPU_LAYER_ADDRESS_OFFSET, (uint32_t)address);
	(void)dc9x00_put(dc, base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET, (uint32_t)(address >> 32));
	(void)dc9x00_put(dc, base + LGA_DPU_LAYER_STRIDE_OFFSET, stride);
	dc9x00_switches(dc, s->layer, true);
	return NULL;
}

/*
 * Could somebody else's surface be shown on the layer taken over as it is, frame after frame? NULL, or why not. Reads
 * nothing and writes nothing. dc9x00_show() with what a surface has to be besides: the controller's fetch starts on 256
 * bytes and a row is whole 64s (the Pixel 10 Pro's port, Scion-Project/scion-blazer, MIT, asks both of its surfaces), and the SMMU is off
 * and lets accesses through (`gbpa`), so that a surface's address is its place in memory, whole and in one piece: the
 * caller answers for the piece.
 */
#define DC9X00_SCAN_ALIGN       256u
#define DC9X00_SCAN_ROW_ALIGN   64u

static inline const char *
dc9x00_scannable(const struct dc9x00_scanout *s, uint32_t smmu_state, uint32_t gbpa, uint64_t address, uint32_t stride)
{
	uint64_t end = address + (uint64_t)stride * s->info.height;

	if (smmu_state != DC9X00_SMMU_OFF) {
		return "the controller reads memory through its SMMU, which this does not program";
	}
	if ((gbpa & DC9X00_SMMU_GBPA_ABORT) != 0) {
		return "the SMMU is off and refuses what passes it";
	}
	if (lga_fb_layer_base(s->layer) == 0) {
		return "no such layer";
	}
	if (address == 0 || (address & (DC9X00_SCAN_ALIGN - 1u)) != 0) {
		return "the surface does not start on 256 bytes";
	}
	if (((end - 1u) >> 32) > LGA_DPU_LAYER_ADDRESS_HI_MASK) {
		return "the surface is outside what the controller can address";
	}
	if (stride < s->info.width * 4u || stride > LGA_DPU_LAYER_STRIDE_MASK || (stride & (DC9X00_SCAN_ROW_ALIGN - 1u)) != 0) {
		return "the surface's rows are not whole 64s that hold the layer's width";
	}
	return NULL;
}

/*
 * One frame of output 0: the switches set (the layer's too when one was taken over; `s` NULL when none was), a start
 * seen before cleared (so that the next one is this frame's), the output started, and the software's start of frame
 * given. The switches are stored every time, set already or not: Google's driver sets them before every frame, and
 * nothing read says whether it is the bit or the store that the hardware goes by.
 */
static inline void
dc9x00_frame_start(const struct dc9x00 *dc, const struct dc9x00_scanout *s)
{
	if (s != NULL && lga_fb_layer_base(s->layer) != 0) {
		dc9x00_switches(dc, s->layer, true);
	} else {
		dc9x00_switch(dc, DC9X00_PANEL0_CONFIG, true);
		dc9x00_switch(dc, DC9X00_OUT0_CONFIG, true);
	}
	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, DC9X00_BE_OUT0_FRM_START);
	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);
	(void)dc9x00_put(dc, DC9X00_OUT0_SW_CONFIG, 1);
}

/* what output 0 reported since last asked, as DISP_EV_*; only what was read is cleared, and only output 0's bits */
static inline uint32_t
dc9x00_events(const struct dc9x00 *dc)
{
	uint32_t status = dc->rd(dc->ctx, DC9X00_BE_INTR_STATUS) & DC9X00_BE_OUT0_ALL, events = 0;

	if (status == 0) {
		return 0;
	}
	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, status);
	if (status & DC9X00_BE_OUT0_TE_RISING) {
		events |= DISP_EV_TE;
	}
	if (status & DC9X00_BE_OUT0_FRM_START) {
		events |= DISP_EV_FRAME_START;
	}
	if (status & DC9X00_BE_OUT0_FRM_DONE) {
		events |= DISP_EV_FRAME_DONE;
	}
	if (status & DC9X00_BE_OUT0_UNDERRUN) {
		events |= DISP_EV_UNDERRUN;
	}
	return events;
}

#endif /* HAKIOS_DC9X00_H */
