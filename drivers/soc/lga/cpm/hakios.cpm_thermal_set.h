/* SPDX-License-Identifier: MIT-0 */
/*
 * The two things this kernel may tell the CPM's thermal service: to have the board's thermistors measured, and a zone's stock
 * settings, as Android's kernel sends them once a boot. With those the CPM lowers the clocks by itself when it is hot.
 *
 * A caller names a zone, never a number of degrees: what is sent is hakios.cpm_thermal_stock.h's, so no trip point can come out
 * higher than the stock device tree's. A made-up temperature, the sensors' switch, a power table and a thermistor's hardware trip
 * cannot be sent from here at all.
 *
 *   the request     payload 0: command 7:0, which parameter in 15:8, zone in 23:16; payload 1 the value, or with payload 2
 *                   eight bytes, one a trip, the first in 7:0
 *   the response    payload 0: status in 31:24, 0 good
 *
 * Plain C; tools/lga_cpm_test.c runs it against a model of the CPM. Sources: hakios.cpm_thermal.h's (the order Android sends
 * them in: thermal_tmu_helper.c). Not yet run against a CPM.
 */
#ifndef _HAKIOS_CPM_THERMAL_SET_H_
#define _HAKIOS_CPM_THERMAL_SET_H_

#include "hakios.cpm_thermal.h"

#define CPM_THERMAL_SET_TRIP_TEMP       3
#define CPM_THERMAL_SET_TRIP_HYST       4
#define CPM_THERMAL_SET_TRIP_TYPE       5
#define CPM_THERMAL_NTC_ENABLE          8
#define CPM_THERMAL_SET_PARAM           10
#define CPM_THERMAL_SET_GOVERNOR        11
#define CPM_THERMAL_SET_POLL_MS         15

enum cpm_thermal_param {
	CPM_THERMAL_K_PO, CPM_THERMAL_K_PU, CPM_THERMAL_K_I,
	CPM_THERMAL_EARLY_K_P = 4,              /* (3, a limit of the integral, Android does not send) */
	CPM_THERMAL_IRQ_GAIN, CPM_THERMAL_TIMER_GAIN,
};

static inline const char *
cpm_thermal_tell(struct cpm_client *c, uint8_t cmd, uint8_t what, uint8_t which, uint32_t one, uint32_t two, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { cpm_thermal_word(cmd, what, which), one, two };
	uint32_t r[CPM_PAYLOAD_WORDS];
	const char *why = cpm_call(c, CPM_AP_THERMAL, CPM_SVC_THERMAL, p, r, polls);
	return why != NULL ? why : cpm_thermal_status(r[0]);
}

/* have the thermistors measured: Android sends it at each start of its driver */
static inline const char *
cpm_thermal_ntc_enable(struct cpm_client *c, uint32_t polls)
{
	return cpm_thermal_tell(c, CPM_THERMAL_NTC_ENABLE, 0, 0, 0, 0, polls);
}

static inline const char *
cpm_thermal_trips(struct cpm_client *c, uint8_t cmd, uint8_t zone, const uint8_t v[CPM_THERMAL_TRIPS], uint32_t polls)
{
	return cpm_thermal_tell(c, cmd, 0, zone, v[0] | (uint32_t)v[1] << 8 | (uint32_t)v[2] << 16 | (uint32_t)v[3] << 24,
	    v[4] | (uint32_t)v[5] << 8 | (uint32_t)v[6] << 16 | (uint32_t)v[7] << 24, polls);
}

/* a zone's stock settings, in Android's order. The first refusal ends it: what is not sent stays as the CPM has it. */
static inline const char *
cpm_thermal_set_stock(struct cpm_client *c, uint8_t zone, uint32_t polls)
{
	if (zone >= CPM_THERMAL_ZONES) {
		return "no such zone";
	}
	const struct cpm_thermal_stock *s = &cpm_thermal_stock[zone];
	const struct { uint8_t cmd, what, value; } one[] = {
		{ CPM_THERMAL_SET_POLL_MS, 0, s->poll_ms },
		{ CPM_THERMAL_SET_PARAM, CPM_THERMAL_IRQ_GAIN, s->irq_gain },
		{ CPM_THERMAL_SET_PARAM, CPM_THERMAL_TIMER_GAIN, s->timer_gain },
		{ CPM_THERMAL_SET_PARAM, CPM_THERMAL_K_PO, s->k_po },
		{ CPM_THERMAL_SET_PARAM, CPM_THERMAL_K_PU, s->k_pu },
		{ CPM_THERMAL_SET_PARAM, CPM_THERMAL_K_I, s->k_i },
		{ CPM_THERMAL_SET_PARAM, CPM_THERMAL_EARLY_K_P, s->early_k_p },
		{ CPM_THERMAL_SET_GOVERNOR, s->governor, 0 },
	};
	const char *why = NULL;
	for (unsigned i = 0; why == NULL && i < sizeof(one) / sizeof(one[0]); i++) {
		why = cpm_thermal_tell(c, one[i].cmd, one[i].what, zone, one[i].value, 0, polls);
	}
	if (why == NULL) {
		why = cpm_thermal_trips(c, CPM_THERMAL_SET_TRIP_TEMP, zone, s->trip_c, polls);
	}
	if (why == NULL) {
		why = cpm_thermal_trips(c, CPM_THERMAL_SET_TRIP_HYST, zone, s->hyst_c, polls);
	}
	return why != NULL ? why : cpm_thermal_trips(c, CPM_THERMAL_SET_TRIP_TYPE, zone, s->type, polls);
}

#endif /* _HAKIOS_CPM_THERMAL_SET_H_ */
