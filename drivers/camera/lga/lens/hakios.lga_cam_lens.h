/* SPDX-License-Identifier: MIT-0 */
/* The lens of the camera that is on (hakios.lga_lens.h), as far as lga_lens= allows. Not run on a phone. */
#ifndef _HAKIOS_LGA_CAM_LENS_H_
#define _HAKIOS_LGA_CAM_LENS_H_

#include "hakios.lga_cam_seq.h"

/*
 * For the thread that has the camera on, after its sensor has answered and before its supplies go. Neither says anything a
 * camera has to stop for: a lens that fails is let go, and the camera takes its pictures without focus.
 */
void hakios_lga_cam_lens_begin(const struct lga_cam_board *board, unsigned cam);
void hakios_lga_cam_lens_end(const struct lga_cam_board *board);
/* moved to where it was last asked to be, if that is new */
void hakios_lga_cam_lens_step(const struct lga_cam_board *board);
/* once to the closest and back, where it got to in the log */
void hakios_lga_cam_lens_walk(const struct lga_cam_board *board);

/* for a reader, hakios_camera_lock held: a place on iOS's scale, 0 to 1023; HAKIOS_CAMERA_NO_FOCUS when no lens is driven */
void hakios_lga_cam_lens_ask(uint32_t place);
uint32_t hakios_lga_cam_lens_place(void);

#endif /* _HAKIOS_LGA_CAM_LENS_H_ */
