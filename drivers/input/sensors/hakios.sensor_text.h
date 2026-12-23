/* SPDX-License-Identifier: MIT-0 */
/*
 * A sample as a line for the log, in units a person can check: lying still, face up, the accelerometer says "0 0 1000 mg".
 * Plain C but for snprintf(), which whoever includes this has, with <sys/hakios.sensors.h>, from before.
 */
#ifndef _HAKIOS_SENSOR_TEXT_H_
#define _HAKIOS_SENSOR_TEXT_H_

#include <stddef.h>
#include <stdint.h>

static inline const char *
sensor_type_name(uint32_t type)
{
	static const char *const name[] = { "none", "accelerometer", "gyroscope", "magnetometer", "barometer", "light", "proximity" };
	return type < sizeof(name) / sizeof(name[0]) ? name[type] : "unknown";
}

/* counts of the sample's into thousandths of a g, thousandths of a degree a second, nanotesla (sys/hakios.sensors.h) */
static inline void
sensor_describe(const struct hakios_sensor_sample *s, char *line, size_t n)
{
	int64_t v[3] = { s->v[0], s->v[1], s->v[2] };
	const char *unit = "";

	switch (s->type) {
	case HAKIOS_SENSOR_PRESSURE:
		snprintf(line, n, "%s: %d Pa, chip at %d hundredths of a degree", sensor_type_name(s->type), (int)(v[0] * 100 / 4096), (int)v[1]);
		return;
	case HAKIOS_SENSOR_LIGHT:
		snprintf(line, n, "%s: %d lux, the display's own light in it", sensor_type_name(s->type), (int)v[0]);
		return;
	case HAKIOS_SENSOR_PROXIMITY:
		snprintf(line, n, "%s: %s, %d", sensor_type_name(s->type), v[0] ? "near" : "far", (int)v[1]);
		return;
	case HAKIOS_SENSOR_ACCEL:
		unit = "mg";
		break;
	case HAKIOS_SENSOR_GYRO:
		unit = "thousandths of a degree a second";
		break;
	case HAKIOS_SENSOR_MAG:
		unit = "nT";
		break;
	default:
		break;
	}
	for (int i = 0; i < 3; i++) {
		v[i] = s->type == HAKIOS_SENSOR_ACCEL ? v[i] * s->scale * 1000 / 32768 : s->type == HAKIOS_SENSOR_GYRO ? v[i] * 35 / 1000 :
		    s->type == HAKIOS_SENSOR_MAG ? v[i] * 15 : v[i];
	}
	snprintf(line, n, "%s: %d %d %d %s", sensor_type_name(s->type), (int)v[0], (int)v[1], (int)v[2], unit);
}

#endif /* _HAKIOS_SENSOR_TEXT_H_ */
