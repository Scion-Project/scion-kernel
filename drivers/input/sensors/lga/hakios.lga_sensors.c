/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's sensors: accelerometer and gyroscope (ICM-45631), magnetometer (MMC5616WA), barometer (SPL07-003), light and
 * proximity (TMD3743), read by the main CPU itself while the always-on core (AoC), whose they are in Android, does not run.
 * The chips are plain C (../chips), when each is read and which way it sits is ../hakios.sensor_poll.h, the wires are
 * hakios.lga_sensor_wires.c, and what the samples are handed to is every phone's (../hakios.sensor_feed.h). Needs lga_cpm=3 and lga_gpio=2.
 *
 *   lga_sensors=1   a look: the two supplies, the wires' pads, and who answers on them
 *   lga_sensors=2   ... then every chip measures, and the samples go to the log, one of a kind a second
 *   lga_sensors=3   ... and to iOS: /dev/hakios-sensors and the fork's HID services (shub_hid=N)
 *   lga_sensors_power=1     may turn the two supplies on. A write to the power-management chip, and after a cold start needed: the boot
 *                           loader leaves both off. Without it a phone with its sensors off is left as it is
 *   lga_sensors_chips=N     which: 1 the IMU, 2 the magnetometer, 4 the barometer, 8 light and proximity, 16 the rear light sensor (only
 *                           looked at). All without it
 *   lga_sensors_ms=N        how often the IMU is read (50)
 *   lga_sensors_axes=a,b,c  how the IMU sits (../hakios.sensor_poll.h); lga_sensors_mag_axes=a,b,c the magnetometer
 *   lga_sensors_vsync=1     light and proximity measured in step with the display (../chips/hakios.tmd3743.h)
 *   lga_sensors_trace=N     so many samples to the log (120 with step 2, none with 3)
 * Nothing is touched without lga_sensors=.
 *
 * Not together with the AoC (lga_aoc=4 and up): both would move the same wires. Whoever starts the AoC takes the pads from their plain
 * function; this driver sees that at its next message and writes nothing any more.
 *
 * Polled, with no interrupt: a chip measures only what somebody takes, as often as the most hurried asks (iOS through the HID services, in a
 * tree whose services say so, and programs through the device), nothing is read when nobody does, and one read of the accelerometer is
 * a third of a millisecond. docs/pixel10-sensors.md has the reasons, the sources and what only the phone can say. Not run on a phone.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.sensors.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.cpm_msg.h"
#include "hakios.icm45631.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_sensor_wires.h"
#include "hakios.mmc5616.h"
#include "hakios.sensor_feed.h"
#include "hakios.sensor_poll.h"
#include "hakios.sensor_text.h"
#include "hakios.spl07.h"
#include "hakios.tmd3743.h"

#define START_WAIT_MS           2000            /* after the CPM's own start, and the touch screen's */
#define SUPPLY_SETTLE_MS        100             /* the slowest chip needs 40 */
#define IDENTIFY_TRIES          3
#define NOBODY_MS               500             /* between two looks whether somebody wants samples by now */
#define FAILURES_SAID           5               /* of a chip, one after the other; then one in ... */
#define FAILURES_EVERY          64
#define TRACE_EVERY_MS          1000

/* the bits of shub_hid= that ask for a service: what iOS then takes of the samples (docs/ios27/SENSORS.md) */
static const uint32_t hid_bit[SENSOR_TYPES] = {
	[HAKIOS_SENSOR_ACCEL] = 0x01, [HAKIOS_SENSOR_GYRO] = 0x02, [HAKIOS_SENSOR_LIGHT] = 0x10,
	[HAKIOS_SENSOR_PROXIMITY] = 0x20, [HAKIOS_SENSOR_MAG] = 0x40, [HAKIOS_SENSOR_PRESSURE] = 0x80,
};
/* how often without a program that says otherwise. The IMU's is lga_sensors_ms= */
static uint32_t usual_ms[SENSOR_TYPES] = {
	[HAKIOS_SENSOR_ACCEL] = 50, [HAKIOS_SENSOR_GYRO] = 50, [HAKIOS_SENSOR_MAG] = 100,
	[HAKIOS_SENSOR_PRESSURE] = 1000, [HAKIOS_SENSOR_LIGHT] = 200, [HAKIOS_SENSOR_PROXIMITY] = 100,
};
static volatile uint32_t asked_ms[SENSOR_TYPES];        /* what programs asked for */
#ifdef HAKIOS_SENSOR_HID_RATES          /* sys/hakios.sensors.h: the tree's HID services say how often iOS wants each */
static volatile uint32_t hid_ms[SENSOR_TYPES];          /* 0: nobody asked, as before the first word from them */

static void
take_hid_rate(uint32_t type, uint32_t period_ms)
{
	if (type < SENSOR_TYPES) {
		hid_ms[type] = period_ms;
	}
}
#endif

static struct icm45631 imu;
static struct mmc5616 mag;
static struct spl07 baro;
static struct tmd3743 light;
/* the phone's axes in the chips', from the phone's own sensor settings (docs/pixel10-sensors.md, "How the chips sit") */
static int8_t imu_axes[3] = { 2, -1, 3 }, mag_axes[3] = { -2, -1, -3 };

/* ST's rear light sensor, only to know that it is there: nothing is asked of it (docs/pixel10-sensors.md, "Light") */
static const struct sensor_chip vd6282_chip = { .name = "VD6282", .what = "rear light, not used", .address = 0x20, .id_reg = 0x00, .id = 0x70 };

#define UNITS   5
static struct sensor_unit unit[UNITS] = {
	{ .chip = &icm45631_chip, .state = &imu, .turn = imu_axes },
	{ .chip = &mmc5616_chip, .state = &mag, .turn = mag_axes },
	{ .chip = &spl07_chip, .state = &baro },
	{ .chip = &tmd3743_chip, .state = &light },
	{ .chip = &vd6282_chip },
};
static const enum lga_sensor_wires unit_wires[UNITS] = { LGA_WIRES_IMU, LGA_WIRES_MAG, LGA_WIRES_OTHERS, LGA_WIRES_OTHERS, LGA_WIRES_OTHERS };

static thread_call_t start_call;
static uint32_t mode, chips = (1u << UNITS) - 1, hid_mask, trace_left;
static uint64_t traced_ms[SENSOR_TYPES];

static uint64_t
now_ms(void)
{
	uint64_t ns;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

/* ---- the look ---- */

static const char *
powered(void)
{
	bool on_1v8 = false, on_3v3 = false;
	uint32_t aoc = 0, may = 0;

	const char *why = hakios_lga_cpm_power_get(CPM_SS_AOC, &aoc);
	if (why == NULL) {
		say("lga_sensors: the always-on core's subsystem is in state %u\n", aoc);
		/* the chips' wires are pads of that core: reading a register of a part without power restarts the phone.
		 * Two of Google's files name two values for "on", 2 and 3 (hakios.cpm_ops.h) */
		why = aoc == 2 || aoc == 3 ? hakios_lga_cpm_sensor_rails(&on_1v8, &on_3v3) :
		    "the always-on core's part of the chip has no power: its pads not touched";
	}
	if (why != NULL) {
		return why;
	}
	say("lga_sensors: the supplies: LDO7S (1.8 V) %s, LDO5S (3.3 V) %s\n", on_1v8 ? "on" : "off", on_3v3 ? "on" : "off");
	if (on_1v8 && on_3v3) {
		return NULL;
	}
	if (!PE_parse_boot_argn("lga_sensors_power", &may, sizeof(may)) || may != 1) {
		return "the sensors have no power, and lga_sensors_power=1 is not there to allow turning it on: nothing asked";
	}
	why = hakios_lga_cpm_sensor_rails_on();
	if (why == NULL) {
		say("lga_sensors: both supplies turned on\n");
		delay_for_interval(SUPPLY_SETTLE_MS, NSEC_PER_MSEC);
	}
	return why;
}

/* who answers on the wires. False if nobody that this driver knows */
static bool
find_chips(void)
{
	bool any = false;
	for (unsigned i = 0; i < UNITS; i++) {
		struct sensor_unit *u = &unit[i];
		uint8_t id = 0;
		if (!(chips & 1u << i)) {
			continue;
		}
		const char *why = hakios_lga_sensor_wires_open(unit_wires[i]);
		if (why == NULL) {
			u->bus = hakios_lga_sensor_wires_bus(unit_wires[i]);
			for (int try = 0; try < IDENTIFY_TRIES && id == 0; try++) {     /* another ID than its own is an answer too */
				why = sensor_identify(u->bus, u->chip, &id);
			}
		}
		u->fitted = why == NULL;
		any = any || u->fitted;
		say("lga_sensors: %s (%s) at %#x: ID %#x%s%s\n", u->chip->name, u->chip->what, u->chip->address, id, why != NULL ? ": " : ", there",
		    why != NULL ? why : "");
	}
	return any;
}

/* ---- the samples ---- */

/* how often the HID services want a type; 0 not at all */
static uint32_t
hid_period(uint32_t type)
{
	if (!hakios_sensor_feed_tapped() || !(hid_mask & hid_bit[type])) {
		return 0;
	}
#ifdef HAKIOS_SENSOR_HID_RATES
	/* the services of light and proximity pass everything on, asked or not; the others nothing before they are asked */
	if (hid_ms[type] != 0 || (type != HAKIOS_SENSOR_LIGHT && type != HAKIOS_SENSOR_PROXIMITY)) {
		return hid_ms[type];
	}
#endif
	return usual_ms[type];
}

/* the shorter of what the HID services and what a program wants */
static uint32_t
period_of(uint32_t type)
{
	uint32_t program = asked_ms[type];              /* 0 is HAKIOS_SENSOR_RATE_OFF */
	if (mode < 3) {
		return usual_ms[type];
	}
	if (program == HAKIOS_SENSOR_RATE_BOOT) {
		/* one that has the device open and says nothing else is the one that works out the screen's rotation */
		program = hakios_sensor_feed_open() && type == HAKIOS_SENSOR_ACCEL ? usual_ms[type] : 0;
	}
	const uint32_t hid = hid_period(type);
	return program != 0 && (hid == 0 || program < hid) ? program : hid;
}

static void
hand_on(struct hakios_sensor_sample *s, uint64_t ms)
{
	char line[100];
	s->time = mach_absolute_time();
	absolutetime_to_nanoseconds(s->time, &s->hub_ns);
	if (trace_left > 0 && (traced_ms[s->type] == 0 || ms - traced_ms[s->type] >= TRACE_EVERY_MS)) {
		trace_left--;
		traced_ms[s->type] = ms;
		sensor_describe(s, line, sizeof(line));
		say("lga_sensors: %s\n", line);
	}
	if (mode >= 3) {
		hakios_sensor_feed_post(s);
	}
}

/* returns when the wires are somebody else's */
static void
watch(void)
{
	while (!hakios_lga_sensor_wires_lost()) {
		uint32_t period[SENSOR_TYPES] = { 0 };
		for (uint32_t type = 1; type < SENSOR_TYPES; type++) {
			period[type] = period_of(type);
		}
		for (unsigned i = 0; i < UNITS; i++) {
			struct hakios_sensor_sample s[SENSOR_CHIP_SAMPLES];
			unsigned n;
			const uint64_t ms = now_ms();
			const char *why = sensor_unit_step(&unit[i], ms, period, s, &n);
			if (why != NULL && (unit[i].failed <= FAILURES_SAID || unit[i].failed % FAILURES_EVERY == 0)) {
				say("lga_sensors: %s: %s (%u in a row)\n", unit[i].chip->name, why, unit[i].failed);
			}
			for (unsigned k = 0; k < n; k++) {
				hand_on(&s[k], ms);
			}
		}
		delay_for_interval(sensor_units_pause(unit, UNITS, now_ms(), NOBODY_MS), NSEC_PER_MSEC);
	}
}

static void
all_rates_usual(void)
{
	for (unsigned type = 0; type < SENSOR_TYPES; type++) {
		asked_ms[type] = HAKIOS_SENSOR_RATE_BOOT;
	}
}

static void
take_rate(uint32_t type, uint32_t period_ms)
{
	asked_ms[type] = period_ms;
}

static const struct hakios_sensor_source source = { "lga_sensors", take_rate, all_rates_usual };

static void
service(void *arg __unused, wait_result_t result __unused)
{
	const char *why = powered();
	if (why == NULL && !find_chips()) {
		why = "no sensor this kernel knows";
	}
	if (why == NULL && mode >= 2) {
		if (mode >= 3) {
			hakios_sensor_feed_make_device(&source);
#ifdef HAKIOS_SENSOR_HID_RATES
			hakios_sensors_hid_rates(take_hid_rate);
#endif
		}
		say("lga_sensors: the samples go to %s\n", mode >= 3 ? "iOS" : "the log only");
		watch();
		why = "no more reads: the always-on core has its sensors back";
	}
	for (unsigned i = 0; i < LGA_SENSOR_WIRES; i++) {
		hakios_lga_sensor_wires_close(i);
	}
	if (why != NULL) {
		say("lga_sensors: %s\n", why);
	}
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	if (kernel_thread_start(service, NULL, &thread) != KERN_SUCCESS) {
		say("lga_sensors: no thread to work in: nothing started\n");
		return;
	}
	thread_deallocate(thread);
}

/* a setting of how a chip sits, if there is one; a wrong one is said and the usual one stays */
static void
axes(const char *name, const char *text, int8_t turn[3])
{
	if (!sensor_turn_parse(text, turn)) {
		say("lga_sensors: %s=%s is not a turn: %d,%d,%d stays\n", name, text, turn[0], turn[1], turn[2]);
	}
}

__startup_func
static void
lga_sensors_init(void)
{
	uint32_t in_step = 0;
	uint64_t deadline;
	char text[16];

	if (!PE_parse_boot_argn("lga_sensors", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	trace_left = mode == 2 ? 120 : 0;
	PE_parse_boot_argn("lga_sensors_trace", &trace_left, sizeof(trace_left));
	PE_parse_boot_argn("lga_sensors_chips", &chips, sizeof(chips));
	PE_parse_boot_argn("shub_hid", &hid_mask, sizeof(hid_mask));
	if (PE_parse_boot_argn("lga_sensors_ms", &usual_ms[HAKIOS_SENSOR_ACCEL], sizeof(uint32_t))) {
		if (usual_ms[HAKIOS_SENSOR_ACCEL] == 0) {
			usual_ms[HAKIOS_SENSOR_ACCEL] = usual_ms[HAKIOS_SENSOR_GYRO];
		}
		usual_ms[HAKIOS_SENSOR_GYRO] = usual_ms[HAKIOS_SENSOR_ACCEL];
	}
	light.with_display = PE_parse_boot_argn("lga_sensors_vsync", &in_step, sizeof(in_step)) && in_step == 1;
	if (PE_parse_boot_arg_str("lga_sensors_axes", text, sizeof(text))) {
		axes("lga_sensors_axes", text, imu_axes);
	}
	if (PE_parse_boot_arg_str("lga_sensors_mag_axes", text, sizeof(text))) {
		axes("lga_sensors_mag_axes", text, mag_axes);
	}
	all_rates_usual();
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_sensors: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_sensors_init);
