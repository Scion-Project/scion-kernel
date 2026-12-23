/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's temperatures, asked of the CPM: the Tensor G5's sensors and the board's thermistors are the CPM's, and so is
 * what the chip does by itself when it is hot. Reading only: the same service takes trip points, made-up temperatures and the
 * sensors' switch, and none of those commands is here, so nothing that includes this file alone can send one
 * (hakios.cpm_thermal_set.h has the few that may be, and says when).
 *
 *   the request     payload 0: command 7:0, 0 in 15:8, zone or thermistor in 23:16; the other two words 0
 *   the response    payload 0: status in 31:24, signed, 0 good; payload 1, 15:0: a zone's temperature in whole degrees, or a
 *                   thermistor's register
 *
 * Plain C; tools/lga_cpm_test.c runs it against a model of the CPM (tools/lga-cpm-test.sh).
 *
 * Sources, read for the facts, no code taken: the phone's stock device tree (thermal_cpm_mbox: the service, 0x15) and Google's
 * GPL-2.0 kernel modules for the Pixel 10, perf/thermal (thermal_cpm_mbox.h the messages, thermal_msg_helper.c the two
 * questions). The numbers of the zones and thermistors: docs/pixel10-thermal.md. Not yet run against a CPM.
 */
#ifndef _HAKIOS_CPM_THERMAL_H_
#define _HAKIOS_CPM_THERMAL_H_

#include "hakios.cpm_call.h"
#include "hakios.cpm_thermal_stock.h"

#define CPM_SVC_THERMAL                 0x15
#define CPM_THERMAL_GET_TEMP            1
#define CPM_THERMAL_NTC_READ            9
#define CPM_THERMAL_NTCS                8

/*
 * Three answers of a block that has no temperature now, which is no failure: it is off, or its sensor sleeps. The GPU's gave the
 * other two on a Tensor G5 phone for as long as nothing was drawn, and after the phone had slept (omamobile's kernel, facts only).
 * A later question may be answered again. hakios.lga_cpm.c tells them from the others by their address.
 */
static const char cpm_thermal_is_off[] = "that part of the chip is off";
static const char cpm_thermal_not_ready[] = "the sensor is not ready";
static const char cpm_thermal_no_state[] = "the sensor is in no state to be read";

static inline bool
cpm_thermal_nothing_now(const char *why)
{
	return why == cpm_thermal_is_off || why == cpm_thermal_not_ready || why == cpm_thermal_no_state;
}

static inline const char *
cpm_thermal_status(uint32_t word)
{
	switch ((int8_t)(word >> 24)) {
	case 0:   return NULL;
	case -3:  return cpm_thermal_not_ready;
	case -16: return cpm_thermal_is_off;
	case -17: return "the CPM wants something else done first";
	case -31: return cpm_thermal_no_state;
	default:  return "the CPM refused the request about a temperature";
	}
}

static inline uint32_t
cpm_thermal_word(uint8_t cmd, uint8_t what, uint8_t which)
{
	return (uint32_t)which << 16 | (uint32_t)what << 8 | cmd;
}

static inline const char *
cpm_thermal_get(struct cpm_client *c, uint8_t cmd, uint8_t which, uint16_t *value, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { cpm_thermal_word(cmd, 0, which), 0, 0 };
	uint32_t r[CPM_PAYLOAD_WORDS];
	const char *why = cpm_call(c, CPM_AP_THERMAL, CPM_SVC_THERMAL, p, r, polls);
	if (why == NULL) {
		why = cpm_thermal_status(r[0]);
	}
	if (why == NULL) {
		*value = (uint16_t)r[1];
	}
	return why;
}

/* one of the chip's zones, whole degrees Celsius as the CPM gives them (never under 0) */
static inline const char *
cpm_thermal_zone(struct cpm_client *c, uint8_t zone, uint16_t *celsius, uint32_t polls)
{
	return zone < CPM_THERMAL_ZONES ? cpm_thermal_get(c, CPM_THERMAL_GET_TEMP, zone, celsius, polls) : "no such zone";
}

/* one of the board's thermistors: its register, a share of 65536 (drivers/power/thermal/lga/hakios.lga_ntc.h makes degrees of it) */
static inline const char *
cpm_thermal_ntc(struct cpm_client *c, uint8_t ntc, uint16_t *share, uint32_t polls)
{
	return ntc < CPM_THERMAL_NTCS ? cpm_thermal_get(c, CPM_THERMAL_NTC_READ, ntc, share, polls) : "no such thermistor";
}

#endif /* _HAKIOS_CPM_THERMAL_H_ */
