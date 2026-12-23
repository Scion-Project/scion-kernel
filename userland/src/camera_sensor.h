/* SPDX-License-Identifier: MIT-0 */
/*
 * What the picture's processor (camera_isp.c) has to know of a camera's sensor when no tuning file says it: one table, a row
 * for each camera, found by the sensor's own number, which the kernel puts in the frame's header.
 *
 *   camera_sensor_find()     the row for a frame, or NULL: the header gives no number (the Galaxy S9's and the POCO's
 *                            kernels), and everything stays as it is without a row
 *   camera_light()           the colour of daylight or of a lamp of this temperature, as CIE XYZ
 *   camera_sensor_sees()     that light as the sensor sees it: red over green and blue over green
 *   camera_sensor_matrix()   the colour matrix under it: white-balanced camera RGB to linear sRGB, each row's sum 1
 *   camera_sensor_tuning()   both, for the temperatures the processor blends between, as a tuning like a file's
 *
 * Plain C, tested on a computer (tools/camera-sensor-test.sh). No picture of a phone has been through it.
 */
#ifndef CAMERA_SENSOR_H
#define CAMERA_SENSOR_H

#include <stdbool.h>
#include <stdint.h>
#include "camera_isp.h"

#define CAMERA_MODEL            0u      /* where in the header's reserved[] the sensor's own number is, 0 when it is not said */

struct camera_sensor {
	uint32_t        model, sensor;          /* the sensor's own number; the camera's (the telephoto and the front have the same sensor) */
	const char      *name;                  /* its tuning file's: camera-<name>.isp */
	/*
	 * CIE XYZ to the camera's own RGB, by rows, under a filament lamp (CIE A, 2856 K) and under daylight (D65, 6504 K): what
	 * a DNG file calls ColorMatrix1 and ColorMatrix2.
	 */
	float           lamp[9], day[9];
	/*
	 * The noise in one sample, white being 1: its square is noise[0] x the sample's level x the gain + noise[1] x the gain squared.
	 */
	float           noise[2];
	struct isp_loops loops;                 /* the exposure's and the white balance's limits: see the table */
};

#define CAMERA_LAMP_K           2856.0f
#define CAMERA_DAY_K            6504.0f

/*
 * Source: the matrices that a DNG of the "Google Pixel 10 Wide / Ultrawide / Telephoto / Front Camera" gets from Adobe's DNG
 * converter, as published in AltRaw (github.com/zidage/AltRaw, Apache-2.0, camera_matrices.hpp at abcab50b). Numbers only.
 * They are of the model, not of one phone, and measured by somebody else with raw files of Android's camera: whether these
 * frames are the same to them (black level, no colour correction in the sensor) is for the first picture of a grey card to say.
 *
 * The noise: two groups of numbers in the phone's own camera library, read by a separate reader; that they are these two is a guess
 * by their size. The limits follow from them and from the modes (drivers/camera/lga/sensor/), and tools/camera-loops-test.sh works
 * them out again:
 *   lines_least   the shortest the sensor takes. Asked for less, it would give this, and the loop would wait for ever
 *   gain_first    where the noise of a middle grey (0.15 of white) is an eighth of it: from there on, frames get longer
 *   digital_most  ... and at the sensor's most and this, a third
 *   red_, blue_   what the matrices above give between 2300 and 12000 K, and a quarter more either way for one module's own
 *   lux_first     GUESS: the main camera's is the usual one; the others' by how much light one of their pixels gets for the same
 *                 scene: the lens's f-number (Google's published 1.7, 2.2, 2.2, 3.1), the pixel's size, and the light that fills it
 *                 (one over noise[0]). Only a tuning file with ranges of it would notice
 *   near          the sensor's gain goes in steps of up to 1/32, its digital gain makes up the rest but for the rounding
 */
#define NEAR            (1 / 64.0f)
#define PATIENCE        30
static const struct camera_sensor camera_sensors[] = {
	{ 0x08e8, 1, "gn8",                     /* Samsung GN8, the main camera */
	  { 1.3119f, -0.7178f, 0.0296f, -0.2560f, 1.1743f, 0.0879f, 0.0224f, 0.1586f, 0.5830f },
	  { 1.1862f, -0.5171f, -0.0979f, -0.2529f, 1.1618f, 0.0995f, 0.0109f, 0.1851f, 0.4873f },
	  { 5.1e-5f, 5e-9f },
	  { .lines_least = 16, .gain_first = 44, .digital_most = 4, .red_least = 0.83f, .red_most = 2.9f, .blue_least = 0.89f, .blue_most = 3.57f,
	    .lux_first = 197, .near = NEAR, .patience = PATIENCE } },
	{ 0x30a1, 2, "3j1-front",               /* Samsung 3J1 */
	  { 1.0230f, -0.4678f, -0.0139f, -0.3166f, 1.1763f, 0.1564f, -0.0152f, 0.2119f, 0.5991f },
	  { 0.9308f, -0.3244f, -0.0951f, -0.3560f, 1.2250f, 0.1434f, -0.0373f, 0.2407f, 0.5297f },
	  { 1.6e-4f, 7.1e-8f },
	  { .lines_least = 4, .gain_first = 14, .digital_most = 4, .red_least = 0.89f, .red_most = 3.35f, .blue_least = 0.85f, .blue_most = 3.22f,
	    .lux_first = 203, .near = NEAR, .patience = PATIENCE } },
	{ 0x0712, 3, "imx712",                  /* Sony IMX712, the ultra-wide */
	  { 1.0702f, -0.5190f, 0.0655f, -0.2346f, 1.0409f, 0.2247f, 0.0136f, 0.1063f, 0.5643f },
	  { 1.0035f, -0.4060f, -0.0703f, -0.3922f, 1.2066f, 0.2079f, -0.0361f, 0.1385f, 0.5506f },
	  { 2.0e-4f, 1.2e-7f },
	  { .lines_least = 1, .gain_first = 11, .digital_most = 4, .red_least = 0.84f, .red_most = 3.26f, .blue_least = 0.94f, .blue_most = 4.15f,
	    .lux_first = 206, .near = NEAR, .patience = PATIENCE } },
	{ 0x30a1, 4, "3j1-tele",                /* Samsung 3J1 behind the telephoto lens */
	  { 1.2227f, -0.6203f, 0.0377f, -0.2896f, 1.1226f, 0.1898f, -0.0020f, 0.1874f, 0.5772f },
	  { 1.1452f, -0.4308f, -0.1269f, -0.3555f, 1.2655f, 0.0937f, -0.0160f, 0.2118f, 0.5023f },
	  { 1.6e-4f, 7.5e-8f },
	  { .lines_least = 4, .gain_first = 14, .digital_most = 4, .red_least = 0.78f, .red_most = 2.9f, .blue_least = 0.86f, .blue_most = 3.3f,
	    .lux_first = 157, .near = NEAR, .patience = PATIENCE } },
};
#undef NEAR
#undef PATIENCE

/* GUESS, for a sensor no row is about, or to compare with (cam_colour=2): a phone camera's usual strength, no one's in particular */
static const float camera_sensor_guess[9] = { 1.60f, -0.40f, -0.20f, -0.30f, 1.50f, -0.20f, -0.05f, -0.55f, 1.60f };

const struct camera_sensor *camera_sensor_find(const struct hakios_camera_frame *f);
void camera_light(float kelvin, float xyz[3]);
void camera_sensor_sees(const struct camera_sensor *s, float kelvin, float *red, float *blue);
bool camera_sensor_matrix(const struct camera_sensor *s, float kelvin, float m[9]);
/* memory of its own, for isp->tuning (camera_isp.c frees it with the next); no lens shading. NULL without memory */
struct isp_tuning *camera_sensor_tuning(const struct camera_sensor *s);

#endif /* CAMERA_SENSOR_H */
