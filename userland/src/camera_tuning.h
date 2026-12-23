/* SPDX-License-Identifier: MIT-0 */
/*
 * The colour tuning a camera's frames are developed with, and what of the scene's light it is picked by. For camera_device.c.
 */
#ifndef CAMERA_TUNING_H
#define CAMERA_TUNING_H

#include "camera_isp.h"

/* the tuning of the sensor this frame is of: a file's, else the sensor's row (camera_sensor.h), else none */
void camera_load_tuning(struct isp *isp, const struct hakios_camera_frame *f);
/*
 * Every frame: the tuning for this light (isp_tune()); before it, for a camera whose module says its shading, whether that
 * is in the raw frames at all, and its correction off if not.
 */
void camera_tune(struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw, float lux, float cct);
float camera_lux_index(const struct isp *isp, const struct hakios_camera_frame *f);
float camera_colour_temperature(const struct isp *isp);

#endif /* CAMERA_TUNING_H */
