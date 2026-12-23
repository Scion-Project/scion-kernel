/* SPDX-License-Identifier: MIT-0 */
/*
 * The wires between the Tensor G5 and the Pixel 10's sensors: three pairs of pads of the always-on core's pin
 * controller, each moved by the main CPU itself as a slow I2C bus (hakios.soft_i2c.h). No I2C block of the main CPU's reaches
 * them; the blocks that do are the always-on core's (AoC). So this is for a kernel in which the AoC does not run. A pad on any other
 * function than the plain one is somebody else's: found before, the wires are not opened; found later, they are
 * left as they are, for good.
 */
#ifndef _HAKIOS_LGA_SENSOR_WIRES_H_
#define _HAKIOS_LGA_SENSOR_WIRES_H_

#include <stdbool.h>
#include <stdint.h>
#include <sys/hakios.sensors.h>
#include "hakios.sensor_chip.h"

enum lga_sensor_wires { LGA_WIRES_IMU, LGA_WIRES_MAG, LGA_WIRES_OTHERS, LGA_SENSOR_WIRES };

/*
 * Says how the two pads are, and makes them a bus: their inputs on, their pull-ups on. NULL when done. Only with the
 * chips' supplies on, and with lga_gpio=2. Opened once, however often it is called
 */
const char *hakios_lga_sensor_wires_open(enum lga_sensor_wires which);
/* both wires let go and their pulls as they were found */
void hakios_lga_sensor_wires_close(enum lga_sensor_wires which);
const struct sensor_bus *hakios_lga_sensor_wires_bus(enum lga_sensor_wires which);
/* somebody else has a pad of an open pair now: nothing of it is written any more */
bool hakios_lga_sensor_wires_lost(void);

#endif /* _HAKIOS_LGA_SENSOR_WIRES_H_ */
