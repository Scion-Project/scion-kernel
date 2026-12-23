/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's temperatures, and what is done about them. The Tensor G5's sensors and the board's thermistors belong to its
 * power-management processor (the CPM), which this driver asks (drivers/soc/lga/cpm, so lga_cpm=3 has to be there too): the zones
 * that heat fast four to ten times a second, the others once. The battery's comes from its gauge (max77779=2). What the readings
 * mean is hakios.lga_thermal_rules.h, what is done hakios.lga_thermal_act.c, a thermistor's degrees hakios.lga_ntc.h, the phone's
 * surface hakios.lga_skin.h, and what can be asked and told hakios.cpm_thermal*.h.
 * docs/pixel10-thermal.md has the points, where each is from, and the first run on a phone step by step.
 *
 *   lga_thermal=1   one look: every sensor and what the CPM answers, in the log. Asking changes nothing
 *   lga_thermal=2   ... and from then on: kern.hakios.thermal_* and the pressure for iOS (hakios.thermal_provider.h), cores left
 *                   idle when it is hot, and the phone shut down in good order at the stock limits. The CPM is
 *                   still only asked
 *   lga_thermal=3   ... with the board's thermistors switched on in the CPM first, as Android does. Without that they may have
 *                   no reading, and the surface and soc_therm, whose limits are the lowest, are made of them
 *   lga_thermal=4   ... and the CPM's own governor given the stock device tree's settings, so that it lowers the clocks. No
 *                   number can be given to it from the command line
 *   lga_thermal=0   (or nothing) not started
 *   lga_thermal_stop=N   shut down at N degrees (40 to 114) where the stock limit is higher; it can only lower it. To try the
 *                   shutdown on a phone that is not hot
 *   lga_thermal_cut=N    switch the phone off on the spot at N degrees (40 to 119) in place of 120; it can only lower it
 *   lga_thermal_watch=1  with lga_thermal=2 to 4: a line a second in the log, every zone, the skin and how idle each core was
 *                   (hakios.lga_thermal_watch.c)
 *   lga_thermal_park=0   leave every core in use, whatever the temperature
 *
 * What is not here: a clock, a voltage, the GPU's power, the display's brightness, the charger. The chip's own limits stay as
 * they are: the CPM's throttling with whatever settings it has (it says when it lowers the CPU's clocks, and the log counts
 * that), and whatever trip the hardware has behind it. Nothing here sets or needs either. Off until the first run has passed: a
 * request the CPM never answers stops its mailbox for every driver.
 *
 * Run on a made-up phone by tools/lga-thermal-test.sh, and with the whole kernel in QEMU, which has no CPM. Not run on a phone.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.input.h>          /* hakios_battery_temperature() */
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_cpm.h"
#include "hakios.lga_ntc.h"
#include "hakios.lga_skin.h"
#include "hakios.lga_thermal_act.h"
#include "hakios.lga_thermal_rules.h"
#include "hakios.lga_thermal_watch.h"
#include "hakios.thermal_provider.h"
#include "hakios.thermal_say.h"

#define FIRST_MS                1000            /* the CPM's mailbox is starting by then, and a question waits for its end */
#define SAY_EVERY               60              /* rounds that ask every sensor, one a second */
#define STEP_MOST               4
#define BATTERY_UNKNOWN_C       (-273)

static thread_call_t round_call;
static uint32_t step, rest_cores = 1, watch;
static int32_t stop_mc, cut_mc;
static struct lga_thermal state;
static const char *why_not[LGA_THERMAL_SENSORS];        /* why a sensor gave nothing the last time */
static uint32_t rounds;                                 /* that asked every sensor */

/* what the provider publishes: written by the round alone */
static int now_max_mc = HAKIOS_THERMAL_NOT_READ_MC, now_reads, now_pressure;
static char now_hottest[16], now_sensors[400], now_table[1600];
static size_t now_board;                                /* where the board's sensors begin in now_sensors */
static const struct hakios_thermal_provider provider = {
	.name = "lga_thermal",
	.max_mc = &now_max_mc,
	.hottest = now_hottest,
	.sensors = now_sensors,
	.reads = &now_reads,
	.pressure = &now_pressure,
	.table = now_table,
};

/* a sensor's temperature, or what stands for none; the reason in *why */
static int32_t
ask(uint32_t i, const char **why)
{
	uint16_t v = 0;
	bool off = false;
	int32_t mc;

	if (i < CPM_THERMAL_ZONES) {
		*why = hakios_lga_cpm_temperature((uint8_t)i, &v, &off);
		return *why == NULL ? v * 1000 : off ? LGA_THERMAL_OFF_MC : THERMAL_NOT_READ_MC;
	}
	if (i < LGA_THERMAL_BATTERY) {
		*why = hakios_lga_cpm_thermistor((uint8_t)(i - CPM_THERMAL_ZONES), &v);
		mc = *why == NULL ? lga_ntc_mc(v) : THERMAL_NOT_READ_MC;
		if (*why == NULL && mc == THERMAL_NOT_READ_MC) {
			*why = "its register is no temperature";
		}
		return mc;
	}
	const int battery = hakios_battery_temperature();
	*why = battery > BATTERY_UNKNOWN_C ? NULL : "its gauge says nothing (max77779=2)";
	return *why == NULL ? battery * 1000 : THERMAL_NOT_READ_MC;
}

/* every sensor, or the fast zones alone */
static void
read_round(int32_t mc[LGA_THERMAL_SENSORS], bool all)
{
	static bool off_said[LGA_THERMAL_SENSORS];

	for (uint32_t i = 0; i < LGA_THERMAL_SENSORS; i++) {
		const char *why = NULL;

		if (!all && i >= LGA_THERMAL_FAST_ZONES) {
			mc[i] = LGA_THERMAL_NOT_ASKED_MC;
			continue;
		}
		if (i == LGA_THERMAL_SKIN) {
			mc[i] = lga_skin_mc(&mc[CPM_THERMAL_ZONES], lga_thermal_sensor(i).trip_mc[LGA_THERMAL_LOST_LEVEL]);
			why = lga_skin_whole(&mc[CPM_THERMAL_ZONES]) ? NULL : "not every thermistor it is made of has a reading";
		} else {
			mc[i] = ask(i, &why);
		}
		if (mc[i] == LGA_THERMAL_OFF_MC && i >= LGA_THERMAL_CORE_ZONES) {       /* a GPU goes on and off all day: said once */
			if (!off_said[i]) {
				say("lga_thermal: %s: %s\n", lga_thermal_sensor(i).name, why);
			}
			off_said[i] = true;
			why_not[i] = NULL;
			continue;
		}
		if (why != why_not[i] && (why != NULL || rounds != 0)) {
			say("lga_thermal: %s: %s\n", lga_thermal_sensor(i).name, why != NULL ? why : "reads again");
		}
		why_not[i] = why;
	}
}

static bool
believed(uint32_t i)
{
	return state.s[i].reading.seen && state.s[i].reading.missed == 0;
}

/* "BIG=41.0 BIG_MID=40.0 ... battery=30.0", a "?" for a sensor without a reading to believe; and the table */
static void
publish(const struct lga_thermal_verdict *v)
{
	static char list[sizeof(now_sensors)], table[sizeof(now_table)];
	char item[96], t[16], one[LGA_THERMAL_LEVELS][16];

	snprintf(table, sizeof(table), "pressure %u (%s%s)\n%-9s %7s %6s %6s %6s %6s\n", state.ladder.level,
	    v->cause < LGA_THERMAL_SENSORS ? "from " : state.ladder.level != 0 ? "cooling down" : "nothing is hot",
	    v->cause < LGA_THERMAL_SENSORS ? lga_thermal_sensor(v->cause).name : "", "sensor", "now", "1 at", "2 at", "3 at", "off at");
	list[0] = 0;
	for (uint32_t i = 0; i < LGA_THERMAL_SENSORS; i++) {
		const struct lga_thermal_sensor sensor = lga_thermal_sensor(i);

		strlcpy(t, "?", sizeof(t));
		if (believed(i)) {
			thermal_text(t, sizeof(t), state.s[i].reading.last_mc);
		}
		if (i == CPM_THERMAL_ZONES) {
			now_board = strlen(list) + 1;
		}
		snprintf(item, sizeof(item), "%s%s=%s", i != 0 ? " " : "", sensor.name, t);
		strlcat(list, item, sizeof(list));
		for (uint32_t k = 0; k < LGA_THERMAL_LEVELS; k++) {     /* [0]: the shutdown point */
			const int32_t at = k != 0 ? sensor.trip_mc[k] : lga_thermal_stop_at(&sensor, stop_mc);

			snprintf(one[k], sizeof(one[k]), at != 0 ? "%d" : "-", (int)(at / 1000));
		}
		snprintf(item, sizeof(item), "%-9s %7s %6s %6s %6s %6s\n", sensor.name, t, one[1], one[2], one[3], one[0]);
		strlcat(table, item, sizeof(table));
	}
	strlcpy(now_sensors, list, sizeof(now_sensors));
	strlcpy(now_table, table, sizeof(now_table));
	/* not the last reading for ever when nothing reads: nobody is to take it for a cool one */
	now_max_mc = v->hottest < LGA_THERMAL_SENSORS ? state.s[v->hottest].reading.last_mc : HAKIOS_THERMAL_NOT_READ_MC;
	strlcpy(now_hottest, v->hottest < LGA_THERMAL_SENSORS ? lga_thermal_sensor(v->hottest).name : "", sizeof(now_hottest));
	now_pressure = (int)state.ladder.level;
	now_reads++;
}

/* in two lines: the kernel's console cuts a line off at 255 characters, its end too, and every sensor is more than that */
static void
say_sensors(void)
{
	say("lga_thermal: the chip: %.*s\n", (int)now_board - 1, now_sensors);
	say("lga_thermal: the board: %s\n", now_sensors + now_board);
}

static void
say_round(const struct lga_thermal_verdict *v, bool all)
{
	static uint32_t lost = LGA_THERMAL_NOBODY, odd = LGA_THERMAL_NOBODY;
	static int last_step;
	const int now_step = thermal_log_step(now_max_mc);
	char t[16] = "?";

	if (v->lost != lost && v->lost != LGA_THERMAL_NOBODY) {
		say("lga_thermal: %s has given nothing to believe %u times in a row: the level is at least %u until it does\n",
		    lga_thermal_sensor(v->lost).name, LGA_THERMAL_LOST_AFTER, LGA_THERMAL_LOST_LEVEL);
	}
	if (v->odd != odd && v->odd != LGA_THERMAL_NOBODY) {
		say("lga_thermal: %s is at its limit and the sensors around it are not: not believed, the phone stays on\n",
		    lga_thermal_sensor(v->odd).name);
	}
	lost = v->lost;
	odd = v->odd;
	if (v->changed) {
		if (v->cause < LGA_THERMAL_SENSORS && believed(v->cause)) {
			thermal_text(t, sizeof(t), state.s[v->cause].reading.last_mc);
		}
		if (v->cause < LGA_THERMAL_SENSORS) {
			say("lga_thermal: level %u: %s at %s C\n", state.ladder.level, lga_thermal_sensor(v->cause).name, t);
		} else {
			say("lga_thermal: level %u: cooler\n", state.ladder.level);
		}
	}
	if (now_step > last_step || (all && rounds % SAY_EVERY == 0)) {
		say("lga_thermal: level %u; the CPM has changed the CPU's clock limits %u times\n", state.ladder.level,
		    hakios_lga_cpm_caps());
		say_sensors();
	}
	last_step = all || now_step > last_step ? now_step : last_step;         /* a temperature on the edge: one line a second at most */
}

static void
limit(const struct lga_thermal_verdict *v, bool all)
{
	static bool said;
	static bool cut;
	bool now = false;
	char t[16];

	if (v->cut != LGA_THERMAL_NOBODY && (!cut || all)) {            /* it does not come back, unless there is no way to do it */
		if (!cut) {
			thermal_text(t, sizeof(t), state.s[v->cut].reading.last_mc);
			say("lga_thermal: FAR TOO HOT: %s at %s C: the phone is switched off at once\n", lga_thermal_sensor(v->cut).name, t);
		}
		cut = true;
		lga_thermal_cut_off();
	}
	if (v->stop != LGA_THERMAL_NOBODY && !said) {
		said = now = true;
		thermal_text(t, sizeof(t), state.s[v->stop].reading.last_mc);
		say("lga_thermal: TOO HOT: %s at %s C, %u readings in a row: the phone is shut down\n", lga_thermal_sensor(v->stop).name,
		    t, LGA_THERMAL_STOP_AFTER);
		say_sensors();
	}
	if (now || (said && all)) {     /* once begun it is carried through, cooler or not: a call a second */
		lga_thermal_shut_down();
	}
}

/* lga_thermal=3 and 4: what the CPM is told, once, before the first reading */
static void
tell_cpm(void)
{
	const char *why;

	if (step >= 3) {
		why = hakios_lga_cpm_thermistors_on();
		say("lga_thermal: the board's thermistors: %s\n", why != NULL ? why : "switched on in the CPM");
	}
	for (uint8_t z = 0; step >= 4 && z < CPM_THERMAL_ZONES; z++) {
		why = hakios_lga_cpm_thermal_stock(z);
		say("lga_thermal: %s: %s\n", lga_thermal_sensor(z).name, why != NULL ? why : "the CPM has the stock settings");
	}
}

static void
one_round(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	static uint32_t since_all = LGA_THERMAL_ALL_MS;         /* ms since every sensor was asked */
	const bool all = since_all >= LGA_THERMAL_ALL_MS;
	int32_t mc[LGA_THERMAL_SENSORS];
	struct lga_thermal_verdict v;
	uint64_t deadline;
	uint32_t pause;

	if (rounds == 0) {
		tell_cpm();
	}
	read_round(mc, all);
	v = lga_thermal_step(&state, mc, stop_mc, cut_mc);
	publish(&v);
	say_round(&v, all);
	rounds += all;
	if (step < 2) {
		say("lga_thermal: a look only (lga_thermal=1): nothing is done when it gets hot\n");
		return;
	}
	limit(&v, all);
	if (rest_cores != 0) {
		lga_thermal_rest_cores(state.ladder.level);
	}
	if (watch != 0) {
		lga_thermal_watch(&state, all);
	}
	pause = lga_thermal_pause_ms(&state);
	since_all = pause + (all ? 0 : since_all);
	clock_interval_to_deadline(pause, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(round_call, deadline);
}

/* a limit from the command line, `least` to `most` degrees, or 0: none */
__startup_func
static int32_t
lower_limit(const char *name, uint32_t celsius, uint32_t least, uint32_t most)
{
	if (celsius < least || celsius > most) {
		say("lga_thermal: %s=%u is not %u to %u: the driver's own limits hold\n", name, celsius, least, most);
		return 0;
	}
	return (int32_t)celsius * 1000;
}

__startup_func
static void
lga_thermal_init(void)
{
	uint32_t cpm = 0, celsius = 0;
	uint64_t deadline;

	if (!PE_parse_boot_argn("lga_thermal", &step, sizeof(step)) || step == 0) {
		return;
	}
	if (step > STEP_MOST) {
		say("lga_thermal: %u is no step (0 to %u): not started\n", step, STEP_MOST);
		return;
	}
	if (!PE_parse_boot_argn("lga_cpm", &cpm, sizeof(cpm)) || cpm < 3) {
		say("lga_thermal: the temperatures are the CPM's, and lga_cpm=3 is not on the command line: not started\n");
		return;
	}
	if (PE_parse_boot_argn("lga_thermal_stop", &celsius, sizeof(celsius))) {
		stop_mc = lower_limit("lga_thermal_stop", celsius, 40, 114);
	}
	if (PE_parse_boot_argn("lga_thermal_cut", &celsius, sizeof(celsius))) {
		cut_mc = lower_limit("lga_thermal_cut", celsius, 40, 119);
	}
	(void)PE_parse_boot_argn("lga_thermal_watch", &watch, sizeof(watch));
	(void)PE_parse_boot_argn("lga_thermal_park", &rest_cores, sizeof(rest_cores));
	round_call = thread_call_allocate(one_round, NULL);
	if (round_call == NULL) {
		say("lga_thermal: no call to read from: not started\n");
		return;
	}
	if (step >= 2 && hakios_thermal_register(&provider) != 0) {
		say("lga_thermal: another driver has the names kern.hakios.thermal_*\n");
	}
	clock_interval_to_deadline(FIRST_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(round_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_thermal_init);
