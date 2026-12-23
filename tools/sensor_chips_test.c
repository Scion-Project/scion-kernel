/* SPDX-License-Identifier: MIT-0 */
/*
 * The sensor chips' files (drivers/input/sensors/chips) against a model of each chip (tools/sensors/), over the software I2C master and
 * two wires. What comes out is put through the conversions of the S9's sensors, as every sample on its way to iOS is, so
 * the units are the same or the numbers here are wrong. tools/sensor-chips-test.sh
 */
#include <math.h>
#include <stdlib.h>
#include <sys/hakios.sensors.h>
#include "hakios.icm45631.h"
#include "hakios.mmc5616.h"
#include "hakios.spl07.h"
#include "hakios.tmd3743.h"
#include "hakios.soft_i2c.h"
#include "hakios.ssp_baro.h"
#include "hakios.ssp_mag.h"
#include "hakios.ssp_motion.h"
#include "sensors/icm45631_model.h"
#include "sensors/mmc5616_model.h"
#include "sensors/spl07_model.h"
#include "sensors/tmd3743_model.h"

#define CHECK(ok) do { \
	if (!(ok)) { \
		fprintf(stderr, "sensor_chips_test: line %d: %s\n", __LINE__, #ok); \
		exit(1); \
	} \
} while (0)
#define NEAR(a, b, by) (fabs((double)(a) - (double)(b)) <= (by))

static struct wire w;
static void set(void *ctx, enum soft_i2c_wire wire, bool high) { wire_set(ctx, wire == SOFT_I2C_CLOCK, high); }
static bool get(void *ctx, enum soft_i2c_wire wire) { return wire_get(ctx, wire == SOFT_I2C_CLOCK); }
static void wait_us(void *ctx, uint32_t us) { wire_wait(ctx, us); }
static const struct soft_i2c wires = { set, get, wait_us, &w };

static const char *
transfer(void *ctx, uint8_t addr, const uint8_t *tx, size_t tx_n, uint8_t *rx, size_t rx_n)
{
	(void)ctx;
	return soft_i2c_transfer(&wires, addr, tx, tx_n, rx, rx_n);
}
static void wait_ms(void *ctx, uint32_t ms) { (void)ctx; w.now_us += ms * 1000; }
static const struct sensor_bus bus = { transfer, wait_ms, NULL };

static struct hakios_sensor_sample out[SENSOR_CHIP_SAMPLES];
static unsigned n;

/* the chip recognised, alone on the wires; and what is said when it is another or not there */
static void
alone(const struct sensor_chip *chip, struct wire_chip *model)
{
	struct sensor_chip another = *chip;
	uint8_t id = 0;
	wire_init(&w);
	wire_add(&w, model);
	CHECK(sensor_identify(&bus, chip, &id) == NULL && id == chip->id);
	another.id ^= 1;
	CHECK(sensor_identify(&bus, &another, &id) != NULL && id == chip->id);
	model->gone = true;
	CHECK(sensor_identify(&bus, chip, &id) != NULL && id == 0);
	model->gone = false;
	CHECK(chip->least_ms >= 5 && chip->types != 0);
}

static void
test_imu(void)
{
	const uint32_t accel = SENSOR_BIT(HAKIOS_SENSOR_ACCEL), gyro = SENSOR_BIT(HAKIOS_SENSOR_GYRO);
	static struct icm_model m;
	struct icm45631 s = { 0 };
	icm_model_init(&m, &w.now_us);
	alone(&icm45631_chip, &m.chip);

	/* lying still, then turning: g and degrees a second come out as they are */
	CHECK(icm45631_start(&bus, &s, accel | gyro) == NULL);
	CHECK(m.resets == 1 && m.unready_writes == 0);
	CHECK((m.behind[0xa4a6] & 0x60) == 0x20 && (m.behind[0xa57b] & 3) == 1 && (m.behind[0xa4ac] & 7) == 0 && (m.behind[0xa583] & 7) == 0);
	CHECK((m.behind[0xa258] & 0x10) == 0);
	CHECK((m.behind[0xa4a6] & ~0x60) == 0x04 && (m.behind[0xa57b] & ~3) == 0x44);  /* the other bits as they were */
	CHECK((m.reg[0x1b] & 0xf) == 9 && (m.reg[0x1c] & 0xf) == 9);
	m.g[0] = -0.25; m.g[1] = 0.5; m.g[2] = 1;
	m.dps[0] = 10; m.dps[1] = -200; m.dps[2] = 999;
	CHECK(icm45631_read(&bus, &s, out, &n) == NULL && n == 2);
	CHECK(out[0].type == HAKIOS_SENSOR_ACCEL && out[1].type == HAKIOS_SENSOR_GYRO);
	for (int i = 0; i < 3; i++) {
		CHECK(NEAR(ssp_accel_mm_s2(out[0].v[i], out[0].scale), m.g[i] * 9807, 3));
		CHECK(NEAR(ssp_gyro_mdps(out[1].v[i]), m.dps[i] * 1000, 40));
	}
	/* past the range it stays at the end of it, and does not turn over */
	m.g[0] = 40; m.g[1] = -40; m.dps[0] = 5000; m.dps[1] = -5000;
	CHECK(icm45631_read(&bus, &s, out, &n) == NULL && n == 2);
	CHECK(out[0].v[0] > 32000 && out[0].v[1] < -32000 && NEAR(ssp_gyro_mdps(out[1].v[0]), 1000000, 100) && NEAR(ssp_gyro_mdps(out[1].v[1]), -1000000, 100));

	/* only the accelerometer: the gyroscope, the hungrier one, is off and says nothing */
	CHECK(icm45631_start(&bus, &s, accel) == NULL);
	CHECK((m.reg[0x10] & 0x0f) == 0x03);
	CHECK(icm45631_read(&bus, &s, out, &n) == NULL && n == 1 && out[0].type == HAKIOS_SENSOR_ACCEL && out[0].v[2] == 4096);
	CHECK(icm45631_start(&bus, &s, gyro) == NULL);
	CHECK((m.reg[0x10] & 0x0f) == 0x0c);
	CHECK(icm45631_read(&bus, &s, out, &n) == NULL && n == 1 && out[0].type == HAKIOS_SENSOR_GYRO);

	/* before the first sample there is none, not a fall of 8 g */
	CHECK(icm45631_start(&bus, &s, accel | gyro) == NULL);
	m.accel_since = m.gyro_since = w.now_us;
	CHECK(icm45631_read(&bus, &s, out, &n) == NULL && n == 0);

	/* a chip that lost its power for a moment has none ever again: said, so that it is started again */
	const char *why = NULL;
	m.reg[0x10] = 0;
	for (int i = 0; i < 40 && why == NULL; i++) {
		why = icm45631_read(&bus, &s, out, &n);
		CHECK(n == 0 && (i > 5 || why == NULL));
	}
	CHECK(why != NULL && icm45631_start(&bus, &s, accel) == NULL && icm45631_read(&bus, &s, out, &n) == NULL && n == 1);

	CHECK(icm45631_stop(&bus, &s) == NULL && (m.reg[0x10] & 0x0f) == 0);
	CHECK(icm45631_read(&bus, &s, out, &n) == NULL && n == 0);
	CHECK(icm45631_start(&bus, &s, accel) == NULL);
	m.chip.gone = true;
	CHECK(icm45631_read(&bus, &s, out, &n) != NULL && n == 0 && icm45631_start(&bus, &s, accel) != NULL);
	CHECK(w.broken == NULL);
}

static void
test_mag(void)
{
	static struct mmc_model m;
	struct mmc5616 s = { .same = 0 };
	int32_t ut[3];
	uint32_t accuracy;
	mmc_model_init(&m, &w.now_us);
	alone(&mmc5616_chip, &m.chip);

	m.ut[0] = 20; m.ut[1] = -45.5; m.ut[2] = 1200;
	CHECK(mmc5616_start(&bus, &s, mmc5616_chip.types) == NULL);
	CHECK(m.set == 1);
	CHECK(mmc5616_read(&bus, &s, out, &n) == NULL && n == 1 && out[0].type == HAKIOS_SENSOR_MAG);
	CHECK(shub_hid_mag(out[0].v, ut, &accuracy) && accuracy == 0);
	for (int i = 0; i < 3; i++) {
		CHECK(NEAR(ut[i] / 65536.0, m.ut[i], 0.03));
	}
	/* every read takes the measurement the read before asked for */
	for (int i = 0; i < 200; i++) {
		m.ut[0] = i;
		wait_ms(NULL, mmc5616_chip.least_ms);
		CHECK(mmc5616_read(&bus, &s, out, &n) == NULL && n == 1);
		if (i > 1) {
			CHECK(NEAR(out[0].v[0] * 0.015, i - 1, 0.03));
		}
	}
	CHECK(m.unset_measures == 0 && m.other_writes == 0);
	/* a chip that no longer measures is not a field that holds still */
	const char *why = NULL;
	m.frozen = true;
	for (int i = 0; i < 60 && why == NULL; i++) {
		wait_ms(NULL, 20);
		why = mmc5616_read(&bus, &s, out, &n);
	}
	CHECK(why != NULL && n == 0);
	CHECK(mmc5616_stop(&bus, &s) == NULL);
	m.chip.gone = true;
	CHECK(mmc5616_start(&bus, &s, mmc5616_chip.types) != NULL && mmc5616_read(&bus, &s, out, &n) != NULL && n == 0);
	CHECK(w.broken == NULL);
}

static uint32_t seed = 1;
static int
random_in(int low, int high)
{
	seed = seed * 1103515245 + 12345;
	return low + (int)((seed >> 8) % (uint32_t)(high - low + 1));
}

static void
test_baro(void)
{
	static struct spl_model m;
	struct spl07 s = { 0 };
	int32_t kpa;
	wire_init(&w);
	spl_model_init(&m, &w.now_us);
	alone(&spl07_chip, &m.chip);

	CHECK(spl07_start(&bus, &s, spl07_chip.types) == NULL);
	CHECK(w.now_us - m.power_at > 40000);                           /* waited for the coefficients */
	CHECK(spl07_read(&bus, &s, out, &n) == NULL && n == 0);         /* nothing measured yet */
	wait_ms(NULL, 260);
	CHECK(spl07_read(&bus, &s, out, &n) == NULL && n == 1 && out[0].type == HAKIOS_SENSOR_PRESSURE);
	const double pa = spl_pascal(&m.coef, m.p, m.t);
	CHECK(pa > 90000 && pa < 105000);
	CHECK(shub_hid_pressure(out[0].v[0], &kpa) && NEAR(kpa / 65536.0 * 1000, pa, 0.2));
	CHECK(NEAR(out[0].v[1], (m.coef.c0 * 0.5 + m.coef.c1 * m.t) * 100, 2));
	CHECK(spl07_read(&bus, &s, out, &n) == NULL && n == 0);         /* the same one is not given twice */

	/* any coefficients and any readings: the same as the formula in floating point */
	for (int i = 0; i < 3000; i++) {
		spl_model_coef(&m, (struct spl_coef){ .c0 = random_in(-2048, 2047), .c1 = random_in(-2048, 2047), .c00 = random_in(-524288, 524287),
			.c10 = random_in(-524288, 524287), .c01 = random_in(-32768, 32767), .c11 = random_in(-32768, 32767),
			.c20 = random_in(-32768, 32767), .c21 = random_in(-32768, 32767), .c30 = random_in(-32768, 32767),
			.c31 = random_in(-2048, 2047), .c40 = random_in(-2048, 2047) });
		m.p = random_in(-1000, 1000) / 1000.0;
		m.t = random_in(-1000, 1000) / 1000.0;
		CHECK(spl07_start(&bus, &s, spl07_chip.types) == NULL);
		wait_ms(NULL, 260);
		CHECK(spl07_read(&bus, &s, out, &n) == NULL && n == 1);
		CHECK(NEAR(out[0].v[0] / 40.96, spl_pascal(&m.coef, m.p, m.t), 1));
		CHECK(NEAR(out[0].v[1] / 100.0, m.coef.c0 * 0.5 + m.coef.c1 * m.t, 0.05));
	}
	/* a chip that lost its power for a moment sleeps */
	m.reg[8] = 0;
	CHECK(spl07_read(&bus, &s, out, &n) != NULL && n == 0);
	CHECK(spl07_start(&bus, &s, spl07_chip.types) == NULL && (m.reg[8] & 7) == 7);
	CHECK(spl07_stop(&bus, &s) == NULL && (m.reg[8] & 7) == 0);
	m.never_ready = true;
	const uint64_t from = w.now_us;
	CHECK(spl07_start(&bus, &s, spl07_chip.types) != NULL && w.now_us - from < 100000 && (m.reg[8] & 7) == 0);
	CHECK(w.broken == NULL);
}

/* the next sample of this type within a second */
static bool
next_of(struct tmd3743 *s, uint32_t type, struct hakios_sensor_sample *got)
{
	for (int i = 0; i < 20; i++) {
		wait_ms(NULL, 50);
		CHECK(tmd3743_read(&bus, s, out, &n) == NULL);
		if (n == 1 && out[0].type == type) {
			*got = out[0];
			return true;
		}
	}
	return false;
}

static double
lux_of(const double l[5])
{
	const double sum = 1.156 * (-27.257599 * l[0] + 26.672212 * l[1] + 124.899590 * l[2] + 0.132850 * l[3] - 1.952329 * l[4]);
	const double ratio = l[2] > 0 ? l[0] / l[2] : 0;
	const double share = ratio < 2.4 || ratio > 5.2 ? 0 : ratio < 2.8 ? (ratio - 2.4) / 0.4 : ratio > 4.8 ? (5.2 - ratio) / 0.4 : 1;
	const double lux = share * sum + (1 - share) * 30 * l[4];
	return lux < 0 ? 0 : lux;
}

static void
test_light(void)
{
	const uint32_t light = SENSOR_BIT(HAKIOS_SENSOR_LIGHT), prox = SENSOR_BIT(HAKIOS_SENSOR_PROXIMITY);
	static struct tmd_model m;
	struct tmd3743 s = { .with_display = false };
	struct hakios_sensor_sample got;
	wire_init(&w);
	tmd_model_init(&m, &w.now_us);
	alone(&tmd3743_chip, &m.chip);

	/* a room, then a dark one, then sun: the gain finds its place, and lux is the weighted sum of the channels */
	static const double rooms[][5] = { { 10, 5, 2.8, 2, 12 }, { 0.2, 0.12, 0.05, 0.004, 0.3 }, { 900, 420, 260, 200, 1000 }, { 0, 0, 0, 0, 0 },
		{ 50, 1, 1, 1, 50 }, { 26, 12, 10, 3, 30 }, { 50, 12, 10, 3, 30 }, { 20, 12, 10, 3, 30 }, { 40, 1, 10, 3, 30 }, { 4, 0, 1, 0, 50 } };
	CHECK(tmd3743_start(&bus, &s, light) == NULL);
	CHECK(m.reg[0xb4] == 0x6b && m.reg[0xac] == 0x30);              /* the factory's trim and the other bits stay */
	for (unsigned r = 0; r < sizeof(rooms) / sizeof(rooms[0]); r++) {
		memcpy(m.light, rooms[r], sizeof(m.light));
		for (int i = 0; i < 12; i++) {
			CHECK(next_of(&s, HAKIOS_SENSOR_LIGHT, &got));
		}
		CHECK(NEAR(got.v[0], lux_of(rooms[r]), 1.01 + lux_of(rooms[r]) / 50) && got.v[1] == 0);
		CHECK(r != 3 || s.gain == 7);                           /* in the dark at its most, whatever the light was before */
	}
	CHECK(m.proxes == 0);                                           /* nobody asked: no infrared light */
	/* the chip's own corrections beside the counts, each its own channel's */
	memcpy(m.light, rooms[2], sizeof(m.light));
	memcpy(m.light_fix, (int8_t[5]){ 40, -40, 20, 100, -100 }, 5);
	for (int i = 0; i < 12; i++) {
		CHECK(next_of(&s, HAKIOS_SENSOR_LIGHT, &got));
	}
	CHECK(NEAR(got.v[0], lux_of(rooms[2]), 1 + lux_of(rooms[2]) / 50));

	/* both: they take turns and never run at once */
	CHECK(tmd3743_start(&bus, &s, light | prox) == NULL);
	for (int i = 0; i < 5; i++) {
		CHECK(next_of(&s, HAKIOS_SENSOR_LIGHT, &got));
		CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 0);
	}
	CHECK(m.at_once == 0);

	/* only proximity: a hand comes near, moves a little away, then goes */
	m.lights = 0;
	CHECK(tmd3743_start(&bus, &s, prox) == NULL);
	m.back = 1813 + 400;            /* 1346: not near yet */
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 0 && NEAR(got.v[1], 1346, 8));
	m.back = 1813 + 460;            /* 1548 */
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 1);
	m.back = 1813 + 300;            /* 1010: still near */
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 1);
	m.back = 1813 + 260;            /* 875: far */
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 0);
	m.back = 1813 + 300;
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 0);
	CHECK(m.lights == 0);
	/* a phone whose display sends less back: near counts from its own baseline, but not after one odd reading */
	m.back = 900;
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got));
	m.back = 1813 + 260;
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 0);
	m.back = 1400;
	for (int i = 0; i < 9; i++) {
		CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 0 && got.v[1] == 0);
	}
	m.back = 1400 + 460;
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && got.v[0] == 1 && NEAR(got.v[1], 1548, 10));
	/* its own correction */
	m.prox_fix = 60;
	CHECK(next_of(&s, HAKIOS_SENSOR_PROXIMITY, &got) && NEAR(got.v[1], 1548, 15));

	/* in step with the display: only while there are pulses. Without them, said after a while */
	const char *why = NULL;
	s.with_display = true;
	m.display = true;
	memcpy(m.light, rooms[2], sizeof(m.light));
	CHECK(tmd3743_start(&bus, &s, light) == NULL && s.with_display);
	for (int i = 0; i < 12; i++) {
		CHECK(next_of(&s, HAKIOS_SENSOR_LIGHT, &got));
	}
	CHECK(NEAR(got.v[0], lux_of(rooms[2]), 1 + lux_of(rooms[2]) / 50));
	/* 60 pictures a second; one sample of 1.6 ms, 3265.7 us after the picture's start; proximity 13.8 ms after it */
	CHECK((m.reg[0x43] | m.reg[0x44] << 8 | m.reg[0x45] << 16) == 11999 && m.reg[0x9d] == 0 && (m.reg[0x83] | m.reg[0x84] << 8) == 1151);
	CHECK((m.reg[0x49] | m.reg[0x4a] << 8 | m.reg[0x4b] << 16) == 2351 && (m.reg[0x4c] | m.reg[0x4d] << 8 | m.reg[0x4e] << 16) == 9936);
	m.display = false;
	CHECK(tmd3743_start(&bus, &s, light) == NULL);
	int reads = 0;
	for (; reads < 100 && why == NULL; reads++) {
		wait_ms(NULL, 50);
		why = tmd3743_read(&bus, &s, out, &n);
	}
	CHECK(why != NULL && reads > 10 && reads < 40);
	/* and set back to by itself it runs */
	s.with_display = false;
	CHECK(tmd3743_start(&bus, &s, light) == NULL && next_of(&s, HAKIOS_SENSOR_LIGHT, &got));

	CHECK(tmd3743_stop(&bus, &s) == NULL && m.reg[0x80] == 0);
	m.chip.gone = true;
	CHECK(tmd3743_start(&bus, &s, light) != NULL && tmd3743_read(&bus, &s, out, &n) != NULL && n == 0);
	CHECK(w.broken == NULL);
}

int
main(void)
{
	wire_init(&w);
	test_imu();
	test_mag();
	test_baro();
	test_light();
	puts("sensor_chips_test: all good");
	return 0;
}
