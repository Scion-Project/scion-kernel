/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's sensor driver (drivers/input/sensors/lga and everything under it but the feed) on a made-up phone: its two supplies, six pads
 * with their function, pull, input enable and drive, and on each pair the models of the chips that are there, which see only the
 * levels. Run in a new process for each scenario, since a driver starts once. tools/lga-sensors-test.sh
 */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "lga_sensors_kernel.h"
#include <sys/hakios.sensors.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.sensor_feed.h"
#include "hakios.sensor_poll.h"
#include "sensors/icm45631_model.h"
#include "sensors/mmc5616_model.h"
#include "sensors/spl07_model.h"
#include "sensors/tmd3743_model.h"

#define CHECK(ok) do { \
	if (!(ok)) { \
		fprintf(stderr, "lga_sensors_test: line %d: %s\n", __LINE__, #ok); \
		exit(1); \
	} \
} while (0)

void test_starts(void);

/* ---- the phone ---- */

static struct wire pair[3];
static const uint32_t pads[3][2] = { { 35, 36 }, { 67, 68 }, { 33, 34 } };
static struct pad { uint32_t function; uint8_t pull; bool input, low; } pad[3][2];
static bool rail_1v8, rail_3v3, cpm_silent, rails_refused;
static uint32_t aoc_state = 3;          /* on, or 2 */
static unsigned rail_writes, unpowered, stray, writes_after_loss, pad_writes;
static uint64_t now_ns = 1000000000ull, lost_at_ns = UINT64_MAX;
static uint64_t start_deadline, awake_ns;
static struct icm_model imu;
static struct mmc_model mag;
static struct spl_model baro;
static struct tmd_model light;

/* the rear light sensor: this driver asks it who it is and writes nothing to it */
static unsigned rear_writes;
static uint8_t rear_read(struct wire_chip *c, uint8_t reg, unsigned index) { (void)c; return reg + index == 0 ? 0x70 : 0xa1; }
static void rear_write(struct wire_chip *c, uint8_t reg, unsigned index, uint8_t v) { (void)c; (void)reg; (void)index; (void)v; rear_writes++; }
static struct wire_chip rear = { .address = 0x20, .read = rear_read, .write = rear_write };

static void all_there(bool there);

static void
advance(uint64_t us)
{
	now_ns += us * 1000;
	for (int i = 0; i < 3; i++) {
		if (us < 5000) {
			wire_wait(&pair[i], (uint32_t)us);
		} else {
			pair[i].now_us += us;
			wire_look(&pair[i]);
		}
	}
	if (awake_ns != 0 && now_ns >= awake_ns) {
		awake_ns = 0;
		all_there(true);
	}
	if (now_ns >= lost_at_ns) {
		for (int i = 0; i < 6; i++) {
			pad[i / 2][i % 2].function = 1u << 1;           /* the AoC's own blocks have them */
		}
	}
}

static void
levels(int i)
{
	pair[i].no_pull_clock = pad[i][0].pull != LGA_PAD_PULL_UP;
	pair[i].no_pull_data = pad[i][1].pull != LGA_PAD_PULL_UP;
	wire_look(&pair[i]);
}

static struct pad *
find(enum lga_gpio_bank bank, uint32_t number, int *which, int *wire, bool writes)
{
	for (int i = 0; i < 3; i++) {
		for (int k = 0; k < 2; k++) {
			if (bank == LGA_GPIO_AOC && pads[i][k] == number) {
				*which = i;
				*wire = k;
				unpowered += writes && !(rail_1v8 && rail_3v3);
				writes_after_loss += writes && pad[i][k].function != 1;
				pad_writes += writes;
				return &pad[i][k];
			}
		}
	}
	stray++;
	return NULL;
}

const char *
hakios_lga_gpio_read(enum lga_gpio_bank bank, uint32_t number, struct lga_pad_state *s)
{
	int i, k;
	struct pad *p = find(bank, number, &i, &k, false);
	if (p == NULL) {
		return "no such pad";
	}
	*s = (struct lga_pad_state){ .function = p->function, .pull = p->pull, .driven = p->low,
		.level = p->input && wire_get(&pair[i], k == 0) };
	return NULL;
}

const char *
hakios_lga_gpio_open_drain(enum lga_gpio_bank bank, uint32_t number, bool high)
{
	int i, k;
	struct pad *p = find(bank, number, &i, &k, true);
	if (p == NULL) {
		return "no such pad";
	}
	p->low = !high;
	wire_set(&pair[i], k == 0, high);
	return NULL;
}

const char *
hakios_lga_gpio_pull(enum lga_gpio_bank bank, uint32_t number, uint8_t pull)
{
	int i, k;
	struct pad *p = find(bank, number, &i, &k, true);
	if (p == NULL) {
		return "no such pad";
	}
	p->pull = pull;
	levels(i);
	return NULL;
}

const char *
hakios_lga_gpio_input(enum lga_gpio_bank bank, uint32_t number)
{
	int i, k;
	struct pad *p = find(bank, number, &i, &k, true);
	if (p == NULL) {
		return "no such pad";
	}
	p->input = true;
	return NULL;
}

const char *
hakios_lga_cpm_power_get(uint8_t subsystem, uint32_t *state)
{
	CHECK(subsystem == CPM_SS_AOC);
	*state = aoc_state;
	return cpm_silent ? "the CPM does not answer" : NULL;
}

const char *
hakios_lga_cpm_sensor_rails(bool *on_1v8, bool *on_3v3)
{
	*on_1v8 = rail_1v8;
	*on_3v3 = rail_3v3;
	return NULL;
}

static void
all_there(bool there)
{
	imu.chip.gone = mag.chip.gone = baro.chip.gone = light.chip.gone = rear.gone = !there;
}

/* no chip answers before it has been awake for 40 ms */
static void
power(bool on)
{
	rail_1v8 = rail_3v3 = on;
	awake_ns = on ? now_ns + 40000000 : 0;
	all_there(false);
	baro.power_at = pair[2].now_us;
}

const char *
hakios_lga_cpm_sensor_rails_on(void)
{
	rail_writes++;
	if (rails_refused) {
		return "refused";
	}
	power(true);
	return NULL;
}

/* ---- the kernel ---- */

static struct { const char *name; uint32_t value; const char *text; } arg[16];
static unsigned args;
static char log_text[1 << 20];

int
say(const char *fmt, ...)
{
	const size_t at = strlen(log_text);
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(log_text + at, sizeof(log_text) - at, fmt, ap);
	va_end(ap);
	return n;
}

static unsigned
said(const char *what)
{
	unsigned n = 0;
	for (const char *at = log_text; (at = strstr(at, what)) != NULL; at++) {
		n++;
	}
	return n;
}

bool
PE_parse_boot_argn(const char *name, void *value, int size)
{
	CHECK(size == 4);
	for (unsigned i = 0; i < args; i++) {
		if (strcmp(arg[i].name, name) == 0 && arg[i].text == NULL) {
			memcpy(value, &arg[i].value, 4);
			return true;
		}
	}
	return false;
}

bool
PE_parse_boot_arg_str(const char *name, char *value, int size)
{
	for (unsigned i = 0; i < args; i++) {
		if (strcmp(arg[i].name, name) == 0 && arg[i].text != NULL) {
			snprintf(value, (size_t)size, "%s", arg[i].text);
			return true;
		}
	}
	return false;
}

static void
boot(const char *name, uint32_t value)
{
	arg[args].name = name;
	arg[args++].value = value;
}

static void
boot_text(const char *name, const char *text)
{
	arg[args].name = name;
	arg[args++].text = text;
}

static void (*later)(thread_call_param_t, thread_call_param_t);
thread_call_t thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *a) { (void)a; later = f; return &later; }
void thread_call_enter_delayed(thread_call_t call, uint64_t deadline) { CHECK(call == &later); start_deadline = deadline; }
void clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline) { *deadline = now_ns + n * unit; }
uint64_t mach_absolute_time(void) { return now_ns; }

/* what happens in a scenario while the driver waits */
static void (*events)(uint64_t ms);
static uint64_t t0_ns, slept_ms, waits;

void
delay_for_interval(uint32_t n, uint64_t unit)
{
	advance(n * unit / 1000);
	if (unit == NSEC_PER_MSEC) {
		slept_ms += n;
		waits++;
		if (events != NULL) {
			events((now_ns - t0_ns) / 1000000);
		}
	}
}

/* ---- who takes the samples ---- */

static bool tapped, opened;
static const struct hakios_sensor_source *source;
static unsigned got[SENSOR_TYPES];
static struct hakios_sensor_sample last[SENSOR_TYPES];

void hakios_sensor_feed_make_device(const struct hakios_sensor_source *from) { CHECK(source == NULL); source = from; }
bool hakios_sensor_feed_tapped(void) { return tapped; }
bool hakios_sensor_feed_open(void) { return opened; }

#ifdef HAKIOS_SENSOR_HID_RATES
/* the HID services: what iOS asked of each before the driver came, and how the driver hears of more */
static uint32_t ios_asks_ms[SENSOR_TYPES] = {
	[HAKIOS_SENSOR_ACCEL] = 50, [HAKIOS_SENSOR_GYRO] = 50, [HAKIOS_SENSOR_MAG] = 100, [HAKIOS_SENSOR_PRESSURE] = 1000,
};
static void (*hid_wants)(uint32_t type, uint32_t period_ms);

void
hakios_sensors_hid_rates(void (*wants)(uint32_t type, uint32_t period_ms))
{
	CHECK(hid_wants == NULL && wants != NULL);
	hid_wants = wants;
	for (uint32_t type = 1; type < SENSOR_TYPES; type++) {
		wants(type, ios_asks_ms[type]);
	}
}
#endif
void
hakios_sensor_feed_post(const struct hakios_sensor_sample *s)
{
	CHECK(s->type >= 1 && s->type < SENSOR_TYPES && s->time != 0 && s->time >= last[s->type].time);
	CHECK(source != NULL);
	got[s->type]++;
	last[s->type] = *s;
}

/* ---- the scenarios ---- */

static void
phone(void)
{
	for (int i = 0; i < 3; i++) {
		wire_init(&pair[i]);
		pair[i].now_us = now_ns / 1000;
		for (int k = 0; k < 2; k++) {
			pad[i][k] = (struct pad){ .function = 1, .pull = LGA_PAD_PULL_NONE };
		}
		levels(i);
	}
	icm_model_init(&imu, &pair[0].now_us);
	mmc_model_init(&mag, &pair[1].now_us);
	spl_model_init(&baro, &pair[2].now_us);
	tmd_model_init(&light, &pair[2].now_us);
	wire_add(&pair[0], &imu.chip);
	wire_add(&pair[1], &mag.chip);
	wire_add(&pair[2], &baro.chip);
	wire_add(&pair[2], &light.chip);
	wire_add(&pair[2], &rear);
	power(false);
	/* standing upright, a field to the north, a room */
	imu.g[0] = -1; imu.g[1] = 0; imu.g[2] = 0;
	mag.ut[0] = 10; mag.ut[1] = 20; mag.ut[2] = 40;
	memcpy(light.light, (double[5]){ 10, 5, 4, 2, 12 }, sizeof(light.light));
}

/* from the boot argument to the thread's end, `seconds` after which the AoC takes its pads */
static void
run(unsigned seconds)
{
	test_starts();
	if (later == NULL) {
		return;
	}
	CHECK(start_deadline >= now_ns + 1500 * NSEC_PER_MSEC);
	advance(start_deadline / 1000 - now_ns / 1000);
	t0_ns = now_ns;
	lost_at_ns = now_ns + seconds * 1000000000ull;
	later(NULL, NULL);
}

/* what has to be so after every scenario */
static void
no_harm(void)
{
	/* taken in the middle of a bit, it is seen at the next look at a level: three writes at most (a clock's fall, a bit, a clock's rise) */
	CHECK(unpowered == 0 && stray == 0 && writes_after_loss <= 3 && rear_writes == 0);
	for (int i = 0; i < 3; i++) {
		if (pair[i].broken != NULL) {
			fprintf(stderr, "lga_sensors_test: the wires' rule broken: %s\n", pair[i].broken);
			exit(1);
		}
		/* unless they are somebody else's by now: no wire left driven, the pulls as they were found */
		CHECK(pad[i][0].function != 1 || (!pad[i][0].low && !pad[i][1].low && pad[i][0].pull == LGA_PAD_PULL_NONE &&
		    pad[i][1].pull == LGA_PAD_PULL_NONE));
	}
}

static void
nothing_without_the_argument(void)
{
	run(1);
	CHECK(later == NULL && pad_writes == 0 && rail_writes == 0 && log_text[0] == 0);
}

static void
supplies_off_and_no_leave(void)
{
	boot("lga_sensors", 3);
	run(1);
	CHECK(rail_writes == 0 && pad_writes == 0 && source == NULL && said("lga_sensors_power=1 is not there") == 1);
}

static void
one_supply_refused(void)
{
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	rails_refused = true;
	run(1);
	CHECK(rail_writes == 1 && pad_writes == 0 && source == NULL);
}

static void
no_cpm(void)
{
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	cpm_silent = true;
	run(1);
	CHECK(rail_writes == 0 && pad_writes == 0 && said("the CPM does not answer") == 1);
}

/* the chips' wires are the core's pads: with the core off neither they nor the supplies are touched */
static void
the_core_is_off(void)
{
	power(true);
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	aoc_state = 1;
	run(1);
	CHECK(rail_writes == 0 && pad_writes == 0 && source == NULL && said("its pads not touched") == 1);
}

static void
supplies_already_on(void)
{
	power(true);
	boot("lga_sensors", 1);
	boot("lga_sensors_power", 1);
	run(1);
	CHECK(rail_writes == 0 && said(", there") == 5);
}

static void
a_look(void)
{
	boot("lga_sensors", 1);
	boot("lga_sensors_power", 1);
	run(1);
	CHECK(rail_writes == 1 && said(", there") == 5 && said("ID 0xe8") == 1 && said("ID 0x95") == 1 && source == NULL);
	CHECK(said("VD6282 (rear light, not used) at 0x20: ID 0x70, there") == 1);
	/* nothing was set up in any chip */
	CHECK(imu.resets == 0 && mag.set == 0 && mag.other_writes == 0 && (baro.reg[8] & 7) == 0 && light.reg[0x80] == 0);
}

static void
only_the_chips_named(void)
{
	boot("lga_sensors", 1);
	boot("lga_sensors_power", 1);
	boot("lga_sensors_chips", 3);
	run(1);
	CHECK(rear.messages == 0 && said(", there") == 2 && baro.chip.messages == 0 && light.chip.messages == 0 && pair[2].starts == 0);
	CHECK(!pad[2][0].input && !pad[2][1].input);
}

static void
to_the_log(void)
{
	boot("lga_sensors", 2);
	boot("lga_sensors_power", 1);
	run(5);
	CHECK(source == NULL && got[1] == 0);
	/* upright: 1 g along the phone's y, and one line of each kind a second */
	CHECK(said("accelerometer: 0 1000 0 mg") >= 4 && said("accelerometer:") <= 6);
	CHECK(said("gyroscope: 0 0 0 thousandths") >= 4 && said("magnetometer: -") >= 4);
	CHECK(said("barometer: 9") >= 3 && said("light: ") >= 4 && said("proximity: far") >= 4);
	CHECK(said("has its sensors back") == 1);
}

static void
all_to_ios(void)
{
	tapped = true;
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	boot("shub_hid", 0xf3);
	run(20);
	CHECK(source != NULL);
	/* how often, within a tenth: 50, 50, 100, 1000 ms, and light and proximity by turns */
	CHECK(got[HAKIOS_SENSOR_ACCEL] > 340 && got[HAKIOS_SENSOR_ACCEL] <= 401);
	CHECK(got[HAKIOS_SENSOR_GYRO] == got[HAKIOS_SENSOR_ACCEL]);
	CHECK(got[HAKIOS_SENSOR_MAG] > 170 && got[HAKIOS_SENSOR_MAG] <= 201);
	CHECK(got[HAKIOS_SENSOR_PRESSURE] >= 17 && got[HAKIOS_SENSOR_PRESSURE] <= 21);
	CHECK(got[HAKIOS_SENSOR_LIGHT] > 80 && got[HAKIOS_SENSOR_PROXIMITY] > 80);
	/* the phone's axes: x = the chip's y, y = its -x, z = its z; the magnetometer's -y, -x, -z */
	CHECK(last[HAKIOS_SENSOR_ACCEL].v[0] == 0 && last[HAKIOS_SENSOR_ACCEL].v[1] == 4096 && last[HAKIOS_SENSOR_ACCEL].scale == 8);
	CHECK(abs(last[HAKIOS_SENSOR_MAG].v[0] + 20 * 1000 / 15) <= 2 && abs(last[HAKIOS_SENSOR_MAG].v[1] + 10 * 1000 / 15) <= 2 &&
	    abs(last[HAKIOS_SENSOR_MAG].v[2] + 40 * 1000 / 15) <= 2);
	/* the wires: well under a twentieth of a core */
	const uint64_t ran_ms = (now_ns - t0_ns) / 1000000;
	CHECK((ran_ms - slept_ms) * 20 < ran_ms);
	CHECK(said("(1 in a row)") <= 1);
}

/* nobody, then the rotation's program, then one that says how often, then nobody again */
static unsigned at_open, at_rate, at_close, waits_idle;
static void
people(uint64_t ms)
{
	if (ms < 5000) {
		CHECK(got[HAKIOS_SENSOR_ACCEL] == 0 && (imu.reg[0x10] & 0x0f) != 0x0f);
		waits_idle = (unsigned)waits;
	} else if (ms < 10000) {
		if (!opened) {
			CHECK(waits_idle < 30);                 /* half a second at a time */
			opened = true;
		}
		at_open = got[HAKIOS_SENSOR_ACCEL];
	} else if (ms < 15000) {
		if (at_rate == 0) {
			CHECK(at_open > 80 && at_open <= 101);
			CHECK(got[HAKIOS_SENSOR_GYRO] == 0 && got[HAKIOS_SENSOR_LIGHT] == 0 && light.proxes == 0);
			CHECK((imu.reg[0x10] & 0x0f) == 0x03);
			source->rate(HAKIOS_SENSOR_GYRO, 10);
			source->rate(HAKIOS_SENSOR_ACCEL, HAKIOS_SENSOR_RATE_OFF);
			at_rate = 1;
		}
		at_rate = 1 + got[HAKIOS_SENSOR_GYRO];
	} else if (ms > 21000) {
		opened = true;          /* a chip nobody listens to is not asked, so the loss of its wires is found at the next message */
	} else if (opened) {
		CHECK(at_rate > 380 && at_rate <= 502 && got[HAKIOS_SENSOR_ACCEL] <= at_open + 1);
		opened = false;
		source->rates_over();
		at_close = got[HAKIOS_SENSOR_GYRO];
	} else if (ms > 16000) {
		CHECK((imu.reg[0x10] & 0x0f) == 0 && got[HAKIOS_SENSOR_GYRO] <= at_close + 1);
	}
}

static void
only_while_somebody_listens(void)
{
	events = people;
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	run(20);
	CHECK(at_close != 0);
}

#ifdef HAKIOS_SENSOR_HID_RATES
/* iOS asks for nothing, then for the accelerometer; a program asks for less, then for more, and goes; then iOS has enough */
static unsigned at_second[21], light_at_15;
static void
ios_asks(uint64_t ms)
{
	static uint64_t was;
	const uint64_t s = ms / 1000;

	if (s == was || s > 20) {
		return;
	}
	was = s;
	at_second[s] = got[HAKIOS_SENSOR_ACCEL];
	if (s == 3) {
		CHECK(at_second[3] == 0 && got[HAKIOS_SENSOR_GYRO] == 0 && got[HAKIOS_SENSOR_MAG] == 0 && got[HAKIOS_SENSOR_PRESSURE] == 0);
		CHECK((imu.reg[0x10] & 0x0f) != 0x0f);          /* never started */
		CHECK(got[HAKIOS_SENSOR_LIGHT] > 10 && got[HAKIOS_SENSOR_PROXIMITY] > 10);
		hid_wants(HAKIOS_SENSOR_ACCEL, 20);
	} else if (s == 6) {
		opened = true;
		source->rate(HAKIOS_SENSOR_ACCEL, 100);
	} else if (s == 9) {
		source->rate(HAKIOS_SENSOR_ACCEL, 10);
	} else if (s == 12) {
		opened = false;
		source->rates_over();
	} else if (s == 15) {
		hid_wants(HAKIOS_SENSOR_ACCEL, 0);
		hid_wants(HAKIOS_SENSOR_LIGHT, 1000);
		hid_wants(HAKIOS_SENSOR_PROXIMITY, 1000);
		light_at_15 = got[HAKIOS_SENSOR_LIGHT];
	} else if (s == 18) {
		CHECK((imu.reg[0x10] & 0x0f) == 0);
		opened = true;          /* the rotation's program, which says nothing: the usual rate */
	}
}

static void
as_often_as_ios_asks(void)
{
	tapped = true;
	events = ios_asks;
	memset(ios_asks_ms, 0, sizeof(ios_asks_ms));
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	boot("shub_hid", 0xf3);
	run(20);
	CHECK(at_second[6] - at_second[3] > 130 && at_second[6] - at_second[3] <= 151);
	CHECK(at_second[9] - at_second[6] > 130 && at_second[9] - at_second[6] <= 151);
	CHECK(at_second[12] - at_second[9] > 230 && at_second[12] - at_second[9] <= 301);
	CHECK(at_second[15] - at_second[12] > 130 && at_second[15] - at_second[12] <= 151);
	CHECK(at_second[18] - at_second[15] <= 1 && got[HAKIOS_SENSOR_ACCEL] - at_second[18] > 30);
	CHECK(got[HAKIOS_SENSOR_GYRO] == 0 && light_at_15 > 60 && got[HAKIOS_SENSOR_LIGHT] - light_at_15 <= 6);
}
#endif

/* one chip gone for a while: the others go on, it comes back, and the log is not full of it */
static unsigned gone_got, imu_got;
static void
mag_goes(uint64_t ms)
{
	mag.chip.gone = (ms > 3000 && ms < 100000) || (ms > 150000 && ms < 151000);
	if (ms < 100000) {
		gone_got = got[HAKIOS_SENSOR_MAG];
		imu_got = got[HAKIOS_SENSOR_ACCEL];
	}
}

static void
a_chip_goes_and_comes_back(void)
{
	tapped = true;
	events = mag_goes;
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	boot("shub_hid", 0x41);
	run(180);
	CHECK(gone_got > 20 && gone_got < 32 && imu_got > 1700 && got[HAKIOS_SENSOR_MAG] > gone_got + 200);
	CHECK(said("MMC5616WA: ") >= 3 && said("MMC5616WA: ") <= 9);
	/* the second time is a first failure again, with a short wait after it */
	CHECK(said("MMC5616WA: no chip answers at this address (1 in a row)") == 2);
}

/* programs that ask for more than a chip can, and for more after a long wait was promised */
static unsigned slow_got;
static void
hurry(uint64_t ms)
{
	if (source == NULL) {
		return;
	}
	if (ms < 1000) {
		source->rate(HAKIOS_SENSOR_ACCEL, 1);
		source->rate(HAKIOS_SENSOR_PRESSURE, 60000);
	} else if (ms < 3000) {
		slow_got = got[HAKIOS_SENSOR_PRESSURE];
	} else {
		source->rate(HAKIOS_SENSOR_PRESSURE, 500);
	}
}

static void
rates_out_of_reach(void)
{
	events = hurry;
	opened = true;
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	run(8);
	CHECK(got[HAKIOS_SENSOR_ACCEL] > 500 && got[HAKIOS_SENSOR_ACCEL] <= 801);
	CHECK(slow_got <= 1 && got[HAKIOS_SENSOR_PRESSURE] >= 8 && got[HAKIOS_SENSOR_PRESSURE] <= 12);
}

/* the AoC takes the wires in the middle: seen before anything is written, for good */
static void
the_aoc_takes_the_wires(void)
{
	tapped = true;
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	boot("shub_hid", 3);
	run(2);
	CHECK(said("somebody else has the sensors' wires") == 1 && got[HAKIOS_SENSOR_ACCEL] > 20);
	CHECK((now_ns - t0_ns) / 1000000 < 2600);
	CHECK(pad[0][0].pull == LGA_PAD_PULL_UP);       /* not touched again */
}

static void
wires_that_are_somebody_elses(void)
{
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	pad[0][1].function = 1u << 1;
	pad[1][0].function = 1u << 1;
	pad[2][0].function = 0;
	run(1);
	CHECK(pad_writes == 0 && source == NULL && said("so somebody else's") == 5);
}

static void
other_axes(void)
{
	tapped = true;
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	boot("shub_hid", 0x41);
	boot("lga_sensors_ms", 100);
#ifdef HAKIOS_SENSOR_HID_RATES
	ios_asks_ms[HAKIOS_SENSOR_ACCEL] = 100;
#endif
	boot_text("lga_sensors_axes", "1,2,3");
	boot_text("lga_sensors_mag_axes", "1,2,-3");    /* a mirror: refused */
	run(3);
	CHECK(last[HAKIOS_SENSOR_ACCEL].v[0] == -4096 && last[HAKIOS_SENSOR_ACCEL].v[1] == 0);
	CHECK(got[HAKIOS_SENSOR_ACCEL] >= 25 && got[HAKIOS_SENSOR_ACCEL] <= 31);
	CHECK(last[HAKIOS_SENSOR_MAG].v[0] < -1000 && said("is not a turn") == 1);
}

static void
in_step_with_the_display(void)
{
	tapped = true;
	light.display = true;
	boot("lga_sensors", 3);
	boot("lga_sensors_power", 1);
	boot("shub_hid", 0x10);
	boot("lga_sensors_vsync", 1);
	run(3);
	CHECK(light.reg[0x87] == 0x55 && got[HAKIOS_SENSOR_LIGHT] >= 12 && light.proxes == 0 && got[HAKIOS_SENSOR_PROXIMITY] == 0);
}

/* every way to write three axes: exactly the 24 that are turns are taken */
static void
turns(void)
{
	unsigned good = 0;
	int8_t t[3] = { 1, 2, 3 };
	for (int i = 0; i < 6 * 6 * 6; i++) {
		static const int one[6] = { 1, 2, 3, -1, -2, -3 };
		const int a[3] = { one[i % 6], one[i / 6 % 6], one[i / 36] };
		int32_t v[4] = { 100, 200, 300, 7 };
		char text[16];
		snprintf(text, sizeof(text), "%d,%d,%d", a[0], a[1], a[2]);
		if (!sensor_turn_parse(text, t)) {
			continue;
		}
		good++;
		CHECK(t[0] == a[0] && t[1] == a[1] && t[2] == a[2]);
		/* the determinant of what it does to the three unit vectors is 1 */
		int32_t m[3][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } };
		for (int k = 0; k < 3; k++) {
			sensor_turn(t, m[k]);
		}
		CHECK(m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
		    m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]) == 1);
		sensor_turn(t, v);
		CHECK(v[3] == 7);
		for (int k = 0; k < 3; k++) {
			CHECK(v[k] == (a[k] < 0 ? -100 * -a[k] : 100 * a[k]));
		}
	}
	CHECK(good == 24);
	CHECK(!sensor_turn_parse("", t) && !sensor_turn_parse("1", t) && !sensor_turn_parse("1,2,3,", t) && !sensor_turn_parse("4,1,2", t) &&
	    !sensor_turn_parse("1 2 3", t) && !sensor_turn_parse("--1,2,3", t));
}

int
main(void)
{
	static const struct { const char *name; void (*f)(void); } scenario[] = {
#define S(f) { #f, f }
		S(nothing_without_the_argument), S(supplies_off_and_no_leave), S(one_supply_refused), S(no_cpm), S(the_core_is_off), S(supplies_already_on), S(a_look),
		S(only_the_chips_named), S(to_the_log), S(all_to_ios), S(only_while_somebody_listens), S(a_chip_goes_and_comes_back),
		S(rates_out_of_reach), S(the_aoc_takes_the_wires), S(wires_that_are_somebody_elses), S(other_axes), S(in_step_with_the_display), S(turns),
#ifdef HAKIOS_SENSOR_HID_RATES
		S(as_often_as_ios_asks),
#endif
	};
	for (unsigned i = 0; i < sizeof(scenario) / sizeof(scenario[0]); i++) {
		int status = 0;
		fflush(NULL);
		const pid_t child = fork();
		CHECK(child >= 0);
		if (child == 0) {
			alarm(20);
			phone();
			scenario[i].f();
			no_harm();
			if (getenv("SENSORS_LOG") != NULL) {
				printf("--- %s\n%s", scenario[i].name, log_text);
			}
			exit(0);
		}
		CHECK(waitpid(child, &status, 0) == child);
		if (status != 0) {
			fprintf(stderr, "lga_sensors_test: failed: %s (%s)\n", scenario[i].name, WIFSIGNALED(status) ? strsignal(WTERMSIG(status)) : "a check");
			return 1;
		}
	}
	printf("lga_sensors_test: %zu scenarios, all good\n", sizeof(scenario) / sizeof(scenario[0]));
	return 0;
}
