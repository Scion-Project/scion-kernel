/* SPDX-License-Identifier: MIT-0 */
/* What the factory measured of the module of the camera that is on (hakios.lga_factory.h), as far as lga_cam_factory= allows. */
#ifndef _HAKIOS_LGA_CAM_FACTORY_H_
#define _HAKIOS_LGA_CAM_FACTORY_H_

#include "hakios.lga_cam_seq.h"

/*
 * For the thread that has the camera on, after its sensor has answered and before its frames start: reads the module's memory
 * the first time in a run. A camera takes its pictures whatever comes of it.
 */
void hakios_lga_cam_factory(const struct lga_cam_board *board, unsigned cam);

#endif /* _HAKIOS_LGA_CAM_FACTORY_H_ */
