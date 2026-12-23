/* SPDX-License-Identifier: MIT-0 */
/*
 * The chips of one phone, polled: which of them measure, when each is read again, what happens when one does not answer, and
 * the turn from a chip's axes to the phone's. Plain C with no kernel headers; tools/lga-sensors-test.sh runs it with the driver
 * above it, on chips that see only their wires.
 *
 * A type of sample is wanted every so many milliseconds, or not at all. A chip measures what is wanted of it and nothing else, is read as often as
 * the most hurried of its types asks, and is stopped when nothing is wanted. One that fails is left alone for a while,
 * longer each time, then started from the beginning.
 */
#ifndef _HAKIOS_SENSOR_POLL_H_
#define _HAKIOS_SENSOR_POLL_H_

#include "hakios.sensor_chip.h"

#define SENSOR_TYPES            (HAKIOS_SENSOR_PROXIMITY + 1)   /* 0 is none */
#define SENSOR_RETRY_MS         500
#define SENSOR_RETRY_DOUBLED    6               /* times: 32 s at most */

struct sensor_unit {
	const struct sensor_chip *chip;
	const struct sensor_bus *bus;
	void *state;                            /* the chip's */
	const int8_t *turn;                     /* three numbers as sensor_turn_ok() has them; NULL: nothing to turn */
	bool fitted;                            /* it said who it is */
	uint32_t running;                       /* the types it measures */
	uint32_t failed;                        /* in a row */
	uint64_t next_ms;
};

/*
 * How a chip sits in the phone: for each of the phone's axes (x right, y up, z out of the screen) the chip's axis that points along it,
 * 1 to 3, with a minus if it points the other way. "2 -1 3" is phone x = chip y, phone y = -chip x, phone z = chip z. Good only
 * if it names each axis once and is a turn: with an odd number of swaps and signs it would be a mirror, and no chip sits like that.
 */
static inline bool
sensor_turn_ok(const int8_t turn[3])
{
	int at[3], sign = 1;
	for (int i = 0; i < 3; i++) {
		at[i] = turn[i] < 0 ? -turn[i] : turn[i];
		sign = turn[i] < 0 ? -sign : sign;
		if (at[i] < 1 || at[i] > 3) {
			return false;
		}
	}
	/* 2, or -2 for an odd order, or 0 with an axis named twice */
	return (at[1] - at[0]) * (at[2] - at[0]) * (at[2] - at[1]) * sign == 2;
}

static inline void
sensor_turn(const int8_t turn[3], int32_t v[4])
{
	const int32_t was[3] = { v[0], v[1], v[2] };
	for (int i = 0; i < 3; i++) {
		v[i] = turn[i] < 0 ? -was[-turn[i] - 1] : was[turn[i] - 1];
	}
}

/* "2,-1,3" from the command line; false, and *turn as it was, if it is not a turn */
static inline bool
sensor_turn_parse(const char *text, int8_t turn[3])
{
	int8_t to[3];
	for (int i = 0; i < 3; i++) {
		const bool minus = *text == '-';
		text += minus;
		if (*text < '1' || *text > '3') {
			return false;
		}
		to[i] = (int8_t)(minus ? '0' - *text : *text - '0');
		text++;
		if (*text++ != (i < 2 ? ',' : '\0')) {
			return false;
		}
	}
	if (!sensor_turn_ok(to)) {
		return false;
	}
	for (int i = 0; i < 3; i++) {
		turn[i] = to[i];
	}
	return true;
}

/* no longer trying for a while */
static inline const char *
sensor_unit_failed(struct sensor_unit *u, uint64_t now_ms, const char *why)
{
	const uint32_t doubled = u->failed < SENSOR_RETRY_DOUBLED ? u->failed : SENSOR_RETRY_DOUBLED;
	u->failed++;
	u->running = 0;
	u->next_ms = now_ms + ((uint64_t)SENSOR_RETRY_MS << doubled);
	return why;
}

/*
 * What this chip has to do now, if anything. period_ms[type]: how often a type is wanted, 0 not at all. Returns why the chip
 * failed, if it did; *n samples are in out[], in the phone's axes
 */
static inline const char *
sensor_unit_step(struct sensor_unit *u, uint64_t now_ms, const uint32_t period_ms[SENSOR_TYPES],
    struct hakios_sensor_sample out[SENSOR_CHIP_SAMPLES], unsigned *n)
{
	uint32_t wanted = 0, period = UINT32_MAX;
	const char *why = NULL;

	*n = 0;
	for (uint32_t type = 1; type < SENSOR_TYPES; type++) {
		if ((u->chip->types & SENSOR_BIT(type)) && period_ms[type] != 0) {
			wanted |= SENSOR_BIT(type);
			period = period_ms[type] < period ? period_ms[type] : period;
		}
	}
	if (!u->fitted || (u->failed > 0 && u->running == 0 && now_ms < u->next_ms)) {
		return NULL;
	}
	period = period < u->chip->least_ms ? u->chip->least_ms : period;
	if (wanted != u->running) {
		why = wanted == 0 ? u->chip->stop(u->bus, u->state) : u->chip->start(u->bus, u->state, wanted);
		if (why != NULL) {
			return sensor_unit_failed(u, now_ms, why);
		}
		u->running = wanted;
		u->next_ms = now_ms;
	}
	if (wanted == 0) {
		return NULL;
	}
	if (now_ms < u->next_ms && u->next_ms - now_ms <= period) {     /* a rate just raised does not wait for the old one */
		return NULL;
	}
	u->next_ms = now_ms + period;
	why = u->chip->read(u->bus, u->state, out, n);
	if (why != NULL) {
		*n = 0;
		return sensor_unit_failed(u, now_ms, why);
	}
	u->failed = *n > 0 ? 0 : u->failed;
	for (unsigned i = 0; i < *n && u->turn != NULL; i++) {
		if (out[i].type <= HAKIOS_SENSOR_MAG) {
			sensor_turn(u->turn, out[i].v);
		}
	}
	return NULL;
}

/* stopped for good: nothing is running afterwards, whether or not the chip took it */
static inline void
sensor_unit_stop(struct sensor_unit *u)
{
	if (u->fitted && u->running != 0) {
		(void)u->chip->stop(u->bus, u->state);
	}
	u->running = 0;
}

/* how long until one of them has something to do, at most `most_ms` */
static inline uint32_t
sensor_units_pause(const struct sensor_unit *u, unsigned units, uint64_t now_ms, uint32_t most_ms)
{
	uint32_t pause = most_ms;
	for (unsigned i = 0; i < units; i++) {
		if (u[i].running != 0) {
			const uint64_t left = u[i].next_ms > now_ms ? u[i].next_ms - now_ms : 1;
			pause = left < pause ? (uint32_t)left : pause;
		}
	}
	return pause;
}

#endif /* _HAKIOS_SENSOR_POLL_H_ */
