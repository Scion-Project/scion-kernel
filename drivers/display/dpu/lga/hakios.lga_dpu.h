/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's display controller's driver tells others in the kernel.
 */
#ifndef _HAKIOS_LGA_DPU_H_
#define _HAKIOS_LGA_DPU_H_

#include <stdbool.h>
#include <stdint.h>

/* the boot loader's frame, which the panel showed first: 32 bits a pixel, blue in the lowest byte, row behind row */
struct hakios_lga_frame {
	uint64_t phys;
	uint32_t width, height, rowbytes;
};

/* false: there is none that could be drawn into and shown with hakios_disp_present() */
bool hakios_lga_dpu_frame(struct hakios_lga_frame *frame);

#endif /* _HAKIOS_LGA_DPU_H_ */
