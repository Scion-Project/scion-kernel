/*
 * drivers/input/ssp/sensors/hakios.shub_hid.h on this machine (tools/shub-hid-test.sh): the S9's environment sensors as iOS's HID
 * events, checked against lines the hub really logged (tools/shub-hid/recorded.txt), and the rule that nothing is
 * invented: an invalid reading gives no event, and nothing is sent before the first valid one.
 * Also the hub's samples taken apart byte by byte (hakios.ssp_motion.h and the four sensors' headers): little-endian,
 * signed where the hub's field is, each value at its offset.
 * usage: shub_hid_test RECORDED.txt
 * SPDX-License-Identifier: MIT-0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../drivers/input/ssp/sensors/hakios.shub_hid.h"
#include "../drivers/input/ssp/sensors/hakios.ssp_motion.h"

static int failures;

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static int64_t
sq(int64_t v)
{
	return v * v;
}

/* every hub line and console line of the recording that names a pressure, a field, a distance or a light */
static void
recorded(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512];
	int baro = 0, dump = 0, other = 0;

	if (f == NULL) {
		perror(path);
		exit(2);
	}
	while (fgets(line, sizeof(line), f) != NULL) {
		const char *p;
		int raw, whole, frac, x, y, z, acc, adc, lux, cct, temp;
		char near[8];

		if (line[0] == '#' || line[0] == '\n') {
			continue;
		}
		if ((p = strstr(line, "Sensor_Baro-")) != NULL) {
			int32_t fixed;

			CHECK(sscanf(p, "Sensor_Baro-%d,%d.%2d,", &raw, &whole, &frac) == 3);
			/* the hub's own hPa, to the hundredth, from the same raw value */
			CHECK(shub_hid_hpa_centi(raw) == whole * 100 + frac);
			CHECK(shub_hid_pressure(raw, &fixed));
			/* kPa in 16.16: within half a step of raw * 8 / 5 */
			CHECK(llabs((int64_t)fixed * 5 - (int64_t)raw * 8) <= 2);
			/* back to the hub's hundredths of a hPa (= thousandths of a kPa): the same, give or take the rounding */
			CHECK(llabs(((int64_t)fixed * 1000 + 32768) / 65536 - (whole * 100 + frac)) <= 1);
			/* a reading on earth: 30-110 kPa */
			CHECK(fixed >= 30 * 65536 && fixed <= 110 * 65536);
			baro++;
		} else if ((p = strstr(line, "magnetometer")) != NULL) {
			int32_t v[4], ut[3];
			uint32_t a;
			int64_t b2;

			CHECK(sscanf(p, "magnetometer x %d y %d z %d accuracy %d", &x, &y, &z, &acc) == 4);
			v[0] = x; v[1] = y; v[2] = z; v[3] = acc;
			CHECK(shub_hid_mag(v, ut, &a));
			CHECK(a == (uint32_t)acc);
			/* the field's size is the earth's (25-65 uT) at 0.015 uT a count: 54.3 uT here */
			b2 = sq(ut[0]) + sq(ut[1]) + sq(ut[2]);
			CHECK(b2 > sq(25LL * 65536) && b2 < sq(65LL * 65536));
			CHECK(ut[0] / 65536 == 28 && ut[1] / 65536 == 4 && ut[2] / 65536 == -46);
			dump++;
		} else if ((p = strstr(line, "barometer")) != NULL) {
			int32_t fixed;

			CHECK(sscanf(p, "barometer pressure %d temperature %d", &raw, &temp) == 2);
			CHECK(shub_hid_pressure(raw, &fixed));
			CHECK(shub_hid_hpa_centi(raw) == 101114);       /* 4141610 / 4096 = 1011.135 hPa */
			CHECK(fixed == 6626576);                        /* = 101.1135 kPa in 16.16: 4141610 * 8 / 5 */
			CHECK(fixed / 65536 == 101);
			dump++;
		} else if ((p = strstr(line, "proximity")) != NULL && strstr(line, "sensors:") != NULL) {
			uint32_t mask = 99;

			CHECK(sscanf(p, "proximity %7s adc %d", near, &adc) == 2);
			CHECK(strcmp(near, "far") == 0);
			CHECK(shub_hid_proximity(0, &mask) && mask == 0);
			dump++;
		} else if ((p = strstr(line, "light ")) != NULL && strstr(line, "sensors:") != NULL) {
			uint32_t l = 0;

			CHECK(sscanf(p, "light lux %d cct %d", &lux, &cct) == 2);
			CHECK(shub_hid_lux(lux, &l) && l == 370);
			CHECK(shub_hid_cct(cct) == 4430);
			dump++;
		} else if (strstr(line, "shub: hub says:") != NULL) {
			other++;        /* the hub's own debug lines of the other sensors (raw channels, not the samples) */
		} else {
			fprintf(stderr, "FAIL: a line of the recording no check reads: %s", line);
			failures++;
		}
	}
	fclose(f);
	CHECK(baro >= 28);
	CHECK(dump == 4);
	printf("recorded: %d barometer lines agree with the hub's own hPa, %d console samples convert, %d other hub lines\n",
	    baro, dump, other);
}

static void
invalid_is_not_sent(void)
{
	uint32_t u = 12345;
	int32_t i = 12345, v[4] = { 0, 0, 0, 0 }, ut[3] = { 7, 7, 7 };

	CHECK(!shub_hid_lux(-1, &u) && u == 12345);
	CHECK(!shub_hid_lux(INT32_MIN, &u) && u == 12345);
	CHECK(!shub_hid_lux((int32_t)SHUB_HID_LUX_MAX + 1, &u) && u == 12345);
	CHECK(shub_hid_lux(0, &u) && u == 0);                   /* darkness is a reading */
	CHECK(shub_hid_lux((int32_t)SHUB_HID_LUX_MAX, &u) && u == SHUB_HID_LUX_MAX);
	CHECK(shub_hid_cct(-1) == 0 && shub_hid_cct(999) == 0 && shub_hid_cct(20001) == 0 && shub_hid_cct(6500) == 6500);

	u = 5;
	CHECK(!shub_hid_proximity(2, &u) && u == 5);
	CHECK(!shub_hid_proximity(-1, &u) && u == 5);
	CHECK(!shub_hid_proximity(255, &u) && u == 5);
	CHECK(shub_hid_proximity(1, &u) && u == SHUB_HID_PROX_RECEIVER);

	CHECK(!shub_hid_pressure(0, &i) && i == 12345);
	CHECK(!shub_hid_pressure(-4096 * 1000, &i) && i == 12345);
	CHECK(!shub_hid_pressure(SHUB_HID_HPA_MIN * 4096 - 1, &i) && i == 12345);
	CHECK(!shub_hid_pressure(SHUB_HID_HPA_MAX * 4096 + 1, &i) && i == 12345);
	CHECK(!shub_hid_pressure(INT32_MAX, &i) && i == 12345);
	CHECK(shub_hid_pressure(SHUB_HID_HPA_MIN * 4096, &i) && i == SHUB_HID_HPA_MIN * 65536 / 10);   /* 30 kPa */
	CHECK(shub_hid_pressure(SHUB_HID_HPA_MAX * 4096, &i) && i == SHUB_HID_HPA_MAX * 65536 / 10);   /* 110 kPa */
	CHECK(shub_hid_pressure(700 * 4096, &i) && i == 70 * 65536);      /* 700 hPa, a town at 3000 m: 70 kPa */
	CHECK(shub_hid_pressure(4150272, &i) && i == 6640435);  /* sea level, 1013.25 hPa: 101.325 kPa */

	v[3] = 4;
	CHECK(!shub_hid_mag(v, ut, &u) && ut[0] == 7);
	v[3] = -1;
	CHECK(!shub_hid_mag(v, ut, &u) && ut[0] == 7);
	v[3] = 3;
	v[1] = 4900 * 1000 / 15 + 1;
	CHECK(!shub_hid_mag(v, ut, &u) && ut[0] == 7);
	v[1] = INT32_MIN;
	CHECK(!shub_hid_mag(v, ut, &u) && ut[0] == 7);
	v[1] = -(4900 * 1000 / 15);
	CHECK(shub_hid_mag(v, ut, &u) && u == 3 && ut[1] < 0);
}

/* the conversions over everything the hub's fields can hold: no overflow (the sanitizer would stop it), sign kept */
static void
ranges(void)
{
	for (int32_t c = INT16_MIN; c <= INT16_MAX; c++) {
		int32_t f = shub_hid_mag_fixed(c);
		int64_t exact = (int64_t)c * 98304;     /* times 100 */

		CHECK((c < 0) == (f < 0) || f == 0);
		CHECK(llabs((int64_t)f * 100 - exact) < 100);
	}
	for (int32_t raw = SHUB_HID_HPA_MIN * 4096; raw <= SHUB_HID_HPA_MAX * 4096; raw += 7) {
		int32_t f;

		CHECK(shub_hid_pressure(raw, &f) && f == (int32_t)(((int64_t)raw * 8 + 2) / 5));
	}
}

/* the light's send policy: first valid always, then > 5 % or > 2 lux or a second; never before a valid one */
static void
als_policy(void)
{
	struct shub_hid_als a = { 0 };
	uint32_t lux;
	int sent = 0;

	CHECK(!a.have);                         /* the service's copyEvent has nothing to give */
	CHECK(!shub_hid_lux(-5, &lux));         /* an invalid first sample: still nothing */
	CHECK(!a.have);
	CHECK(shub_hid_als_due(&a, 0, 0));      /* the first valid sample is sent, darkness included */
	CHECK(shub_hid_lux(100, &lux));
	CHECK(shub_hid_als_due(&a, lux, 0));
	shub_hid_als_sent(&a, lux, 0);
	CHECK(!shub_hid_als_due(&a, 100, 20000));
	CHECK(!shub_hid_als_due(&a, 102, 20000));       /* 2 lux, 2 %: no */
	CHECK(shub_hid_als_due(&a, 103, 20000));        /* 3 lux */
	CHECK(shub_hid_als_due(&a, 97, 20000));
	CHECK(shub_hid_als_due(&a, 100, 1000000));      /* a second later, unchanged: again */
	shub_hid_als_sent(&a, 1000, 0);
	CHECK(!shub_hid_als_due(&a, 1002, 500000));     /* above 40 lux the 2 lux rule decides */
	CHECK(shub_hid_als_due(&a, 1003, 500000));
	CHECK(shub_hid_als_due(&a, 998 - 1, 500000));
	shub_hid_als_sent(&a, 20, 0);
	CHECK(!shub_hid_als_due(&a, 21, 1000));         /* below it the 5 %: 1 lux of 20 is 5 %, not more */
	CHECK(shub_hid_als_due(&a, 22, 1000));          /* 2 lux of 20 is 10 % */
	shub_hid_als_sent(&a, 0, 0);
	CHECK(shub_hid_als_due(&a, 1, 1000));           /* out of darkness any light is news */
	CHECK(!shub_hid_als_due(&a, 0, 1000));

	/* a steady 370 lux at the hub's 5 Hz for 10 s: one event a second (+ the first) */
	memset(&a, 0, sizeof(a));
	for (uint64_t t = 0; t <= 10000000; t += 200000) {
		if (shub_hid_als_due(&a, 370, t)) {
			shub_hid_als_sent(&a, 370, t);
			sent++;
		}
	}
	CHECK(sent == 11);
	/* the clock going round (now < at): a uint64 difference, sent, not stuck */
	shub_hid_als_sent(&a, 370, UINT64_MAX - 10);
	CHECK(shub_hid_als_due(&a, 370, 5) == ((uint64_t)5 - (UINT64_MAX - 10) >= SHUB_HID_ALS_EVERY_US));
}

/* a hub that is quiet while the light is steady: the last reading again once a second, a minute long, never an invalid one */
static void
als_quiet(void)
{
	struct shub_hid_als_quiet q = { 0 };
	struct shub_hid_als a = { 0 };
	unsigned given = 0, sent = 0;
	uint64_t last = 0;

	CHECK(!shub_hid_als_again(&q, 5000000));        /* nothing read yet: nothing to give */
	shub_hid_als_read(&q, true, 1000000);
	shub_hid_als_sent(&a, 370, 1000000);
	CHECK(!shub_hid_als_again(&q, 999999));         /* a sample stamped before the light's */
	CHECK(!shub_hid_als_again(&q, 1999999));
	for (uint64_t t = 1000000; t <= 300000000; t += 20000) {
		if (shub_hid_als_again(&q, t)) {
			given++;
			last = t;
			if (shub_hid_als_due(&a, 370, t)) {     /* and the event's own rule lets each through */
				shub_hid_als_sent(&a, 370, t);
				sent++;
			}
		}
	}
	CHECK(given == 60 && sent == 60 && last == 61000000);
	shub_hid_als_read(&q, true, 400000000);         /* a new reading: again from there */
	CHECK(!shub_hid_als_again(&q, 400900000));
	CHECK(shub_hid_als_again(&q, 401000000));
	CHECK(!shub_hid_als_again(&q, 401500000));
	CHECK(!shub_hid_als_again(&q, 400999000));       /* another sensor's sample, stamped a little before */
	shub_hid_als_read(&q, false, 402000000);        /* an invalid one: nothing is given again */
	CHECK(!shub_hid_als_again(&q, 404000000));
	/* a hub that reads five times a second is never helped */
	for (uint64_t t = 500000000; t < 510000000; t += 200000) {
		shub_hid_als_read(&q, true, t);
		CHECK(!shub_hid_als_again(&q, t + 199999));
	}
}

static void
prox_policy(void)
{
	struct shub_hid_prox p = { 0 };
	uint32_t m;

	CHECK(shub_hid_proximity(0, &m));
	CHECK(shub_hid_prox_due(&p, m));        /* the first: far is sent too */
	shub_hid_prox_sent(&p, m);
	CHECK(!shub_hid_prox_due(&p, 0));
	CHECK(shub_hid_prox_due(&p, SHUB_HID_PROX_RECEIVER));
	shub_hid_prox_sent(&p, SHUB_HID_PROX_RECEIVER);
	CHECK(!shub_hid_prox_due(&p, SHUB_HID_PROX_RECEIVER));
	CHECK(!shub_hid_proximity(7, &m));      /* and an invalid byte changes nothing */
	CHECK(p.mask == SHUB_HID_PROX_RECEIVER);
}

/* the hub's samples as bytes, each field little-endian, signed where it is; and what each decoder must make of them */
static void
decoders(void)
{
	int32_t v[4];

	/* barometer: s32 4141610 (1011.14 hPa), s16 -1 */
	static const uint8_t baro[6] = { 0x2a, 0x32, 0x3f, 0x00, 0xff, 0xff };
	memset(v, 0, sizeof(v));
	ssp_baro_sample(baro, v);
	CHECK(v[0] == 4141610 && v[1] == -1);
	CHECK(shub_hid_hpa_centi(v[0]) == 101114);

	/* accelerometer: s16 -775, 3466, 8997 */
	static const uint8_t acc[6] = { 0xf9, 0xfc, 0x8a, 0x0d, 0x25, 0x23 };
	memset(v, 0, sizeof(v));
	ssp_accel_sample(acc, v);
	CHECK(v[0] == -775 && v[1] == 3466 && v[2] == 8997);
	/* 8997 counts at 8 g: 9807 * 8 * 8997 / 32768 = 21541 mm/s2 (rounded toward zero) */
	CHECK(ssp_accel_mm_s2(v[2], SSP_ACCEL_RANGE_DEFAULT) == 21541);
	CHECK(ssp_accel_mm_s2(-32768, 2) == -2 * SSP_GRAVITY_MM_S2);

	/* gyroscope: s32 -123456, 70000, -1; a count is 35/1000 mdps */
	static const uint8_t gyr[12] = { 0xc0, 0x1d, 0xfe, 0xff, 0x70, 0x11, 0x01, 0x00, 0xff, 0xff, 0xff, 0xff };
	memset(v, 0, sizeof(v));
	ssp_gyro_sample(gyr, v);
	CHECK(v[0] == -123456 && v[1] == 70000 && v[2] == -1);
	CHECK(ssp_gyro_mdps(v[0]) == -4320);    /* -123456 * 35 / 1000 = -4320.96 */
	CHECK(ssp_gyro_mdps(1000) == SSP_GYRO_STEP_MDPS);
	CHECK(ssp_gyro_mdeg(1000000) == SSP_GYRO_STEP_MDPS);

	/* magnetometer: s16 1870, 333, -3079, u8 accuracy 3, u8 overflow 1 (not used) */
	static const uint8_t mag[8] = { 0x4e, 0x07, 0x4d, 0x01, 0xf9, 0xf3, 0x03, 0x01 };
	memset(v, 0, sizeof(v));
	ssp_mag_sample(mag, v);
	CHECK(v[0] == 1870 && v[1] == 333 && v[2] == -3079 && v[3] == 3);

	/* light: u32 lux 70000, u32 colour temperature 5200 */
	static const uint8_t light[10] = { 0x70, 0x11, 0x01, 0x00, 0x50, 0x14, 0x00, 0x00, 0x10, 0x02 };
	memset(v, 0, sizeof(v));
	ssp_light_sample(light, v);
	CHECK(v[0] == 70000 && v[1] == 5200);
	/* a lux above 2^31 is a negative int32, and not a reading */
	static const uint8_t huge[8] = { 0, 0, 0, 0x80, 0, 0, 0, 0 };
	uint32_t lux;
	ssp_light_sample(huge, v);
	CHECK(v[0] < 0 && !shub_hid_lux(v[0], &lux));

	/* proximity: u8 near, u16 ADC 0x0312 */
	static const uint8_t prox[3] = { 0x01, 0x12, 0x03 };
	memset(v, 0, sizeof(v));
	ssp_prox_sample(prox, v);
	CHECK(v[0] == 1 && v[1] == 0x0312);
}

int
main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: %s RECORDED.txt\n", argv[0]);
		return 2;
	}
	recorded(argv[1]);
	invalid_is_not_sent();
	ranges();
	als_policy();
	als_quiet();
	prox_policy();
	decoders();
	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("shub_hid: all checks passed\n");
	return 0;
}
