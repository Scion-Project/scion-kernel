/* SPDX-License-Identifier: MIT-0 */
/*
 * MEMSIC's MMC5616WA: magnetometer. Each measurement is asked for by one write and takes 6.6 ms; a read takes the result of
 * the one before and asks for the next, so between two reads the chip sleeps.
 *
 * The sample is in the Galaxy S9's unit (hakios.ssp_mag.h), 15 nT. Its accuracy is 0, "not calibrated": this is the field at the
 * chip, with that of the phone's own iron and magnets in it. iOS's compass finds and removes those itself as the phone is turned.
 *
 * Only one register is ever written, the one that asks for a measurement (with the chip's own set and reset before each, which takes
 * its offset away) or for the one set at the start.
 *
 * Source, facts only: MEMSIC's data sheet MMC5616WA, version 1.7 (the registers on its pages 9 to 17, the times on 27). The checks
 * for a chip that no longer measures are an idea of Anders Madsen's Pixel 10 Pro port (MIT; NOTICE), whose logs also show the chip
 * answering with this id and measuring.
 */
#ifndef _HAKIOS_MMC5616_H_
#define _HAKIOS_MMC5616_H_

#include <string.h>
#include "hakios.sensor_chip.h"

#define MMC5616_ADDR            0x30
#define MMC5616_REG_OUT         0x00            /* 9 bytes: bits 19:12 and 11:4 of x, y, z, then bits 3:0 of each in 7:4 */
#define MMC5616_OUT_BYTES       9
#define MMC5616_REG_CONTROL     0x1b
#define  MMC5616_MEASURE        0x21            /* bit 0 a measurement of the field, bit 5 set and reset before it */
#define  MMC5616_SET            0x08
#define MMC5616_REG_ID          0x39
#define MMC5616_ID              0x11
#define MMC5616_ZERO            524288          /* the 20-bit reading of no field */
#define MMC5616_SET_MS          1
#define MMC5616_MEASURE_MS      10
#define MMC5616_STUCK           50              /* this many readings the same to the bit: noise alone is some 24 counts */

struct mmc5616 {
	uint8_t last[MMC5616_OUT_BYTES];
	uint32_t same;
};

static inline const char *
mmc5616_start(const struct sensor_bus *bus, void *state, uint32_t types)
{
	*(struct mmc5616 *)state = (struct mmc5616){ .same = 0 };
	(void)types;
	const char *why = sensor_write_reg(bus, MMC5616_ADDR, MMC5616_REG_CONTROL, MMC5616_SET);
	if (why == NULL) {
		bus->wait_ms(bus->ctx, MMC5616_SET_MS);
		why = sensor_write_reg(bus, MMC5616_ADDR, MMC5616_REG_CONTROL, MMC5616_MEASURE);
	}
	if (why == NULL) {
		bus->wait_ms(bus->ctx, MMC5616_MEASURE_MS);
	}
	return why;
}

/* it only ever measures when asked: not asking is all there is to stopping it */
static inline const char *
mmc5616_stop(const struct sensor_bus *bus, void *state)
{
	(void)bus;
	(void)state;
	return NULL;
}

/* 16384 counts are 1 gauss = 100000 nT; one of the sample's counts is 15 nT */
static inline int32_t
mmc5616_count(const uint8_t b[MMC5616_OUT_BYTES], unsigned axis)
{
	int32_t raw = b[2 * axis] << 12 | b[2 * axis + 1] << 4 | b[6 + axis] >> 4;
	return (int32_t)((int64_t)(raw - MMC5616_ZERO) * 100000 / (16384 * 15));
}

static inline const char *
mmc5616_read(const struct sensor_bus *bus, void *state, struct hakios_sensor_sample out[SENSOR_CHIP_SAMPLES], unsigned *n)
{
	struct mmc5616 *s = state;
	uint8_t b[MMC5616_OUT_BYTES];

	*n = 0;
	const char *why = sensor_read_regs(bus, MMC5616_ADDR, MMC5616_REG_OUT, b, sizeof(b));
	if (why == NULL) {
		why = sensor_write_reg(bus, MMC5616_ADDR, MMC5616_REG_CONTROL, MMC5616_MEASURE);
	}
	if (why != NULL) {
		return why;
	}
	s->same = memcmp(b, s->last, sizeof(b)) == 0 ? s->same + 1 : 0;
	memcpy(s->last, b, sizeof(b));
	if (s->same >= MMC5616_STUCK) {
		return "the same reading for a long time: the chip does not measure";
	}
	out[(*n)++] = (struct hakios_sensor_sample){ .type = HAKIOS_SENSOR_MAG,
		.v = { mmc5616_count(b, 0), mmc5616_count(b, 1), mmc5616_count(b, 2), 0 } };
	return NULL;
}

static const struct sensor_chip mmc5616_chip = {
	.name = "MMC5616WA", .what = "magnetometer", .address = MMC5616_ADDR, .id_reg = MMC5616_REG_ID, .id = MMC5616_ID,
	.types = SENSOR_BIT(HAKIOS_SENSOR_MAG), .least_ms = 20,
	.start = mmc5616_start, .read = mmc5616_read, .stop = mmc5616_stop,
};

#endif /* _HAKIOS_MMC5616_H_ */
