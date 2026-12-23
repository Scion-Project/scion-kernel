/* SPDX-License-Identifier: MIT-0 */
/*
 * VeriSilicon's DC9x00 display controller (the Tensor G5's, at 0x0EE00000 on the Pixel 10): the registers this kernel
 * reads and the few it writes. The layers' fields are in hakios.lga_fb_regs.h, which this builds on. Plain C, no kernel
 * header (a codec: tools/arch-layers.conf; tools/dc9x00_test.c holds it against a model).
 *
 * Offsets and bit positions are facts read from Google's public driver for this controller, vsi-drm (GPL-2.0;
 * private/google-modules/display/vsi-drm/verisilicon/9x00/vs_dc_reg_be.h, vs_dc_reg_fe0.h, vs_dc_hw.c and vs_dc_post.c at
 * 6f689be7fa23 of github.com/azagramac/pixel10-kernel-aosp, a public copy of Google's kernel for the Pixel 10 family).
 * No code is copied: the names, the layout and everything built on them (hakios.dc9x00.h) are Scion's.
 *
 * The front end has two register sets for a layer: the ones written (the "shadow" set, at the layer's block) and the ones
 * the hardware is using. The layer's CONFIG register (the first of its block) has a switch, bit 0: while it is 0 the
 * shadow set can be written piece by piece and nothing is taken; set to 1, the whole set is taken at the next frame's
 * start. The panel's and the output's blocks have the same switch.
 */
#ifndef HAKIOS_DC9X00_REGS_H
#define HAKIOS_DC9X00_REGS_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.lga_fb_regs.h"

#define DC9X00_MMIO_SIZE                0x0B8000u       /* through output 0's frame counter */

#define DC9X00_CHIP_ID                  0x000020u
#define  DC9X00_CHIP_ID_9400            0x9400u         /* what Google's table has for the Tensor G5 */
#define DC9X00_CHIP_REV                 0x000024u
#define DC9X00_CHIP_CUSTOMER            0x000030u
#define DC9X00_PRODUCT_ID               0x0000A8u

/* a layer's block (hakios.lga_fb_regs.h: lga_fb_layer_base): +0 is its CONFIG */
#define DC9X00_LAYER_CONFIG_OFFSET      0x000000u
#define  DC9X00_REG_SWITCH              (1u << 0)       /* 1: the shadow set is taken at the next frame's start */

/* the back end's interrupts: ENABLE says which reach the interrupt line; STATUS is written 1 to clear */
#define DC9X00_BE_INTR_ENABLE           0x080004u
#define DC9X00_BE_INTR_STATUS           0x080008u
#define  DC9X00_BE_OUT0_FRM_START       (1u << 0)
#define  DC9X00_BE_OUT0_FRM_DONE        (1u << 1)
#define  DC9X00_BE_OUT0_UNDERRUN        (1u << 2)
#define  DC9X00_BE_OUT0_TE_RISING       (1u << 25)
#define  DC9X00_BE_OUT0_TE_FALLING      (1u << 26)
#define  DC9X00_BE_OUT0_ALL             (DC9X00_BE_OUT0_FRM_START | DC9X00_BE_OUT0_FRM_DONE | DC9X00_BE_OUT0_UNDERRUN | \
	                                 DC9X00_BE_OUT0_TE_RISING | DC9X00_BE_OUT0_TE_FALLING)

#define DC9X00_PANEL0_CONFIG            0x08C000u       /* bit 0: DC9X00_REG_SWITCH */
#define DC9X00_OUT0_START               0x0B6000u       /* bit 0: output 0 started */
#define DC9X00_OUT0_SW_CONFIG           0x0B6004u       /* bit 0: the software's start of a frame, command mode */
#define DC9X00_OUT0_MODE                0x0B6008u
#define  DC9X00_OUT0_MODE_COMMAND       (1u << 1)       /* 0 video, 1 command */
#define DC9X00_OUT0_CONFIG              0x0B606Cu       /* bit 0: DC9X00_REG_SWITCH */
#define DC9X00_OUT0_CLK_EN              0x0B60B4u
#define DC9X00_DSI0_FRAME_CNT           0x0B6434u       /* frames output 0's timing generator has sent */

/* the SMMUv3 the controller reads memory through: read only here */
#define DC9X00_SMMU_CR0                 0x020u
#define DC9X00_SMMU_CR0ACK              0x024u
#define  DC9X00_SMMU_CR0_SMMUEN         (1u << 0)
#define DC9X00_SMMU_GBPA                0x044u          /* what becomes of an access while the SMMU is off (Arm IHI 0070, SMMU_GBPA) */
#define  DC9X00_SMMU_GBPA_ABORT         (1u << 20)      /* it is refused */

/*
 * Every register this kernel may store to, and no other: a layer's switch and its buffer (address, its high byte, the
 * row length); the panel's and the output's switches; the two frame-start registers; the interrupt status (to clear what
 * was read); and the two selectors that say which register set a read returns. Not the layer's size, format or enable
 * (the boot loader's stay), not the interrupt enables (the interrupt line is nobody's yet), no clock, mux or timing.
 */
static inline bool
dc9x00_may_write(uint32_t offset)
{
	switch (offset) {
	case DC9X00_BE_INTR_STATUS:
	case DC9X00_PANEL0_CONFIG:
	case DC9X00_OUT0_START:
	case DC9X00_OUT0_SW_CONFIG:
	case DC9X00_OUT0_CONFIG:
	case LGA_DPU_FE0_REG_READ_SRC:
	case LGA_DPU_FE1_REG_READ_SRC:
		return true;
	default:
		break;
	}
	for (uint32_t id = 0; id < 8u + LGA_DPU_FE_LAYER_COUNT; id++) {
		uint32_t base = lga_fb_layer_base(id);

		if (base != 0 && (offset == base + DC9X00_LAYER_CONFIG_OFFSET || offset == base + LGA_DPU_LAYER_ADDRESS_OFFSET ||
		    offset == base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET || offset == base + LGA_DPU_LAYER_STRIDE_OFFSET)) {
			return true;
		}
	}
	return false;
}

#endif /* HAKIOS_DC9X00_REGS_H */
