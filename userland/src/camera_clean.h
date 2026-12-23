/* SPDX-License-Identifier: MIT-0 */
/*
 * Noise taken out of camera_fast.c's pictures and their edges made clearer, in one go over the finished lines of Y and of Cb and Cr
 * (boot-arg cam_clean, camera_tuning.c). How much is noise is worked out, not chosen: from the sensor's two numbers
 * (camera_sensor.h), the frame's gain, the white balance, the colour matrix, the curve and how many samples a pixel is made of,
 * for each brightness; and more towards the corners, by what the shading's correction raises them.
 *
 *   Y          the difference to the mean of the 3 x 3 around it (1 2 1): what is under twice the noise is kept to a quarter, what
 *              is over it is an edge and is raised by up to six tenths, less the noisier the picture is; never more than six
 *              levels past the brightest and darkest around it, so that edges get no rims
 *   Cb and Cr  the mean of the sixteen around it, one and two pixels off, that are like it in both; one that is not is another
 *              colour's and is left out
 */
#ifndef CAMERA_CLEAN_H
#define CAMERA_CLEAN_H

#include "camera_isp.h"

#define CLEAN_BLOCK     16              /* pixels of Y that have one share of the shading */
#define CLEAN_BESIDE    4               /* bytes before a line's first and after its last that are read, copies of the outermost pixel */

struct isp_clean {
	uint8_t         luma[64], chroma[64];   /* under this it is noise, by Y / 4: quarters of a level; whole levels of Cb and Cr */
	int16_t         sharpen;                /* how much an edge is raised, 1/32768ths */
	float           noise[64][3];           /* Y's, Cb's and Cr's noise in levels: what the two were made from, for the test */
};

/* a pixel being the mean of SAMPLES red ones, as many blue and twice as many green */
void isp_clean_plan(struct isp_clean *c, const struct isp *isp, const struct hakios_camera_frame *f, float samples, bool video_range);
/* a line of Y from it and the two beside it; SHARE: each block's noise, 16 as worked out. Writes whole sixteens */
void isp_clean_y(const struct isp_clean *c, const uint8_t *const line[3], const uint8_t *share, uint8_t *out, uint32_t width);
/* a line of Cb and Cr from it, line[2], and two on each side; Y: the first of the two lines it belongs to */
void isp_clean_uv(const struct isp_clean *c, const uint8_t *const line[5], const uint8_t *y, const uint8_t *share, uint8_t *out, uint32_t width);

#endif /* CAMERA_CLEAN_H */
