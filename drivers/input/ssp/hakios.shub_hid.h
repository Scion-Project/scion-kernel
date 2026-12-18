/*
 * The Galaxy S9's environment sensors as iOS's HID events: what the fork's SweetHIDSensors.cpp turns the sensor hub's
 * samples (sys/hakios.sensors.h, from drivers/input/ssp/hakios.ssp.c) into, and when it sends them. Plain C with no
 * kernel in it and no floating point, so tools/shub_hid_test.c can check it on a computer against lines the hub really
 * logged (tools/shub-hid/recorded.txt). The iOS 27 tree takes this file as iokit/Kernel/arm/hid/hakios.shub_hid.h
 * (profiles/ios-27.copy).
 *
 * One rule over all four: a reading the hub did not give, or gave out of the sensor's range, is NOT turned into an
 * event. Nothing is made up to fill a gap: no event before the first valid sample, none for an invalid one, and the
 * service's last event (what a client's copyEvent gets) is dropped when an invalid sample comes, so nobody reads a
 * stale value as if it were current.
 *
 *   ambient light  0xFF00/0x04, type 12. The hub's v[0] is lux (unsigned on the wire: a negative int32 is a value no
 *                  light gives), v[1] the colour temperature in K. Valid: 0..SHUB_HID_LUX_MAX lux. Sent on the first
 *                  valid sample, then on a change of more than 5 % or more than 2 lux (so above 40 lux any change of
 *                  3 lux, and out of darkness any light), or once a second: iOS 16.5's userland/src/inject.c did the
 *                  same (CoreBrightness follows the events and asks for the last one).
 *   proximity      0xFF00/0x08, type 14. v[0] is 1 when something is near, 0 when not (the hub's byte); any other
 *                  value is invalid. Near sets the Receiver bit (0x40) of the detection mask. Sent on a change only.
 *   compass        0xFF00/0x0A, type 21, uT in 16.16. v[0..2] calibrated counts, v[3] the accuracy 0-3. A count is
 *                  0.015 uT: inferred, not measured with a reference. The recorded console line (x 1870 y 333
 *                  z -3079) gives 54.3 uT, inside the earth's 25-65 uT; 16.5's notes had 3404 counts, 51 uT. At 0.15 uT
 *                  a count (the AK09916's own step) the same line would be 543 uT, which no place on earth has.
 *   barometer      HID sensor page 0x20, usage 0x31 (atmospheric pressure), type 31. v[0] is the pressure in 1/4096
 *                  hPa, already corrected for temperature by the hub: every one of the hub's own
 *                  "Sensor_Baro-<raw>,<hPa>" lines in the recording agrees to the hundredth. Valid: 300..1100 hPa.
 *                  iOS 27's reader is locationd's CLPressure: it opens page 0x20 / usage 0x31, takes the event's level
 *                  as a float and uses it as kilopascals (the same buffers its other sources fill in kPa; CoreMotion's
 *                  CMAltitudeData.pressure is kPa). So the level is kPa in 16.16: raw / 4096 / 10 * 65536 = raw * 8 / 5,
 *                  rounded (a 1013.25 hPa sea-level reading is 101.325 kPa).
 *
 * SPDX-License-Identifier: MIT-0
 */
#ifndef HAKIOS_SHUB_HID_H
#define HAKIOS_SHUB_HID_H

#include <stdbool.h>
#include <stdint.h>

#define SHUB_HID_PAGE_APPLE_VENDOR      0xFF00
#define SHUB_HID_USAGE_AMBIENT_LIGHT    0x04
#define SHUB_HID_USAGE_PROXIMITY        0x08
#define SHUB_HID_USAGE_COMPASS          0x0A
#define SHUB_HID_PAGE_SENSOR            0x20    /* the barometer's page and usage: what locationd opens (above) */
#define SHUB_HID_USAGE_PRESSURE         0x31

#define SHUB_HID_LUX_MAX                200000u /* sunlight is about 100000 lux; above this the reading is not light */
#define SHUB_HID_CCT_MIN                1000    /* K; outside this the colour temperature is not reported (0) */
#define SHUB_HID_CCT_MAX                20000
#define SHUB_HID_ALS_EVERY_US           1000000u
#define SHUB_HID_PROX_RECEIVER          0x40u   /* kIOHIDProximityDetectionReceiver */
#define SHUB_HID_HPA_MIN                300     /* lower than anywhere a phone is carried (Everest's top: ~330) */
#define SHUB_HID_HPA_MAX                1100
#define SHUB_HID_MAG_UT_MAX             4900    /* the magnetometer's own full range is about +-4900 uT */
#define SHUB_HID_MAG_ACCURACY_MAX       3

/* ---- ambient light ------------------------------------------------------------------------------------------- */

/* lux from the hub's v[0]; false: not a reading (a negative int32 is an unsigned value above any light) */
static inline bool
shub_hid_lux(int32_t v0, uint32_t *lux)
{
	if (v0 < 0 || (uint32_t)v0 > SHUB_HID_LUX_MAX) {
		return false;
	}
	*lux = (uint32_t)v0;
	return true;
}

/* the colour temperature in K, or 0 when the hub's v[1] is outside SHUB_HID_CCT_MIN..MAX (not reported) */
static inline uint32_t
shub_hid_cct(int32_t v1)
{
	return (v1 >= SHUB_HID_CCT_MIN && v1 <= SHUB_HID_CCT_MAX) ? (uint32_t)v1 : 0;
}

struct shub_hid_als {
	bool have;              /* an event was sent (and is the service's last) */
	uint32_t lux;           /* the last one sent */
	uint64_t at_us;         /* when */
};

/* whether a valid `lux` at `now_us` is to be sent */
static inline bool
shub_hid_als_due(const struct shub_hid_als *a, uint32_t lux, uint64_t now_us)
{
	uint32_t diff;

	if (!a->have) {
		return true;
	}
	diff = lux > a->lux ? lux - a->lux : a->lux - lux;
	return (uint64_t)diff * 20 > a->lux || diff > 2 || now_us - a->at_us >= SHUB_HID_ALS_EVERY_US;
}

static inline void
shub_hid_als_sent(struct shub_hid_als *a, uint32_t lux, uint64_t now_us)
{
	a->have = true;
	a->lux = lux;
	a->at_us = now_us;
}

/* ---- proximity ----------------------------------------------------------------------------------------------- */

/* the detection mask from the hub's v[0]; false: neither near nor far */
static inline bool
shub_hid_proximity(int32_t v0, uint32_t *mask)
{
	if (v0 != 0 && v0 != 1) {
		return false;
	}
	*mask = v0 ? SHUB_HID_PROX_RECEIVER : 0;
	return true;
}

struct shub_hid_prox {
	bool have;
	uint32_t mask;
};

static inline bool
shub_hid_prox_due(const struct shub_hid_prox *p, uint32_t mask)
{
	return !p->have || p->mask != mask;
}

static inline void
shub_hid_prox_sent(struct shub_hid_prox *p, uint32_t mask)
{
	p->have = true;
	p->mask = mask;
}

/* ---- compass ------------------------------------------------------------------------------------------------- */

/* one axis: counts * 0.015 uT in 16.16 (0.015 * 65536 = 983.04), rounded toward zero */
static inline int32_t
shub_hid_mag_fixed(int32_t count)
{
	return (int32_t)((int64_t)count * 98304 / 100);
}

/* v[0..2] counts, v[3] the accuracy; false: an axis beyond the chip's range or an accuracy that is not 0-3 */
static inline bool
shub_hid_mag(const int32_t v[4], int32_t ut_fixed[3], uint32_t *accuracy)
{
	for (int i = 0; i < 3; i++) {
		int64_t c = v[i] < 0 ? -(int64_t)v[i] : (int64_t)v[i];

		if (c * 15 > (int64_t)SHUB_HID_MAG_UT_MAX * 1000) {
			return false;
		}
	}
	if (v[3] < 0 || v[3] > SHUB_HID_MAG_ACCURACY_MAX) {
		return false;
	}
	for (int i = 0; i < 3; i++) {
		ut_fixed[i] = shub_hid_mag_fixed(v[i]);
	}
	*accuracy = (uint32_t)v[3];
	return true;
}

/* ---- barometer ----------------------------------------------------------------------------------------------- */

/* hundredths of a hPa, rounded: what the hub prints after "Sensor_Baro-<raw>," */
static inline int32_t
shub_hid_hpa_centi(int32_t raw)
{
	return (int32_t)(((int64_t)raw * 100 + 2048) / 4096);
}

/* the event's level: the pressure in kPa, 16.16 (raw / 40960 * 65536 = raw * 8 / 5, rounded); false: outside
 * SHUB_HID_HPA_MIN..MAX hPa, which also keeps raw * 8 far inside an int32 */
static inline bool
shub_hid_pressure(int32_t raw, int32_t *kpa_fixed)
{
	if (raw < SHUB_HID_HPA_MIN * 4096 || raw > SHUB_HID_HPA_MAX * 4096) {
		return false;
	}
	*kpa_fixed = (raw * 8 + 2) / 5;
	return true;
}

#endif /* HAKIOS_SHUB_HID_H */
