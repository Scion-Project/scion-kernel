/* SPDX-License-Identifier: MIT-0 */
/*
 * One sensor chip behind a bus, as a phone's sensor driver uses it. A chip's file (hakios.icm45631.h and its neighbours) has
 * its registers, how it is started, read and stopped, and nothing about the phone: which bus, which address wire, how the
 * chip is mounted and who wants its samples are the driver's. Plain C with no kernel headers; tools/sensor-chips-test.sh
 * runs every chip's file against a model of that chip on the two wires of its bus.
 *
 * A sample is a struct hakios_sensor_sample in the units of sys/hakios.sensors.h that every phone's samples have, along the
 * chip's own axes: v[] and scale are the chip's to fill, the times are the driver's. Whoever includes this file or a chip's has
 * included <sys/hakios.sensors.h> before.
 *
 * Every function returns NULL when it is done, else why not, as a sentence for the log.
 */
#ifndef _HAKIOS_SENSOR_CHIP_H_
#define _HAKIOS_SENSOR_CHIP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SENSOR_BIT(type)        (1u << (type))  /* of a HAKIOS_SENSOR_* */
#define SENSOR_CHIP_SAMPLES     2               /* at most, from one read */

struct sensor_bus {
	/* one message: bytes written, then bytes read */
	const char *(*transfer)(void *ctx, uint8_t addr, const uint8_t *tx, size_t tx_n, uint8_t *rx, size_t rx_n);
	void (*wait_ms)(void *ctx, uint32_t ms);
	void *ctx;
};

struct sensor_chip {
	const char *name, *what;                /* the part, and what it measures */
	uint8_t address, id_reg, id;
	uint32_t types;                         /* SENSOR_BIT()s of what it can give; 0: only looked at */
	uint32_t least_ms;                      /* read no more often than this */
	/* measuring from now on: `types` of its own and no others. Also called to change them. `state` is the chip's */
	const char *(*start)(const struct sensor_bus *bus, void *state, uint32_t types);
	/* what is new, into out[]: *n samples, 0 if there is nothing yet */
	const char *(*read)(const struct sensor_bus *bus, void *state, struct hakios_sensor_sample out[SENSOR_CHIP_SAMPLES], unsigned *n);
	/* no longer measuring: the chip's lowest power with its supply on */
	const char *(*stop)(const struct sensor_bus *bus, void *state);
};

static inline const char *
sensor_read_regs(const struct sensor_bus *bus, uint8_t addr, uint8_t reg, uint8_t *out, size_t n)
{
	return bus->transfer(bus->ctx, addr, &reg, 1, out, n);
}

static inline const char *
sensor_write_reg(const struct sensor_bus *bus, uint8_t addr, uint8_t reg, uint8_t value)
{
	const uint8_t tx[2] = { reg, value };
	return bus->transfer(bus->ctx, addr, tx, 2, NULL, 0);
}

/* some bits of a register, the others as they are */
static inline const char *
sensor_set_bits(const struct sensor_bus *bus, uint8_t addr, uint8_t reg, uint8_t mask, uint8_t bits)
{
	uint8_t was = 0;
	const char *why = sensor_read_regs(bus, addr, reg, &was, 1);
	return why != NULL ? why : sensor_write_reg(bus, addr, reg, (uint8_t)((was & ~mask) | (bits & mask)));
}

/* is it the part this kernel knows. *id is what it said, 0 if it said nothing */
static inline const char *
sensor_identify(const struct sensor_bus *bus, const struct sensor_chip *chip, uint8_t *id)
{
	const char *why;
	*id = 0;
	why = sensor_read_regs(bus, chip->address, chip->id_reg, id, 1);
	if (why == NULL && *id != chip->id) {
		why = "another part than this kernel knows: left alone";
	}
	return why;
}

#endif /* _HAKIOS_SENSOR_CHIP_H_ */
