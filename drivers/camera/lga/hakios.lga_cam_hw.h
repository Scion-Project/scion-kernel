/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's raw frames need of the kernel: the front end's registers and power (hakios.lga_cam_fe.c), memory it
 * can write (hakios.lga_cam_memory.c), and a sensor's long list of settings out of the phone's /vendor
 * (hakios.lga_cam_vendor.c). Each gives NULL when done, else why not. They sleep.
 */
#ifndef _HAKIOS_LGA_CAM_HW_H_
#define _HAKIOS_LGA_CAM_HW_H_

#include "hakios.lga_cam_table.h"
#include "hakios.lga_fe_ring.h"

/* powered, reset, open, and its SMMU seen to let its writes through; *fe is then the way to its registers */
const char *hakios_lga_cam_fe_on(struct lga_fe **fe);
/* closed and without power. If its writer did not stop, or it does not finish its reset, it keeps its power and says so */
const char *hakios_lga_cam_fe_off(void);

/* `slots` places of `bytes` each, and their records, given to the ring; got once, kept for the rest of the run */
const char *hakios_lga_cam_memory(struct lga_fe_ring *ring, unsigned slots, uint32_t bytes);
/* a place filled with LGA_FE_BEFORE; what the hardware wrote there; and, asked before that, whether the caches saw it too */
void hakios_lga_cam_fill(unsigned slot, uint32_t bytes);
const uint16_t *hakios_lga_cam_pixels(unsigned slot, uint32_t bytes);
bool hakios_lga_cam_coherent(unsigned slot);
/* ordinary memory of the kernel's for the frames readers get, `bytes' of it, kept for the rest of the run; NULL: none */
uint16_t *hakios_lga_cam_frames(uint32_t bytes);

/* read once, then kept */
const char *hakios_lga_cam_table(const struct lga_cam_table *want, const uint8_t **table);

#endif /* _HAKIOS_LGA_CAM_HW_H_ */
