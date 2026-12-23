/* SPDX-License-Identifier: MIT-0 */
/*
 * Goertek Microelectronics' SPL07-003: barometer. It measures by itself four times a second, the pressure eight times over
 * each time (about 74 ms of work a second), and a read takes what is new.
 *
 * What it gives is a raw pressure and a raw temperature; the pressure is worked out from both with the chip's own twelve
 * coefficients, set in the factory and read once. The sample is in the Galaxy S9's unit (hakios.ssp_baro.h), 1/4096 hPa; its
 * second value is the chip's temperature in hundredths of a degree, for the log.
 *
 * Source, facts only: Goermicro's data sheet SPL07-003, version 1.0 (the register map, the coefficients' places and signs, the
 * scale factors, the formula). That the phone's chip answers at this address: Anders Madsen's Pixel 10 Pro port (MIT; NOTICE).
 */
#ifndef _HAKIOS_SPL07_H_
#define _HAKIOS_SPL07_H_

#include "hakios.sensor_chip.h"

#define SPL07_ADDR              0x77            /* its address pin high; 0x76 if low */
#define SPL07_REG_DATA          0x00            /* pressure, temperature: 24 bits each, signed, high byte first */
#define SPL07_REG_PRESSURE_SET  0x06            /* 7:4 how often (2: four times a second), 3:0 how many times over (3: eight) */
#define SPL07_REG_TEMP_SET      0x07            /* the same (0: once) */
#define  SPL07_PRESSURE_4HZ_X8  0x23
#define  SPL07_TEMP_4HZ_X1      0x20
#define SPL07_REG_MEASURE       0x08
#define  SPL07_COEFFICIENTS_OK  0x80
#define  SPL07_CHIP_OK          0x40
#define  SPL07_TEMP_NEW         0x20
#define  SPL07_PRESSURE_NEW     0x10
#define  SPL07_BOTH_ALWAYS      0x07            /* 2:0: 0 asleep, 7 both, again and again */
#define SPL07_REG_ID            0x0d
#define SPL07_ID                0x11
#define SPL07_REG_COEFFICIENTS  0x10
#define SPL07_COEFFICIENT_BYTES 21
#define SPL07_READY_MS          60              /* the data sheet has it ready 12 ms after power */
#define SPL07_READY_STEP_MS     5
#define SPL07_SCALE_X8          7864320
#define SPL07_SCALE_X1          524288
#define SPL07_Q                 28              /* the scaled readings: 2^28 is one */
#define SPL07_PA_Q              12              /* pressures while they are summed up: 2^12 is one pascal */

struct spl07 {
	int32_t c0, c1, c00, c10, c01, c11, c20, c21, c30, c31, c40;
	bool have_temp;
};

/* the low `bits` of v as a signed number */
static inline int32_t
spl07_signed(uint32_t v, unsigned bits)
{
	return (int32_t)(v << (32 - bits)) >> (32 - bits);
}

static inline void
spl07_coefficients(const uint8_t b[SPL07_COEFFICIENT_BYTES], struct spl07 *s)
{
#define PAIR(at) spl07_signed((uint32_t)b[at] << 8 | b[(at) + 1], 16)
	s->c0 = spl07_signed((uint32_t)b[0] << 4 | b[1] >> 4, 12);
	s->c1 = spl07_signed((uint32_t)(b[1] & 0xf) << 8 | b[2], 12);
	s->c00 = spl07_signed((uint32_t)b[3] << 12 | (uint32_t)b[4] << 4 | b[5] >> 4, 20);
	s->c10 = spl07_signed((uint32_t)(b[5] & 0xf) << 16 | (uint32_t)b[6] << 8 | b[7], 20);
	s->c01 = PAIR(8);
	s->c11 = PAIR(10);
	s->c20 = PAIR(12);
	s->c21 = PAIR(14);
	s->c30 = PAIR(16);
	s->c31 = spl07_signed((uint32_t)b[18] << 4 | b[19] >> 4, 12);
	s->c40 = spl07_signed((uint32_t)(b[19] & 0xf) << 8 | b[20], 12);
#undef PAIR
}

/* sum * x + c: a step of a polynomial, the sum and c in pascals of SPL07_PA_Q, x in SPL07_Q */
static inline int64_t
spl07_step(int64_t sum, int64_t x, int32_t c)
{
	return sum * x / (1ll << SPL07_Q) + (int64_t)c * (1 << SPL07_PA_Q);
}

/*
 * The data sheet's formula with p and t the readings over their scale factors:
 *   c00 + p (c10 + p (c20 + p (c30 + p c40))) + t (c01 + p (c11 + p (c21 + p c31)))
 * in pascals. No sum or product here passes 2^62, whatever the readings and the coefficients.
 */
static inline int32_t
spl07_pressure(const struct spl07 *s, int32_t raw_p, int32_t raw_t)
{
	const int64_t p = (int64_t)raw_p * (1ll << SPL07_Q) / SPL07_SCALE_X8, t = (int64_t)raw_t * (1ll << SPL07_Q) / SPL07_SCALE_X1;
	int64_t a = spl07_step(0, p, s->c40), b = spl07_step(0, p, s->c31);

	a = spl07_step(a, p, s->c30);
	a = spl07_step(a, p, s->c20);
	a = spl07_step(a, p, s->c10);
	a = spl07_step(a, p, s->c00);
	b = spl07_step(b, p, s->c21);
	b = spl07_step(b, p, s->c11);
	b = spl07_step(b, p, s->c01);
	/* pascals of 2^12 are 1/4096 Pa: a hundredth of that many are 1/4096 hPa */
	return (int32_t)((a + b * t / (1ll << SPL07_Q)) / 100);
}

/* c0 / 2 + c1 t, in hundredths of a degree */
static inline int32_t
spl07_temperature(const struct spl07 *s, int32_t raw_t)
{
	return s->c0 * 50 + (int32_t)((int64_t)s->c1 * raw_t * 100 / SPL07_SCALE_X1);
}

static inline const char *
spl07_start(const struct sensor_bus *bus, void *state, uint32_t types)
{
	struct spl07 *s = state;
	uint8_t ready = 0, b[SPL07_COEFFICIENT_BYTES];
	const char *why = NULL;

	(void)types;
	for (uint32_t ms = 0; why == NULL; ms += SPL07_READY_STEP_MS) {
		why = sensor_read_regs(bus, SPL07_ADDR, SPL07_REG_MEASURE, &ready, 1);
		if (why != NULL || (ready & (SPL07_COEFFICIENTS_OK | SPL07_CHIP_OK)) == (SPL07_COEFFICIENTS_OK | SPL07_CHIP_OK)) {
			break;
		}
		if (ms >= SPL07_READY_MS) {
			why = "the chip does not get ready";
			break;
		}
		bus->wait_ms(bus->ctx, SPL07_READY_STEP_MS);
	}
	if (why == NULL) {
		why = sensor_read_regs(bus, SPL07_ADDR, SPL07_REG_COEFFICIENTS, b, sizeof(b));
	}
	if (why == NULL) {
		spl07_coefficients(b, s);
		s->have_temp = false;
		why = sensor_write_reg(bus, SPL07_ADDR, SPL07_REG_PRESSURE_SET, SPL07_PRESSURE_4HZ_X8);
	}
	if (why == NULL) {
		why = sensor_write_reg(bus, SPL07_ADDR, SPL07_REG_TEMP_SET, SPL07_TEMP_4HZ_X1);
	}
	if (why == NULL) {
		why = sensor_write_reg(bus, SPL07_ADDR, SPL07_REG_MEASURE, SPL07_BOTH_ALWAYS);
	}
	return why;
}

static inline const char *
spl07_stop(const struct sensor_bus *bus, void *state)
{
	(void)state;
	return sensor_write_reg(bus, SPL07_ADDR, SPL07_REG_MEASURE, 0);
}

static inline const char *
spl07_read(const struct sensor_bus *bus, void *state, struct hakios_sensor_sample out[SENSOR_CHIP_SAMPLES], unsigned *n)
{
	struct spl07 *s = state;
	uint8_t status = 0, b[6];

	*n = 0;
	const char *why = sensor_read_regs(bus, SPL07_ADDR, SPL07_REG_MEASURE, &status, 1);
	if (why != NULL) {
		return why;
	}
	if ((status & SPL07_BOTH_ALWAYS) != SPL07_BOTH_ALWAYS) {
		return "the chip no longer measures: it started over";
	}
	s->have_temp = s->have_temp || (status & SPL07_TEMP_NEW) != 0;
	if (!(status & SPL07_PRESSURE_NEW) || !s->have_temp) {
		return NULL;
	}
	why = sensor_read_regs(bus, SPL07_ADDR, SPL07_REG_DATA, b, sizeof(b));
	if (why == NULL) {
		const int32_t raw_p = spl07_signed((uint32_t)b[0] << 16 | (uint32_t)b[1] << 8 | b[2], 24);
		const int32_t raw_t = spl07_signed((uint32_t)b[3] << 16 | (uint32_t)b[4] << 8 | b[5], 24);
		out[(*n)++] = (struct hakios_sensor_sample){ .type = HAKIOS_SENSOR_PRESSURE,
			.v = { spl07_pressure(s, raw_p, raw_t), spl07_temperature(s, raw_t) } };
	}
	return why;
}

static const struct sensor_chip spl07_chip = {
	.name = "SPL07-003", .what = "barometer", .address = SPL07_ADDR, .id_reg = SPL07_REG_ID, .id = SPL07_ID,
	.types = SENSOR_BIT(HAKIOS_SENSOR_PRESSURE), .least_ms = 250,
	.start = spl07_start, .read = spl07_read, .stop = spl07_stop,
};

#endif /* _HAKIOS_SPL07_H_ */
