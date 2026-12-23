/* SPDX-License-Identifier: MIT-0 */
/*
 * Between the two files of the Pixel 10's display controller driver: hakios.lga_dpu.c (the driver) and
 * hakios.lga_dpu_report.c (lga_fb_dump=1: what the boot loader left, said once). Nobody else's.
 */
#ifndef HAKIOS_LGA_DPU_INTERNAL_H
#define HAKIOS_LGA_DPU_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.dc9x00.h"

/* the controller's SMMU as read at start (its two control words; nothing of it is ever written) */
struct lga_dpu_smmu {
	bool read;                      /* the words were read: without them nothing is known of a layer's address */
	uint32_t cr0, cr0ack, gbpa;
	uint32_t state;                 /* DC9X00_SMMU_* */
};

/* every layer that is on, with its buffer's layout and the stream it reads memory as, on the kernel's log */
void lga_dpu_report(const struct dc9x00 *dc, const struct lga_dpu_smmu *smmu);

#endif /* HAKIOS_LGA_DPU_INTERNAL_H */
