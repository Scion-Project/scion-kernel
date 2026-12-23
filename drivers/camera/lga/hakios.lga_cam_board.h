/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's hardware under the cameras' plain-C parts (hakios.lga_cam_board.c): which pad, which bus, which call of the
 * power-management processor each step is. One user at a time: the caller holds the camera driver's lock.
 */
#ifndef _HAKIOS_LGA_CAM_BOARD_H_
#define _HAKIOS_LGA_CAM_BOARD_H_

#include "hakios.lga_cam_seq.h"

#define LGA_CAM_POWER_BUS       7               /* the two power chips' I2C bus */

/*
 * The two groups of pads powered, every camera's sensor held in reset, its clock pad low, the shared port's switch and the
 * telephoto's lens chip at rest: what stock has while no camera is open. NULL when done.
 */
const char *hakios_lga_cam_board_rest(void);
/* the same board for everybody, and its supplies' users */
struct lga_cam_board *hakios_lga_cam_board(void);

#endif /* _HAKIOS_LGA_CAM_BOARD_H_ */
