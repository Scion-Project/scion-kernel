// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/lga/hakios.lga_vpu_hw.h: where the Tensor G5 ("lga", the Pixel 10's SoC) has its video codec, and what
 * that codec can do. Tables and numbers only: a second phone with a Wave6 gets a file like this one and nothing else.
 *
 * The block is a Chips&Media Wave6 (Google calls it "codec3p"): one core that decodes and encodes, run by firmware on a
 * processor of its own. Which Wave6 it is, no public source says; the block names itself once its firmware runs
 * (struct wave6_info), and `sized` stays false until somebody has read that name off a phone: the work areas below are
 * the largest of the sizes NXP's driver lists for the cores it knows.
 *
 * Sources, facts only: the phone's stock device tree (Google's factory image CP3A.261005.005) and lga-vpu.dtsi of
 * GrapheneOS/kernel_pixel: addresses, interrupt, power domain, stream ids, reserved memory. Google's codec3p driver
 * (GPL-2.0): the Q-channel register, how long an idle check may take. NXP's wave6 driver (GPL-2.0 or BSD-3): the
 * smallest and largest pictures, the sizes. docs/ios27/VIDEO-LGA.md has them with their links.
 */
#ifndef HAKIOS_LGA_VPU_HW_H
#define HAKIOS_LGA_VPU_HW_H

#include <stdint.h>
#include "hakios.vcodec.h"
#include "hakios.wave6_cmd.h"

#define LGA_VPU_PA              0x3f140000ULL   /* the codec's registers (hakios.wave6_regs.h) */
#define LGA_VPU_SIZE            0x8000u
#define LGA_VPU_IRQ             562u            /* GIC SPI, level, high */

/* The firmware's place in the phone's memory: the boot loader keeps it out of the kernel's (hakios.lga_vpu_fw.h). */
#define LGA_VPU_FW_PA           0xa1000000ULL
#define LGA_VPU_FW_RESERVED     0x200000u
#define LGA_VPU_FW_MAX          0x100000u       /* of which the image may fill this much */
#define LGA_VPU_FW_NAME         "seurat.bin"

/*
 * The SMMU the codec's memory accesses pass, a v3 that storage and others share, and the codec's stream ids in it.
 * For whoever writes that driver: nothing in this kernel programs it today.
 */
#define LGA_INF_SMMU_PA         0x35100000ULL
static const uint16_t lga_vpu_streams[] = {
	0x8940, 0x8948, 0x8902, 0x890a, 0x8901, 0x8909, 0x8903, 0x890b, 0x890d, 0x8906, 0x890e, 0x890c, 0x8907, 0x890f,
};

#define LGA_VPU_IDLE_POLLS      500u            /* of 1 ms: how long the block may take to be idle */
#define LGA_VPU_IDLE_POLL_US    1000u

/*
 * What Wave6 cores decode and encode as NXP's driver has it. VP9 and AV1 are not here: neither public driver has their
 * codec numbers, only two registers that hint at them.
 */
static const struct vcodec_cap lga_vpu_cap_rows[] = {
	{ VCODEC_H264, false, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 64, 64, 4096, 4096 },
	{ VCODEC_HEVC, false, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 64, 64, 4096, 4096 },
	{ VCODEC_H264, true, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 256, 128, 4096, 4096 },
	{ VCODEC_HEVC, true, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 256, 128, 4096, 4096 },
};

static const struct vcodec_caps lga_vpu_caps = {
	"Tensor G5 Wave6", lga_vpu_cap_rows, sizeof(lga_vpu_cap_rows) / sizeof(lga_vpu_cap_rows[0]),
};

static const struct wave6_chip lga_vpu_chip = {
	.name = "Tensor G5 codec3p",
	.work_dec = 1536 * 1024,
	.work_enc = 1536 * 1024,
	.temp = 3 * 1024 * 1024,
	.firmware_max = LGA_VPU_FW_MAX,
	.instances = 32,
	.sized = false,
	.caps = &lga_vpu_caps,
};

#endif /* HAKIOS_LGA_VPU_HW_H */
