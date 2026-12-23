// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's temperature driver as it stands (hakios.lga_thermal.c, hakios.lga_thermal_act.c, with the shared
 * hakios.thermal_provider.c) on a made-up phone, under the sanitizers: tools/lga-thermal-test.sh. The phone is a CPM with ten
 * zones and eight thermistors that counts what it is told, a gauge, a scheduler and a power switch.
 */
#include "lga_thermal_kernel.h"
#include "hakios.cpm_thermal.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_thermal_rules.h"
#include "hakios.thermal_provider.h"
#undef snprintf
#undef strlcpy
#undef strlcat
#include <setjmp.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { if (failed++ < 40) printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* the phone */
static const char *line = "";
static char said[65536];
static uint16_t zone_c[10], share[8];
static const char *zone_why[10], *ntc_why;
static int battery_c, told_ntc, told_stock, asked, reboots, halts, masks, threads;
static uint32_t mask = UINT32_MAX;
static uint64_t next_ms, now_ms;
static void (*world)(void);            /* what the phone does by itself as time goes on */
static void (*callback)(thread_call_param_t, thread_call_param_t);
static ml_topology_cpu_t cpus[8];
static ml_topology_info_t topology = { 8, cpus, &cpus[0] };
static bool cut;                        /* a text was cut short */
static int restarts;
static uint32_t idle[8];
static bool core_off[8];

int (*PE_halt_restart)(unsigned int type);
void test_starts(void);
int test_ask_thermal_max_mc(void), test_ask_thermal_hottest(void), test_ask_thermal_sensors(void), test_ask_thermal_reads(void),
    test_ask_thermal_running(void), test_ask_thermal_pressure(void), test_ask_thermal(void);
static int an_int;
static const char *a_text;

int
say(const char *fmt, ...)
{
	size_t n = strlen(said);
	va_list ap;
	va_start(ap, fmt);
	int len = vsnprintf(said + n, sizeof(said) - n, fmt, ap);
	va_end(ap);
	cut = cut || len > 255 /* what the kernel's console shows of a line */ || n + (size_t)len >= sizeof(said);
	return 0;
}

bool
PE_parse_boot_argn(const char *name, void *value, int size)
{
	const size_t n = strlen(name);
	for (const char *w = line; w != NULL && *w; w = strchr(w, ' '), w = w ? w + 1 : w) {
		if (strncmp(w, name, n) == 0 && w[n] == '=') {
			uint32_t v = (uint32_t)strtoul(w + n + 1, NULL, 0);
			CHECK(size == 4, "a number of four bytes");
			memcpy(value, &v, 4);
			return true;
		}
	}
	return false;
}

void test_print(char *to, size_t cap, const char *fmt, ...) { va_list ap; va_start(ap, fmt); cut |= vsnprintf(to, cap, fmt, ap) >= (int)cap; va_end(ap); }
void test_copy(char *to, const char *from, size_t cap) { cut |= strlen(from) >= cap; snprintf(to, cap, "%s", from); }
void test_append(char *to, const char *from, size_t cap) { size_t n = strlen(to); test_copy(to + n, from, cap - n); }
int sysctl_handle_int(void *oidp, void *arg1, int arg2, struct sysctl_req *req) { (void)oidp; (void)req; CHECK(arg1 == NULL, "read only"); an_int = arg2; return 0; }
int sysctl_handle_string(void *oidp, char *arg1, int arg2, struct sysctl_req *req) { (void)oidp; (void)req; CHECK(arg2 == 0, "read only"); a_text = arg1; return 0; }

thread_call_t thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *arg) { (void)arg; callback = f; return &callback; }
void thread_call_enter_delayed(thread_call_t call, uint64_t deadline) { CHECK(call == &callback, "its own call"); next_ms = deadline; }
void clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline) { *deadline = n * unit / NSEC_PER_MSEC; }
kern_return_t
kernel_thread_start(void (*run)(void *, wait_result_t), void *arg, thread_t *thread)
{
	*thread = NULL;
	threads++;
	run(arg, 0);
	return KERN_SUCCESS;
}
const ml_topology_info_t *ml_get_topology_info(void) { return &topology; }
void sched_perfcontrol_update_recommended_cores(uint32_t m) { mask = m; masks++; }
int reboot_kernel(int how, char *message) { CHECK(how == RB_HALT && message == NULL, "a halt, in order"); reboots++; return 0; }
static int switch_off(unsigned int type) { if (type == kPERestartCPU) { CHECK(halts > 0, "a restart only after an off"); restarts++; } else { CHECK(type == kPEHaltCPU, "off"); halts++; } return -1; }
void clock_get_uptime(uint64_t *now) { *now = now_ms * NSEC_PER_MSEC; }
processor_t cpu_to_processor(int cpu) { return (processor_t)(uintptr_t)(cpu + 1); }
kern_return_t
processor_info(processor_t p, int flavor, host_t *host, processor_info_t info, mach_msg_type_number_t *count)
{
	const int cpu = (int)(uintptr_t)p - 1;
	*host = NULL;
	if (flavor == PROCESSOR_BASIC_INFO) {
		CHECK(*count == PROCESSOR_BASIC_INFO_COUNT, "room for it");
		((processor_basic_info_data_t *)(void *)info)->running = !core_off[cpu];
	} else {
		CHECK(flavor == PROCESSOR_CPU_LOAD_INFO && *count == PROCESSOR_CPU_LOAD_INFO_COUNT, "room for it");
		((processor_cpu_load_info_data_t *)(void *)info)->cpu_ticks[CPU_STATE_IDLE] = idle[cpu];
	}
	return KERN_SUCCESS;
}

const char *
hakios_lga_cpm_temperature(uint8_t zone, uint16_t *celsius, bool *off)
{
	asked++;
	if (zone_why[zone] == NULL) {
		*celsius = zone_c[zone];
	}
	*off = cpm_thermal_nothing_now(zone_why[zone]);
	return zone_why[zone];
}
uint32_t hakios_lga_cpm_caps(void) { return 17; }
const char *hakios_lga_cpm_thermistor(uint8_t ntc, uint16_t *v) { asked++; if (ntc_why == NULL) { *v = share[ntc]; } return ntc_why; }
const char *hakios_lga_cpm_thermistors_on(void) { told_ntc++; CHECK(asked == 0, "told before anything is asked"); return NULL; }
const char *hakios_lga_cpm_thermal_stock(uint8_t zone) { CHECK(zone == told_stock && asked == 0, "the zones in order, before anything is asked"); told_stock++; return zone == 6 ? "refused" : NULL; }
int hakios_battery_temperature(void) { return battery_c; }

static bool
one_round(void)
{
	if (next_ms == 0) {
		return false;
	}
	now_ms += next_ms;
	next_ms = 0;
	if (world != NULL) {
		world();
	}
	callback(NULL, NULL);
	return true;
}

static void
rounds(int n)
{
	while (n-- > 0 && one_round()) {
	}
}

/* time goes by; up to the round that asks every sensor, and with it */
static void
seconds(int n)
{
	const uint64_t end = now_ms + 1000u * (uint64_t)n;

	while (now_ms < end && one_round()) {
	}
}

/* a boot: each in a process of its own, as the driver keeps its state from the start to the end of one */
static void
boot(const char *arguments)
{
	line = arguments;
	battery_c = 30;
	PE_halt_restart = switch_off;
	for (int i = 0; i < 10; i++) {
		zone_c[i] = 40;
	}
	for (unsigned i = 0; i < 8; i++) {
		share[i] = 36561;               /* 35.0 C */
		cpus[i].cpu_id = i;
		cpus[i].phys_id = i << 8;
	}
	test_starts();
}

static int
ask_int(int (*f)(void))
{
	CHECK(f() == 0, "asked");
	return an_int;
}

static const char *
ask_text(int (*f)(void))
{
	CHECK(f() == 0, "asked");
	return a_text;
}

static void
not_started(void)
{
	boot("lga_cpm=3");
	CHECK(next_ms == 0 && said[0] == 0 && ask_int(test_ask_thermal_running) == 0 && ask_int(test_ask_thermal_max_mc) == -273000 &&
	    ask_text(test_ask_thermal)[0] == 0 && ask_int(test_ask_thermal_pressure) == 0, "without lga_thermal= nothing at all");
	boot("lga_cpm=3 lga_thermal=0");
	CHECK(next_ms == 0 && said[0] == 0, "nor with 0");
	boot("lga_cpm=3 lga_thermal=5");
	CHECK(next_ms == 0 && strstr(said, "5 is no step"), "nor with a step there is not");
	boot("lga_thermal=2");
	CHECK(next_ms == 0 && strstr(said, "lga_cpm=3 is not on the command line"), "nor without the CPM");
	boot("lga_thermal=4 lga_cpm=2");
	CHECK(next_ms == 0 && asked == 0 && told_stock == 0 && ask_int(test_ask_thermal_running) == 0, "nor with half of it");
}

static void
one_look(void)
{
	boot("lga_cpm=3 lga_thermal=1");
	CHECK(next_ms == 1000, "after the CPM's start");
	zone_c[0] = 120;
	zone_why[6] = cpm_thermal_is_off;
	battery_c = -273;
	seconds(50);
	CHECK(asked == 18 && told_ntc == 0 && told_stock == 0 && next_ms == 0, "every sensor asked once, nothing told");
	CHECK(strstr(said, "BIG=120.0 BIG_MID=40.0 ") && strstr(said, "AUR=? ") && strstr(said, "AOC=40.0\nlga_thermal: the board: rfpa=35.0 ") &&
	    strstr(said, " soc_therm=35.0 battery=? skin=35.4\n"), "all of them in the log");
	CHECK(strstr(said, "AUR: that part of the chip is off") && strstr(said, "battery: its gauge says nothing"), "and why one has nothing");
	CHECK(masks == 0 && reboots == 0 && halts == 0 && ask_int(test_ask_thermal_running) == 0, "nothing done, nothing published");
}

static void
everyday(void)
{
	boot("lga_cpm=3 lga_thermal=2");
	seconds(1);
	CHECK(next_ms == 250 && asked == 18, "every sensor, and four times a second");
	seconds(1);
	CHECK(asked == 18 + 3 * 5 + 18, "between them the cores' zones and the GPU's");
	seconds(118);
	CHECK(told_ntc == 0 && told_stock == 0 && masks == 0, "nothing told, every core in use");
	CHECK(ask_int(test_ask_thermal_running) == 1 && ask_int(test_ask_thermal_pressure) == 0 && ask_int(test_ask_thermal_max_mc) == 40000 &&
	    ask_int(test_ask_thermal_reads) == 1 + 4 * 119 && strcmp(ask_text(test_ask_thermal_hottest), "BIG") == 0, "published");
	CHECK(strcmp(ask_text(test_ask_thermal_sensors), "BIG=40.0 BIG_MID=40.0 MID=40.0 LITTLE=40.0 GPU=40.0 TPU=40.0 AUR=40.0 ISP=40.0 "
	    "MEM=40.0 AOC=40.0 rfpa=35.0 quiet=35.0 charging=35.0 usb_pwr=35.0 flash=35.0 disp0=35.0 north=35.0 soc_therm=35.0 battery=30.0 skin=35.4") == 0,
	    "every sensor");
	int lines = 0;
	for (const char *p = said; (p = strstr(p, "BIG=")) != NULL; p++) {
		lines++;
	}
	CHECK(!strstr(said, "watch"), "no line a second unless asked for");
	CHECK(lines == 2 && strstr(said, "clock limits 17 times"), "a line a minute, with what the CPM did by itself");
	CHECK(strstr(ask_text(test_ask_thermal), "pressure 0 (nothing is hot)\n") && strstr(a_text, "BIG          40.0     85     95    102    115\n") &&
	    strstr(a_text, "soc_therm    35.0     65     70     75     80\n") && strstr(a_text, "battery      30.0     46     48     55     60\n") &&
	    strstr(a_text, "skin         35.4     43     45     52     55\n"), "the table");
	zone_why[6] = cpm_thermal_is_off; seconds(50);
	CHECK(ask_int(test_ask_thermal_pressure) == 0 && strstr(ask_text(test_ask_thermal_sensors), "AUR=? "), "a block switched off is not a broken sensor");
	zone_why[6] = NULL; seconds(1);
	for (int i = 0; i < 100; i++) {         /* the GPU sleeps between two pictures */
		zone_why[4] = i % 2 ? NULL : cpm_thermal_not_ready; rounds(1);
	}
	CHECK(ask_int(test_ask_thermal_pressure) == 0 && strstr(said, "GPU: the sensor is not ready") && !strstr(said, "GPU: reads again") &&
	    !strstr(strstr(said, "GPU: the sensor is not ready") + 1, "GPU: the sensor is not ready"), "nor is a GPU that rests, and it is said once");

	zone_c[1] = 60; seconds(1);
	zone_c[1] = 80; seconds(1);
	zone_c[1] = 90; seconds(1);
	CHECK(ask_int(test_ask_thermal_pressure) == 1 && next_ms == 100 && strstr(said, "level 1: BIG_MID at 90.0 C"), "moderate: iOS is told, and asked faster");
	CHECK(mask == 0xffffff7fu && masks == 1 && strstr(said, "core 7 (cpu 7) left idle"), "and the big core rests");
	CHECK(ask_int(test_ask_thermal_max_mc) == 90000 && strcmp(ask_text(test_ask_thermal_hottest), "BIG_MID") == 0, "the hottest named");
	zone_c[1] = 100; seconds(1);
	CHECK(ask_int(test_ask_thermal_pressure) == 2 && mask == 0xffffff1fu && masks == 2 && strstr(said, "core 5 (cpu 5) left idle"), "heavy: the three largest");
	CHECK(strstr(ask_text(test_ask_thermal), "pressure 2 (from BIG_MID)"), "the table says why");
	zone_c[1] = 105; seconds(10);
	CHECK(ask_int(test_ask_thermal_pressure) == 3 && mask == 0xffffff03u && masks == 3, "trapping: two are left; the scheduler told once");
	zone_c[1] = 60; seconds(2);
	zone_c[1] = 40; seconds(200);
	CHECK(ask_int(test_ask_thermal_pressure) == 0 && mask == UINT32_MAX && strstr(said, "every core in use again"), "cool: all of them back");
	CHECK(reboots == 0 && halts == 0, "never shut down");
}

static void
too_hot(void)
{
	boot("lga_cpm=3 lga_thermal=2 lga_thermal_park=0");
	seconds(1);
	zone_c[0] = 65; zone_c[2] = 60; seconds(1);
	zone_c[0] = 90; seconds(1);
	zone_c[0] = 115; rounds(2);
	CHECK(reboots == 0 && ask_int(test_ask_thermal_pressure) == 3, "two readings at 115");
	rounds(1);
	CHECK(reboots == 1 && threads == 1 && halts == 0 && strstr(said, "TOO HOT: BIG at 115.0 C"), "the third: iOS is shut down");
	zone_c[0] = 95; seconds(50);
	CHECK(reboots == 1 && halts == 0, "once, and cooler does not call it off");
	seconds(20);
	CHECK(reboots == 1 && halts > 0 && strstr(said, "still on after 60 s"), "a minute later still on: switched off");
	CHECK(masks == 0, "lga_thermal_park=0: no core left alone");
}

/* eight cores at full load from the fifth second on: 40 to 103 C in two seconds, as measured on a phone, and nothing cools it */
static uint64_t rested_ms, two_left_ms, stopped_ms, off_ms;
static void
heating(void)
{
	const int32_t mc = now_ms < 5000 ? 40000 : 40000 + (int32_t)(now_ms - 5000) * 63 / 2;

	for (int i = 0; i < 4; i++) {
		zone_c[i] = (uint16_t)(mc < 140000 ? mc / 1000 : 140);
	}
	rested_ms = rested_ms == 0 && masks != 0 ? now_ms : rested_ms;
	two_left_ms = two_left_ms == 0 && mask == 0xffffff03u ? now_ms : two_left_ms;
	stopped_ms = stopped_ms == 0 && reboots != 0 ? now_ms : stopped_ms;
	off_ms = off_ms == 0 && halts != 0 ? now_ms : off_ms;
}

static void
full_load(void)
{
	boot("lga_cpm=3 lga_thermal=2");
	world = heating;
	seconds(12);
	/* each is seen a round after it was done; BIG's first point, 85 C, is reached at 6430 ms, its third, 102, at 6970, 115 at 7382, 120 at 7540 */
	CHECK(rested_ms >= 6430 && rested_ms <= 6630, "the big core rests 0.1 s after 85 C");
	CHECK(two_left_ms >= 6970 && two_left_ms <= 7170, "two cores left 0.1 s after 102");
	CHECK(stopped_ms >= 7382 && stopped_ms <= 7782, "the shutdown 0.3 s after 115");
	CHECK(off_ms >= 7540 && off_ms <= 7840 && strstr(said, "FAR TOO HOT: BIG at 12"), "switched off 0.2 s after 120, iOS down or not");
	CHECK(restarts == halts && halts < 8, "a restart if that does not work, and tried again once a second");
	CHECK(reboots == 1 && !strstr(said, "gives nothing") && !strstr(said, "has given nothing"), "and every reading believed");
}

/* the first runs on a phone: a line a second */
static void
at_work(void)
{
	static uint64_t last;

	zone_c[2] = now_ms % 1000 == 500 ? 47 : 41;
	for (int i = 0; i < 8; i++) {           /* core 1 half idle, 2 never, 6 and 7 not started, the others always */
		idle[i] += (uint32_t)(now_ms - last) / 10 / (i == 1 ? 2 : 1) * (i != 2 && i < 6);
	}
	last = now_ms;
}

static void
watched(void)
{
	boot("lga_cpm=3 lga_thermal=2 lga_thermal_watch=1 lga_thermal_cut=45");
	world = at_work;
	core_off[6] = core_off[7] = true;
	seconds(1);
	CHECK(strstr(said, "watch 0: BIG=40 BIG_MID=40 MID=41 LITTLE=40 GPU=40 TPU=40 AUR=40 ISP=40 MEM=40 AOC=40 skin=35; idle 0:- 1:- 2:- 3:- 4:- 5:- 6:- 7:-; level 0\n"),
	    "the first line: no share of a second yet");
	zone_why[5] = "refused";
	seconds(2);
	CHECK(strstr(said, "watch 1: BIG=40 BIG_MID=40 MID=47 ") && strstr(said, " TPU=? ") && strstr(said, "; idle 0:100 1:4") &&
	    strstr(said, " 2:0 3:100 4:100 5:100 6:- 7:-; level 0\n") && strstr(said, "watch 2: ") && !strstr(said, "watch 3: "),
	    "then a line a second: the highest reading in it, the idle share");
	CHECK(halts == 0, "one zone at 47, the others at 40: not cut off at 45");
	world = NULL;
	for (int i = 0; i < 10; i++) {
		zone_c[i] = 60;
	}
	seconds(1);
	zone_c[2] = 41;
	const char *before = strstr(said, "watch 3: ");
	CHECK(before != NULL && halts > 0 && strstr(said, "FAR TOO HOT: BIG at 60.0 C"), "at 60 it is: lga_thermal_cut=45");
	seconds(2);
	before = strstr(said, "watch 5: ");
	CHECK(before != NULL && strstr(before, " MID=41 "), "the highest of its own second, not of all time");
}

static void
critical(void)
{
	boot("lga_cpm=3 lga_thermal=3");
	zone_c[0] = 62;
	seconds(1);
	CHECK(told_ntc == 1 && told_stock == 0, "the thermistors switched on, no governor's settings");
	share[7] = 17741; seconds(1);           /* 65 C: too far from 35 for one second */
	seconds(1);
	CHECK(ask_int(test_ask_thermal_pressure) == 1, "the board at 65: moderate");
	share[7] = 11714; seconds(3);           /* 80 C */
	CHECK(reboots == 1 && strstr(said, "TOO HOT: soc_therm at 80.0 C"), "stock's critical point");
}

/* the chip far from its limits, the phone too hot to hold: every thermistor at 50, then 55 */
static void
in_the_hand(void)
{
	boot("lga_cpm=3 lga_thermal=3");
	seconds(1);
	zone_c[4] = 70;
	for (int i = 0; i < 8; i++) {
		share[i] = 26180;
	}
	seconds(2);
	CHECK(ask_int(test_ask_thermal_pressure) == 2 && strstr(said, "level 2: skin at 50.5 C") && reboots == 0, "50 in the hand: heavy");
	for (int i = 0; i < 8; i++) {
		share[i] = 23102;
	}
	seconds(2);
	CHECK(reboots == 0, "55, twice");
	seconds(1);
	CHECK(reboots == 1 && strstr(said, "TOO HOT: skin at 55.5 C"), "55: shut down, in the third second");
}

/* a chip at work and one broken thermistor, from the start: `flash`, which has the largest share in the surface */
static void
one_broken(void)
{
	boot("lga_cpm=3 lga_thermal=3 lga_thermal_watch=1");
	for (int i = 0; i < 10; i++) {
		zone_c[i] = 58;
	}
	share[4] = 65535;
	seconds(10);
	CHECK(ask_int(test_ask_thermal_pressure) == 2 && reboots == 0 && strstr(said, "skin has given nothing to believe") && strstr(said, "AOC=58 skin=?; idle"),
	    "hanging loose: the surface is lost, not cool");
	for (int i = 0; i < 8; i++) {
		share[i] = i == 4 ? 65535 : 26180;
	}
	seconds(3);
	CHECK(ask_int(test_ask_thermal_pressure) == 2 && reboots == 0 && strstr(ask_text(test_ask_thermal_sensors), "flash=? ") && strstr(a_text, "skin=49."),
	    "the others at 50: hot at the least");
	for (int i = 0; i < 8; i++) {
		share[i] = i == 4 ? 65535 : 22000;
	}
	seconds(3);
	CHECK(reboots == 1 && strstr(said, "TOO HOT: skin at 5"), "at 57: shut down without it");
}

static void
one_stuck_hot(void)
{
	boot("lga_cpm=3 lga_thermal=3");
	for (int i = 0; i < 10; i++) {
		zone_c[i] = 58;
	}
	share[7] = 11714;                       /* soc_therm at 80 beside a chip at 58 */
	seconds(100);
	CHECK(ask_int(test_ask_thermal_pressure) == 3 && strstr(said, "soc_therm is at its limit and the sensors around it are not"), "held as hot, said");
	share[7] = 20000;                       /* at 61, as it may be when the chip works; flash at 125 */
	share[4] = 3455;
	seconds(100);
	CHECK(ask_int(test_ask_thermal_pressure) == 3 && strstr(said, "skin is at its limit and the sensors around it are not"), "the surface too");
	CHECK(reboots == 0 && halts == 0, "and neither shuts the phone down");
}

static void
blind(void)
{
	boot("lga_cpm=3 lga_thermal=2");
	seconds(5);
	for (int i = 0; i < 10; i++) {
		zone_why[i] = "the CPM's mailbox failed earlier";
	}
	ntc_why = "the CPM's mailbox failed earlier";
	seconds(100);
	CHECK(ask_int(test_ask_thermal_pressure) == 2 && ask_int(test_ask_thermal_max_mc) == -273000 && ask_text(test_ask_thermal_hottest)[0] == 0 &&
	    reboots == 0 && halts == 0, "the CPM gone: heavy, no temperature, no shutdown");
	CHECK(strstr(ask_text(test_ask_thermal_sensors), "AOC=? rfpa=? ") && strstr(a_text, "soc_therm=? battery=30.0 skin=?"), "and every sensor of it without one");
	CHECK(strstr(said, "BIG has given nothing to believe 3 times in a row"), "said");
	int lines = 0;
	for (const char *p = said; (p = strstr(p, "MID: the CPM's mailbox failed earlier")) != NULL; p++) {
		lines++;
	}
	CHECK(lines == 2, "once a sensor (BIG_MID and MID), not every time");
	share[3] = 65535;
	ntc_why = NULL;
	seconds(1);
	CHECK(strstr(said, "usb_pwr: its register is no temperature") && strstr(said, "quiet: reads again"), "a thermistor that hangs loose");
	CHECK(strstr(said, "skin: not every thermistor it is made of has a reading"), "and the surface not made up without it");
}

static void
stock_settings(void)
{
	boot("lga_cpm=3 lga_thermal=4 lga_thermal_stop=50");
	seconds(3);
	CHECK(told_ntc == 1 && told_stock == 10, "each zone's settings, once");
	CHECK(strstr(said, "BIG: the CPM has the stock settings") && strstr(said, "AUR: refused"), "each answer said");
	CHECK(reboots == 0 && strstr(ask_text(test_ask_thermal), "BIG          40.0     85     95    102     50\n"), "the limit lowered to 50 shown");
	for (int i = 0; i < 10; i++) {
		zone_c[i] = 51;
	}
	rounds(3);
	CHECK(reboots == 1, "and kept");
}

static void
odd_limits(void)
{
	boot("lga_cpm=3 lga_thermal=2 lga_thermal_stop=130 lga_thermal_cut=120");
	CHECK(strstr(said, "lga_thermal_cut=120 is not 40 to 119"), "nor the cut-off");
	CHECK(strstr(said, "lga_thermal_stop=130 is not 40 to 114"), "a limit over the stock one: refused");
	zone_c[2] = 120;
	seconds(10);
	CHECK(reboots == 0 && strstr(said, "MID is at its limit and the sensors around it are not"), "a zone alone at 120 in a cool chip: said, the phone stays on");
	PE_halt_restart = NULL;
	zone_c[3] = 60;
	seconds(100);
	CHECK(reboots == 0 && threads == 0 && strstr(said, "no way to switch the phone off"), "nothing to switch off with: said");
}

/* a phone whose driver has temperatures and no pressure for iOS, the Galaxy S9's and the POCO's */
static void
another_phone(void)
{
	static int max_mc = 51000, reads = 7;
	static const struct hakios_thermal_provider s9 = { .name = "exynos_tmu", .max_mc = &max_mc, .hottest = "BIG", .sensors = "BIG=51.0", .reads = &reads };

	CHECK(hakios_thermal_register(&s9) == 0, "registered");
	CHECK(ask_int(test_ask_thermal_max_mc) == 51000 && ask_int(test_ask_thermal_reads) == 7 && strcmp(ask_text(test_ask_thermal_sensors), "BIG=51.0") == 0,
	    "its temperatures as before");
	CHECK(ask_int(test_ask_thermal_running) == 0 && ask_int(test_ask_thermal_pressure) == 0 && ask_text(test_ask_thermal)[0] == 0, "and no pressure");
	boot("lga_cpm=3 lga_thermal=2");
	seconds(1);
	CHECK(strstr(said, "another driver has the names") && ask_int(test_ask_thermal_max_mc) == 51000, "the first keeps the names");
}

int
main(void)
{
	static void (*const boots[])(void) = { another_phone, not_started, one_look, everyday, too_hot, full_load, watched, critical, in_the_hand, one_broken, one_stuck_hot, blind, stock_settings, odd_limits };
	int bad = 0;

	for (unsigned i = 0; i < sizeof(boots) / sizeof(boots[0]); i++) {
		int status;
		fflush(stdout);
		pid_t pid = fork();
		if (pid == 0) {
			boots[i]();
			CHECK(!cut, "no text cut short");
			printf("lga_thermal_driver_test: boot %u: %d checks, %d failed\n", i + 1, checks, failed);
			fflush(stdout);
			_exit(failed != 0);
		}
		bad += pid < 0 || waitpid(pid, &status, 0) != pid || status != 0;
	}
	return bad != 0;
}
