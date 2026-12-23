/* SPDX-License-Identifier: MIT-0 */
/* A few raw frames of the Pixel 10's cameras into memory, the last of them described in the log (hakios.lga_cam_capture.c). */
#ifndef _HAKIOS_LGA_CAM_CAPTURE_H_
#define _HAKIOS_LGA_CAM_CAPTURE_H_

#include <stdbool.h>
#include "hakios.lga_cam_board.h"

/* the front end alone, and with `picture` the frames its own generator makes; no camera is touched */
const char *hakios_lga_cam_generated(bool picture);
/* before a camera is powered: the settings it needs from the phone's /vendor, which may take seconds */
const char *hakios_lga_cam_prepare(unsigned cam);
/* of a camera that has power and has said who it is; the caller powers it down */
const char *hakios_lga_cam_capture(struct lga_cam_board *board, unsigned cam);

#endif /* _HAKIOS_LGA_CAM_CAPTURE_H_ */
