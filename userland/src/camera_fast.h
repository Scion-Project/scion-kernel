/* SPDX-License-Identifier: MIT-0 */
/*
 * The software ISP's pictures made eight pixels at a time (NEON): what camera_isp.c's render paths make one by one, for frames
 * of twelve million samples thirty times a second. Used where isp->fast is set (camera_tuning.c: the Pixel 10's cameras,
 * cam_fast=0 against it); the Galaxy S9's pictures are made as they were.
 *
 * One way for every size. A line of the picture lies between two lines of a source, which is what fits the size best:
 *   every sample    a picture finer than the sensor's 2 x 2 cells: photographs, 4K, zoom. The two colours a sample lacks are
 *                   the mean of the nearest that have them, as in isp_render_full_nv12()
 *   cells           one colour from each 2 x 2: the usual moving picture
 *   cells together  2 x 2, 4 x 4 or 8 x 8 cells' mean: small pictures, which taking the nearest cell made noisy and jagged
 * Then for each pixel, as pixel() in camera_isp.c has it: shading and white balance, the cut at the least-gained colour's
 * white, the colour matrix, the curve, BT.601. Whole numbers of 16 bits, so a level can be one off camera_isp.c's.
 */
#ifndef CAMERA_FAST_H
#define CAMERA_FAST_H

#include "camera_isp.h"

/* rows from first_row (even) to end_row, NV12, as isp_render_nv12(); false and nothing drawn: not here, or no memory */
isp_draw isp_fast_nv12;

#endif /* CAMERA_FAST_H */
