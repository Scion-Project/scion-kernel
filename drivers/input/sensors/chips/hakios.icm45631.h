/* SPDX-License-Identifier: MIT-0 */
/*
 * TDK InvenSense's ICM-45631: accelerometer and gyroscope. Read as it stands, with no FIFO and no interrupt: the chip
 * keeps its newest sample of each in its registers, so a poll takes one message of twelve bytes.
 *
 * The samples have the units of the Galaxy S9's (hakios.ssp_motion.h), so everything behind them is the same:
 *   accelerometer   range 8 g: 32768 counts are 8 g, 4096 are 1 g; the sample's scale is 8
 *   gyroscope       range 1000 degrees a second: 32768 counts are 1000. The sample's count is 35 millionths of a degree a second
 *
 * Sources, facts only: TDK's register headers for the ICM-45686 and the ICM-45605, two chips of the same family (their
 * motion library, BSD-3-Clause; both have this same map), and TDK's product brief of the ICM-45631 (+-16 g, +-2000 dps: so
 * its codes for a range are the ones of the parts without the 32 g and 4000 dps ranges, in which both parts agree). There is
 * no public register map of the ICM-45631 itself. The reset and the filters' five settings: what the phone's own sensor firmware writes
 * to it, read by a separate reader (docs/pixel10-sensors.md). That it answers 0xe8 and gives 1 g at rest when it is read with this map:
 * Anders Madsen's Pixel 10 Pro port (MIT; NOTICE), a fact from its logs. The driver's step 2 says what gravity it measures.
 */
#ifndef _HAKIOS_ICM45631_H_
#define _HAKIOS_ICM45631_H_

#include "hakios.sensor_chip.h"

#define ICM45631_ADDR           0x68
#define ICM45631_REG_DATA       0x00            /* accelerometer x, y, z, gyroscope x, y, z: 16 bits each, low byte first */
#define ICM45631_REG_POWER      0x10            /* 1:0 the accelerometer, 3:2 the gyroscope: 0 off, 3 low noise */
#define  ICM45631_POWER_ACCEL   0x03
#define  ICM45631_POWER_GYRO    0x0c
#define ICM45631_REG_ACCEL      0x1b            /* 6:4 the range, 3:0 the rate */
#define ICM45631_REG_GYRO       0x1c            /* 7:4 the range, 3:0 the rate */
#define  ICM45631_RATE_100HZ    0x9             /* the same code for both */
#define  ICM45631_ACCEL_8G      0x2
#define  ICM45631_GYRO_1000DPS  0x2
#define ICM45631_REG_ID         0x72
#define ICM45631_REG_WINDOW     0x7c            /* the registers behind it: the address, high byte first, then the value */
#define ICM45631_REG_RESET      0x7f
#define  ICM45631_RESET         0x02            /* reads 1 until it is done */
#define  ICM45631_RESET_TRIES   3
#define ICM45631_ID             0xe8
#define ICM45631_NO_SAMPLE      INT16_MIN       /* what the registers hold before a sensor's first sample */
#define ICM45631_EMPTY          20              /* after this many reads without one, the chip was started over by something */
#define ICM45631_START_MS       80              /* the gyroscope takes 70 ms to its first good sample, the accelerometer 10 */
#define ICM45631_ACCEL_RANGE_G  8

struct icm45631 {
	uint32_t types;                         /* what measures */
	uint32_t empty;                         /* reads in a row without a sample */
};

/* some bits of a register behind the window. The chip needs 5 us after each address; the next message's first byte takes longer */
static inline const char *
icm45631_set_behind(const struct sensor_bus *bus, uint16_t reg, uint8_t mask, uint8_t bits)
{
	const uint8_t at[3] = { ICM45631_REG_WINDOW, (uint8_t)(reg >> 8), (uint8_t)reg };
	uint8_t was = 0;
	const char *why = bus->transfer(bus->ctx, ICM45631_ADDR, at, 3, NULL, 0);
	if (why == NULL) {
		why = sensor_read_regs(bus, ICM45631_ADDR, ICM45631_REG_WINDOW + 2, &was, 1);
	}
	if (why == NULL) {
		const uint8_t tx[4] = { at[0], at[1], at[2], (uint8_t)((was & ~mask) | bits) };
		why = bus->transfer(bus->ctx, ICM45631_ADDR, tx, 4, NULL, 0);
	}
	return why;
}

/* everything as after power on, whatever ran before; then the filters that keep faster shaking out of the samples */
static inline const char *
icm45631_reset(const struct sensor_bus *bus)
{
	static const struct { uint16_t reg; uint8_t mask, bits; } filters[] = {
		{ 0xa4a6, 0x60, 0x20 },         /* the gyroscope's anti-alias filter on */
		{ 0xa4ac, 0x07, 0x00 },         /* its low-pass filter: none besides */
		{ 0xa57b, 0x03, 0x01 },         /* the accelerometer's, the same two */
		{ 0xa583, 0x07, 0x00 },
		{ 0xa258, 0x10, 0x00 },         /* and its clock: not the low-power one */
	};
	uint8_t left = ICM45631_RESET;
	const char *why = sensor_write_reg(bus, ICM45631_ADDR, ICM45631_REG_RESET, ICM45631_RESET);
	for (int i = 0; why == NULL && (left & ICM45631_RESET); i++) {
		if (i == ICM45631_RESET_TRIES) {
			return "the chip does not come out of its reset";
		}
		bus->wait_ms(bus->ctx, 1);
		why = sensor_read_regs(bus, ICM45631_ADDR, ICM45631_REG_RESET, &left, 1);
	}
	for (size_t i = 0; why == NULL && i < sizeof(filters) / sizeof(filters[0]); i++) {
		why = icm45631_set_behind(bus, filters[i].reg, filters[i].mask, filters[i].bits);
	}
	return why;
}

static inline const char *
icm45631_start(const struct sensor_bus *bus, void *state, uint32_t types)
{
	struct icm45631 *s = state;
	const uint8_t accel = ICM45631_ACCEL_8G << 4 | ICM45631_RATE_100HZ, gyro = ICM45631_GYRO_1000DPS << 4 | ICM45631_RATE_100HZ;
	const uint8_t power = (types & SENSOR_BIT(HAKIOS_SENSOR_ACCEL) ? ICM45631_POWER_ACCEL : 0) |
	    (types & SENSOR_BIT(HAKIOS_SENSOR_GYRO) ? ICM45631_POWER_GYRO : 0);
	uint8_t set[2] = { 0, 0 };

	*s = (struct icm45631){ .types = 0 };
	const char *why = icm45631_reset(bus);
	if (why == NULL) {
		why = sensor_set_bits(bus, ICM45631_ADDR, ICM45631_REG_ACCEL, 0x7f, accel);
	}
	if (why == NULL) {
		why = sensor_write_reg(bus, ICM45631_ADDR, ICM45631_REG_GYRO, gyro);
	}
	if (why == NULL) {
		why = sensor_read_regs(bus, ICM45631_ADDR, ICM45631_REG_ACCEL, set, 2);
	}
	if (why == NULL && ((set[0] & 0x7f) != accel || set[1] != gyro)) {
		why = "the chip did not keep its ranges: not started";
	}
	if (why == NULL) {
		why = sensor_set_bits(bus, ICM45631_ADDR, ICM45631_REG_POWER, ICM45631_POWER_ACCEL | ICM45631_POWER_GYRO, power);
	}
	if (why == NULL) {
		bus->wait_ms(bus->ctx, ICM45631_START_MS);
		s->types = types;
	}
	return why;
}

static inline const char *
icm45631_stop(const struct sensor_bus *bus, void *state)
{
	((struct icm45631 *)state)->types = 0;
	return sensor_set_bits(bus, ICM45631_ADDR, ICM45631_REG_POWER, ICM45631_POWER_ACCEL | ICM45631_POWER_GYRO, 0);
}

/* 1000 dps / 32768 is one of the chip's counts, 35 / 1000000 dps one of the sample's */
static inline int32_t
icm45631_gyro_count(int16_t raw)
{
	return (int32_t)((int64_t)raw * 1000 * 1000000 / (32768 * 35));
}

static inline const char *
icm45631_read(const struct sensor_bus *bus, void *state, struct hakios_sensor_sample out[SENSOR_CHIP_SAMPLES], unsigned *n)
{
	struct icm45631 *s = state;
	const bool accel = s->types & SENSOR_BIT(HAKIOS_SENSOR_ACCEL), gyro = s->types & SENSOR_BIT(HAKIOS_SENSOR_GYRO);
	const unsigned first = accel ? 0 : 6, end = gyro ? 12 : 6;      /* only what is wanted: each byte is 40 us of the wires */
	uint8_t b[12];
	int16_t raw[6] = { ICM45631_NO_SAMPLE, 0, 0, ICM45631_NO_SAMPLE, 0, 0 };

	*n = 0;
	if (!accel && !gyro) {
		return NULL;
	}
	const char *why = sensor_read_regs(bus, ICM45631_ADDR, (uint8_t)(ICM45631_REG_DATA + first), b + first, end - first);
	if (why != NULL) {
		return why;
	}
	for (unsigned i = first / 2; i < end / 2; i++) {
		raw[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8);
	}
	if (raw[0] != ICM45631_NO_SAMPLE) {
		out[(*n)++] = (struct hakios_sensor_sample){ .type = HAKIOS_SENSOR_ACCEL, .scale = ICM45631_ACCEL_RANGE_G,
			.v = { raw[0], raw[1], raw[2] } };
	}
	if (raw[3] != ICM45631_NO_SAMPLE) {
		out[(*n)++] = (struct hakios_sensor_sample){ .type = HAKIOS_SENSOR_GYRO,
			.v = { icm45631_gyro_count(raw[3]), icm45631_gyro_count(raw[4]), icm45631_gyro_count(raw[5]) } };
	}
	s->empty = *n > 0 ? 0 : s->empty + 1;
	return s->empty < ICM45631_EMPTY ? NULL : "no samples for a long time: the chip does not measure";
}

static const struct sensor_chip icm45631_chip = {
	.name = "ICM-45631", .what = "accelerometer and gyroscope", .address = ICM45631_ADDR, .id_reg = ICM45631_REG_ID, .id = ICM45631_ID,
	.types = SENSOR_BIT(HAKIOS_SENSOR_ACCEL) | SENSOR_BIT(HAKIOS_SENSOR_GYRO), .least_ms = 10,
	.start = icm45631_start, .read = icm45631_read, .stop = icm45631_stop,
};

#endif /* _HAKIOS_ICM45631_H_ */
