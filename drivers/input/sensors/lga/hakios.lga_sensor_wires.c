/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.lga_sensor_wires.h, on the pads. One thread uses it, the sensor driver's.
 *
 * Which pads, from the names in the phone's stock device tree (the pin controller of the AoC: "AOC_SNS_I3C4_SCL" and so on; Google's
 * factory image CP3A.261005.005). Which chip is on which pair, that all of them take plain I2C, that the pads' own pull-ups are enough and that
 * the pads are plain ones after the boot loader: Anders Madsen's Pixel 10 Pro port (MIT; NOTICE), facts from its logs. The magnetometer's
 * pair is a 1.2 V one; its level is the pad's, not this file's.
 */
#include <kern/clock.h>
#include <sys/hakios.log.h>
#include "hakios.lga_gpio.h"
#include "hakios.lga_sensor_wires.h"
#include "hakios.soft_i2c.h"

#define SETTLE_US       20              /* a wire of some 100 pF on a pull of some 50 kohm is up well before */

struct wires {
	const char *name;
	uint32_t pad[2];                /* SOFT_I2C_CLOCK, SOFT_I2C_DATA */
	uint8_t pull_was[2];
	bool open;
};
static struct wires wires[LGA_SENSOR_WIRES] = {
	[LGA_WIRES_IMU] = { .name = "the IMU's", .pad = { 35, 36 } },
	[LGA_WIRES_MAG] = { .name = "the magnetometer's", .pad = { 67, 68 } },
	[LGA_WIRES_OTHERS] = { .name = "the barometer's and light sensors'", .pad = { 33, 34 } },
};
static bool lost;

static void
wire_wait_us(void *ctx __unused, uint32_t us)
{
	delay_for_interval(us, NSEC_PER_USEC);
}

/* the pad as it is, and still a plain one */
static bool
wire_look(uint32_t pad, struct lga_pad_state *s)
{
	if (lost || hakios_lga_gpio_read(LGA_GPIO_AOC, pad, s) != NULL) {
		return false;
	}
	if (lga_pad_function_of(s->function) != LGA_PAD_PLAIN) {
		say("lga_sensors: pad %u has function bits %#x now: somebody else has the sensors' wires\n", pad, s->function);
		lost = true;
		return false;
	}
	return true;
}

static bool
wire_get(void *ctx, enum soft_i2c_wire wire)
{
	struct lga_pad_state s;
	return wire_look(((const struct wires *)ctx)->pad[wire], &s) && s.level;
}

static void
wire_set(void *ctx, enum soft_i2c_wire wire, bool high)
{
	if (!lost) {
		(void)hakios_lga_gpio_open_drain(LGA_GPIO_AOC, ((const struct wires *)ctx)->pad[wire], high);
	}
}

static const char *
wires_transfer(void *ctx, uint8_t addr, const uint8_t *tx, size_t tx_n, uint8_t *rx, size_t rx_n)
{
	const struct soft_i2c i2c = { wire_set, wire_get, wire_wait_us, ctx };
	if (!((const struct wires *)ctx)->open) {
		return "these wires are not open";
	}
	/* it looks at both wires before it moves one, so what somebody else has by now is found first (wire_look()) */
	const char *why = soft_i2c_transfer(&i2c, addr, tx, tx_n, rx, rx_n);
	return lost ? "the wires are no longer the main CPU's" : why;
}

static void
wires_wait_ms(void *ctx __unused, uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static const struct sensor_bus buses[LGA_SENSOR_WIRES] = {
	[LGA_WIRES_IMU] = { wires_transfer, wires_wait_ms, &wires[LGA_WIRES_IMU] },
	[LGA_WIRES_MAG] = { wires_transfer, wires_wait_ms, &wires[LGA_WIRES_MAG] },
	[LGA_WIRES_OTHERS] = { wires_transfer, wires_wait_ms, &wires[LGA_WIRES_OTHERS] },
};

const char *
hakios_lga_sensor_wires_open(enum lga_sensor_wires which)
{
	struct wires *w = &wires[which];
	struct lga_pad_state s[2];
	const char *why = NULL;

	if (w->open) {
		return NULL;
	}
	for (unsigned i = 0; why == NULL && i < 2; i++) {
		why = hakios_lga_gpio_read(LGA_GPIO_AOC, w->pad[i], &s[i]);
		if (why == NULL) {
			say("lga_sensors: %s wires, pad %u: function bits %#x, %s, pull %u, %s\n", w->name, w->pad[i], s[i].function,
			    s[i].driven ? "driven" : "not driven", s[i].pull, s[i].level ? "high" : "low");
		}
	}
	if (why == NULL && (lga_pad_function_of(s[0].function) != LGA_PAD_PLAIN || lga_pad_function_of(s[1].function) != LGA_PAD_PLAIN)) {
		why = "a pad has another function than the plain one, so somebody else's: left alone";
	}
	/* the data wire up first, and the clock let go first at the end: the chips see neither a start nor a stop in it */
	for (int i = SOFT_I2C_DATA; why == NULL && i >= SOFT_I2C_CLOCK; i--) {
		w->pull_was[i] = s[i].pull;
		why = hakios_lga_gpio_open_drain(LGA_GPIO_AOC, w->pad[i], true);
		if (why == NULL) {
			why = hakios_lga_gpio_input(LGA_GPIO_AOC, w->pad[i]);
		}
		if (why == NULL) {
			why = hakios_lga_gpio_pull(LGA_GPIO_AOC, w->pad[i], LGA_PAD_PULL_UP);
		}
	}
	if (why == NULL) {
		delay_for_interval(SETTLE_US, NSEC_PER_USEC);
		w->open = true;
	}
	return why;
}

void
hakios_lga_sensor_wires_close(enum lga_sensor_wires which)
{
	struct wires *w = &wires[which];
	for (unsigned i = 0; w->open && !lost && i < 2; i++) {
		(void)hakios_lga_gpio_open_drain(LGA_GPIO_AOC, w->pad[i], true);
		(void)hakios_lga_gpio_pull(LGA_GPIO_AOC, w->pad[i], w->pull_was[i]);
	}
	w->open = false;
}

const struct sensor_bus *
hakios_lga_sensor_wires_bus(enum lga_sensor_wires which)
{
	return &buses[which];
}

bool
hakios_lga_sensor_wires_lost(void)
{
	return lost;
}
