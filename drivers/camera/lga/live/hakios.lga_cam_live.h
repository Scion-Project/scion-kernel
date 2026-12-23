/* SPDX-License-Identifier: MIT-0 */
/* lga_camera=8: the Pixel 10's cameras behind /dev/hakios-camera (hakios.lga_cam_live.c). */
#ifndef _HAKIOS_LGA_CAM_LIVE_H_
#define _HAKIOS_LGA_CAM_LIVE_H_

/* the memory, the lists of settings, the node and the thread; no camera is powered before something reads. NULL when done */
const char *hakios_lga_cam_live(void);

#endif /* _HAKIOS_LGA_CAM_LIVE_H_ */
