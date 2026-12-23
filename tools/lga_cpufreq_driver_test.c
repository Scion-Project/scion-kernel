// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's CPU speed driver as it stands (hakios.lga_cpufreq.c with the shared law, hakios.scion_gov.c) on a made-up phone,
 * under the sanitizers: tools/lga-cpufreq-test.sh. The phone is four speed registers that remember every write, eight cores with a
 * load, a thermal driver that reads as often as the real one, a battery's gauge, and a chip that heats: by the power table of the stock device tree
 * (pixel-em, its first profile), scaled so that eight cores at full speed go from 40 to 103 C in two seconds, as was seen on one.
 */
#include "lga_cpufreq_kernel.h"
#include "hakios.cpm_speed.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_speed_table.h"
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
static char said[1 << 20];
static bool cut, phone = true, tables = true, thermal = true, frozen, unread;
static uint32_t reg[4], writes, reads_of_regs;
static uint32_t slowest_allowed[4];     /* test: the CPM's own cap, a level; a faster write is taken as this */
static int stuck = -1, garbage = -1;    /* a register that ignores writes; that turns to garbage */
static uint32_t most_khz[4];            /* the fastest ever written, since cleared */
static int32_t pressure;
static int thermal_reads, pinned_mc = -1;
static uint32_t caps;
static double temp = 40, peak, busy[8], done_ghz_s;
static uint64_t now_us, idle_us[8] = { 5, 5, 5, 5, 5, 5, 5, 5 }, next_read_us;
static int seen_mc = HAKIOS_THERMAL_NOT_READ_MC;
static bool never_idle[8];
static bool gauge = true;
static struct hakios_battery_shown shown = { .percent = 80, .mv = 4100, .ma = -500, .temperature_centi = 2500 };
static unsigned asked_gauge;
static void (*world)(void);             /* what happens as time goes on */
static uint64_t until_us;
static jmp_buf over;
static void (*callback)(thread_call_param_t, thread_call_param_t);
static uint64_t first_ms;
static ml_topology_cpu_t cpus[8];
static ml_topology_info_t topology = { 8, cpus, &cpus[0] };
static bool ended;
static unsigned measured;
void test_starts(void);

/* the chip's tables: MHz and mW, the stock device tree's first revision of them; level 0 made one that is fused off */
struct point { uint16_t mhz, mw; };
static const struct point little[] = { { 2438, 2296 }, { 2246, 999 }, { 2092, 609 }, { 1996, 369 }, { 1766, 279 }, { 1632, 209 }, { 1459, 181 }, { 1286, 153 },
    { 1190, 134 }, { 1036, 124 }, { 883, 113 }, { 729, 99 }, { 533, 84 }, { 422, 73 }, { 268, 67 } };
static const struct point mid[] = { { 3100, 1999 }, { 2860, 1853 }, { 2649, 1345 }, { 2400, 963 }, { 2188, 740 }, { 2016, 585 }, { 1862, 480 }, { 1785, 388 },
    { 1651, 334 }, { 1516, 288 }, { 1382, 247 }, { 1267, 208 }, { 1075, 172 }, { 921, 146 }, { 729, 112 }, { 652, 98 }, { 499, 70 }, { 307, 50 } };
static const struct point big[] = { { 3782, 4900 }, { 3398, 4337 }, { 3168, 2569 }, { 2937, 2079 }, { 2707, 1563 }, { 2457, 1231 }, { 2208, 982 }, { 2073, 817 },
    { 1920, 752 }, { 1766, 648 }, { 1593, 539 }, { 1420, 446 }, { 1305, 393 }, { 1152, 349 }, { 1036, 298 }, { 883, 261 }, { 614, 166 }, { 384, 115 } };
#define N(a) (sizeof(a) / sizeof(a[0]))
static const struct { const struct point *p; uint32_t n; } chip[4] = { { little, N(little) }, { mid, N(mid) }, { mid, N(mid) }, { big, N(big) } };
static const int first_core[5] = { 0, 2, 5, 7, 8 };

int
say(const char *fmt, ...)
{
	size_t n = strlen(said);
	va_list ap;
	va_start(ap, fmt);
	int len = vsnprintf(said + n, sizeof(said) - n, fmt, ap);
	va_end(ap);
	cut = cut || len >= 600 || n + (size_t)len >= sizeof(said);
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
int SecureDTLookupEntry(void *from, const char *path, DTEntry *node) { (void)from; *node = 1; return strcmp(path, "/arm-io") == 0; }
int SecureDTGetProperty(DTEntry node, const char *name, void const **v, unsigned *size)
{
	(void)node;
	*v = phone ? "frankel" : "qemu-lga";
	*size = (unsigned)strlen(*v) + 1;
	return strcmp(name, "device_type") == 0;
}
vm_offset_t ml_io_map(vm_offset_t pa, size_t size) { CHECK(phone, "nothing is mapped off the phone"); CHECK(pa == 0x200c0000 && size == 0x1000, "the page with the speed registers"); return 1; }

uint32_t
test_rd(uint32_t off)
{
	reads_of_regs++;
	if (off == 0x780) {
		return 3;
	}
	CHECK(off >= 0x790 && off < 0x7b0 && off % 8 == 0, "a speed register, by hand: 0x790 and eight bytes a domain");
	return reg[(off - 0x790) / 8 % 4];
}

void
test_wr(uint32_t off, uint32_t v)
{
	const uint32_t c = (off - 0x790) / 8;
	writes++;
	CHECK(off >= 0x790 && off < 0x7b0 && off % 8 == 0, "only a cluster's register is written");
	CHECK(v < chip[c % 4].n && v != 0, "only a usable level of the chip's own table");
	if ((int)c != stuck && v < chip[c % 4].n) {
		const uint32_t khz = chip[c % 4].p[v].mhz * 1000u;
		most_khz[c % 4] = khz > most_khz[c % 4] ? khz : most_khz[c % 4];
		reg[c % 4] = v < slowest_allowed[c % 4] ? slowest_allowed[c % 4] : v;
	}
}

uint32_t core_mhz(int cpu)
{
	measured++;
	CHECK(pressure == 0, "not one core is waited for while some rest");
	for (int c = 0; c < 4; c++) {
		if (cpu >= first_core[c] && cpu < first_core[c + 1]) {
			return reg[c] < chip[c].n ? chip[c].p[reg[c]].mhz : 0;
		}
	}
	CHECK(cpu == -1, "a core's number or none");
	return 0;
}

const char *
hakios_lga_cpm_speed_tables(struct cpm_speed_table *t, uint32_t n)
{
	static const char *names[] = { "cpu0", "cpu1g0", "cpu1g1", "cpu2" };
	CHECK(n == 5 && strcmp(t[4].name, "dsu") == 0, "the four clusters and the cache");
	if (!tables) {
		return "the CPM's mailbox failed earlier";
	}
	for (uint32_t i = 0; i < 4; i++) {
		CHECK(strcmp(t[i].name, names[i]) == 0, "the names, by hand from the device tree");
		t[i].found = true;
		t[i].steps = (uint8_t)chip[i].n;
		for (uint32_t k = 0; k < chip[i].n; k++) {
			t[i].step[k] = (struct cpm_speed_step){ chip[i].p[k].mhz, 750, k != 0 };
		}
	}
	return NULL;
}
uint32_t hakios_lga_cpm_caps(void) { return caps; }

bool ml_cpu_idle_time(int cpu, uint64_t *idle) { *idle = never_idle[cpu] ? 0 : idle_us[cpu]; return true; }
uint64_t mach_absolute_time(void) { return now_us; }
const ml_topology_info_t *ml_get_topology_info(void) { return &topology; }
thread_call_t thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *arg) { (void)arg; callback = f; return &callback; }
void thread_call_enter_delayed(thread_call_t call, uint64_t deadline) { CHECK(call == &callback, "its own call"); first_ms = deadline; }
void clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline) { *deadline = n * unit / NSEC_PER_MSEC; }
kern_return_t kernel_thread_start(void (*run)(void *, wait_result_t), void *arg, thread_t *t) { (void)run; (void)arg; (void)t; CHECK(false, "at a priority"); return 1; }

kern_return_t
kernel_thread_start_priority(void (*run)(void *, wait_result_t), void *arg, int priority, thread_t *t)
{
	*t = NULL;
	CHECK(priority == 92, "over every ordinary thread");
	if (setjmp(over) == 0) {
		run(arg, 0);
		ended = true;
	}
	return KERN_SUCCESS;
}

/* a millisecond of the phone */
static void
pass(void)
{
	double mw = 0;

	for (int c = 0; c < 4; c++) {
		const struct point *p = &chip[c].p[reg[c] < chip[c].n ? reg[c] : 0];

		for (int k = first_core[c]; k < first_core[c + 1]; k++) {
			mw += busy[k] * p->mw;
			done_ghz_s += busy[k] * p->mhz / 1e6;
			idle_us[k] += (uint64_t)((1 - busy[k]) * 1000);
		}
	}
	/* 18.2 W, all of it, heats by 32 C a second; 3.2 W is held at 69 C (omamobile's quarter of an hour at a limit near stock's) */
	temp += (mw / 1000 - (temp - 40) * 0.11) / 0.57 / 1000;
	peak = temp > peak ? temp : peak;
	now_us += 1000;
	if (thermal && !frozen && now_us >= next_read_us) {
		seen_mc = unread ? HAKIOS_THERMAL_NOT_READ_MC : pinned_mc >= 0 ? pinned_mc : (int)temp * 1000;
		thermal_reads++;
		next_read_us = now_us + (seen_mc >= 60000 ? 105000 : 255000);
	}
}

void
IOSleep(unsigned ms)
{
	CHECK(ms == 40, "a window");
	for (unsigned i = 0; i < ms; i++) {
		pass();
	}
	if (world != NULL) {
		world();
	}
	if (garbage >= 0) {
		reg[garbage] = 0x12345678;
	}
	if (now_us >= until_us) {
		longjmp(over, 1);
	}
}

bool
hakios_thermal_state(int *max_mc, int *p, int *reads)
{
	if (!thermal) {
		return false;
	}
	*max_mc = seen_mc;
	*p = pressure;
	*reads = thermal_reads;
	return true;
}

int hakios_battery_latest(struct hakios_battery_shown *to) { asked_gauge++; if (gauge) { *to = shown; } return gauge; }

static void
all_busy(double b)
{
	for (int i = 0; i < 8; i++) {
		busy[i] = b;
	}
}

static uint32_t mhz(int c) { return reg[c] < chip[c].n ? chip[c].p[reg[c]].mhz : 0; }
static bool has(const char *text) { return strstr(said, text) != NULL; }
static int count(const char *text) { int n = 0; for (const char *p = said; (p = strstr(p, text)) != NULL; p++) { n++; } return n; }

/* each in a process of its own: the driver keeps its state in statics */
static void
run_for(const char *args, double seconds)
{
	line = args;
	until_us = (uint64_t)(seconds * 1e6);
	for (int i = 0; i < 8; i++) {
		cpus[i] = (ml_topology_cpu_t){ (unsigned)i, (uint32_t)i << 8 };
	}
	test_starts();
	if (first_ms != 0) {
		CHECK(first_ms == 2000, "not before the mailbox and the cores are there");
		for (uint64_t i = 0; i < first_ms; i++) {
			pass();
		}
		callback(NULL, NULL);
	}
	CHECK(!cut, "no text cut short");
}

static void
scene(const char *name, void (*f)(void))
{
	int st = 0;
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		checks = failed = 0;
		reg[0] = reg[1] = reg[2] = reg[3] = 1;  /* the boot loader left them fast: the worst case */
		f();
		if (failed != 0) {
			printf("in %s:\n%.3000s\n", name, said);
		}
		fflush(stdout);
		_exit(failed != 0 ? 1 : checks == 0 ? 2 : 0);
	}
	waitpid(pid, &st, 0);
	checks++;
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
		failed++;
		printf("FAIL the scene \"%s\"\n", name);
	}
}

static void off(void) { run_for("lga_cpm=3", 5); CHECK(first_ms == 0 && said[0] == 0 && writes == 0 && reads_of_regs == 0, "without the argument nothing"); }
static void zero(void) { run_for("lga_cpm=3 lga_cpufreq=0", 5); CHECK(first_ms == 0 && said[0] == 0, "nor with 0"); }
static void no_step(void) { run_for("lga_cpm=3 lga_cpufreq=5", 5); CHECK(first_ms == 0 && has("no step"), "5 is no step"); }
static void no_cpm(void) { run_for("lga_cpm=2 lga_cpufreq=3", 5); CHECK(first_ms == 0 && has("lga_cpm=3"), "no mailbox, no tables"); }
static void qemu(void) { phone = false; run_for("lga_cpm=3 lga_cpufreq=4", 5); CHECK(first_ms == 0 && has("no Pixel 10") && reads_of_regs == 0, "not on a Pixel: not touched"); }

static void
looks(void)
{
	reg[1] = 7;
	run_for("lga_cpm=3 lga_cpufreq=1", 5);
	CHECK(writes == 0 && ended, "a look writes nothing and ends");
	CHECK(has("cpu0: cores 0 to 1, 14 usable speeds of 15, asked for level 1, 2246 MHz; a core runs at 2246 MHz; floor 422, safe 1190, limit 1190 MHz"), "the little ones");
	CHECK(has("cpu1g0: cores 2 to 4, 17 usable speeds of 18, asked for level 7, 1785 MHz"), "the mid ones");
	CHECK(has("cpu2: cores 7 to 7") && has("cpu2, MHz/mV from level 0: 3782(off)/750 3398/750"), "the big one, its table with the step that is off");
	CHECK(!has("(line") && has("dsu") == false, "no cache named by this CPM: not a word of it");
}

static void
no_tables(void)
{
	tables = false;
	run_for("lga_cpm=3 lga_cpufreq=4", 5);
	CHECK(writes == 0 && ended && has("the speed tables: the CPM's mailbox failed earlier") && has("no speed is set in this run"), "no tables: nothing written");
}

static void
odd_register(void)
{
	reg[2] = 0;                             /* the level that is fused off */
	run_for("lga_cpm=3 lga_cpufreq=4", 5);
	CHECK(writes == 0 && ended && has("cpu1g1: cores 5 to 6") && has("asked for 0x0, which is no usable level"), "a register with no usable level: not one is written");
}

static void
held_safe(void)
{
	thermal = false;
	all_busy(1);
	reg[3] = 16;                            /* the big core left slower than the safe speed */
	run_for("lga_cpm=3 lga_cpufreq=2", 20);
	CHECK(mhz(0) == 1190 && mhz(1) == 1075 && mhz(2) == 1075 && writes == 3, "each to the fastest under 1200 MHz, once");
	CHECK(mhz(3) == 614, "one that the boot loader left slower stays there");
	CHECK(temp < 60, "eight busy cores at the safe speed settle under 60 C in this model");
	CHECK(has("no temperature to go by"), "and it says it is blind");
}

static void cools_at_10s(void) { pinned_mc = now_us < 6000000 ? 40000 : now_us < 10000000 ? 90000 : 40000; if (now_us > 9000000 && now_us < 10000000) { CHECK(mhz(0) == 422 && mhz(3) == 614, "hot: the floor"); } }
static void
held_and_back(void)
{
	reg[3] = 15;                            /* 883 */
	world = cools_at_10s;
	run_for("lga_cpm=3 lga_cpufreq=2", 25);
	CHECK(mhz(0) == 1190 && mhz(1) == 1075 && mhz(3) == 883, "cool again: back to the safe speed, and no faster than it was found");
	CHECK(most_khz[0] <= 1200000 && most_khz[3] <= 883000, "never over either");
}

static void
blind(void)
{
	thermal = false;
	all_busy(1);
	run_for("lga_cpm=3 lga_cpufreq=4", 20);
	CHECK(most_khz[0] <= 1200000 && most_khz[1] <= 1200000 && most_khz[2] <= 1200000 && most_khz[3] <= 1200000, "no temperatures: never over the safe speed");
	CHECK(mhz(1) == 1075, "but at it");
}

static void
idles(void)
{
	all_busy(0.01);
	run_for("lga_cpm=3 lga_cpufreq=3", 6);
	CHECK(mhz(0) == 422 && mhz(1) == 499 && mhz(2) == 499 && mhz(3) == 614, "nothing to do: the lowest useful speed, never the ones under it");
}

static void
stock_limits(void)
{
	all_busy(1);
	pinned_mc = 45000;
	run_for("lga_cpm=3 lga_cpufreq=3", 10);
	CHECK(mhz(0) == 1632 && mhz(1) == 1785 && mhz(2) == 1785 && mhz(3) == 2073, "step 3 under full load, cool: the device tree's soft limits");
	CHECK(most_khz[0] == 1632000 && most_khz[1] == 1785000 && most_khz[3] == 2073000, "and never over them");
}

static void
most_limits(void)
{
	all_busy(1);
	pinned_mc = 45000;
	run_for("lga_cpm=3 lga_cpufreq=4", 75);
	CHECK(mhz(0) == 2246 && mhz(1) == 2860 && mhz(3) == 3398, "step 4: the highest usable speeds under Android's own limits");
	CHECK(has("the battery: good, but not for a minute yet (80%, 4100 mV, -500 mA, 25 C): the limits of step 3") &&
	    has("the battery: good (80%, 4100 mV, -500 mA, 25 C): the limits of step 4") && count("the battery:") == 2, "and it says when the battery is found good enough");
	CHECK(asked_gauge >= 70 && asked_gauge <= 76, "the gauge is asked once a second");
}

static bool at_step_3(void) { return mhz(0) == 1632 && mhz(1) == 1785 && mhz(2) == 1785 && mhz(3) == 2073; }
static bool at_step_4(void) { return mhz(0) == 2246 && mhz(1) == 2860 && mhz(2) == 2860 && mhz(3) == 3398; }
static bool never_over_step_3(void) { return most_khz[0] == 1632000 && most_khz[1] == 1785000 && most_khz[2] == 1785000 && most_khz[3] == 2073000; }
static void
no_gauge(void)
{
	gauge = false;
	all_busy(1);
	pinned_mc = 45000;
	run_for("lga_cpm=3 lga_cpufreq=4", 200);
	CHECK(at_step_3() && never_over_step_3(), "step 4 without a gauge: step 3's limits, for ever");
	CHECK(has("the battery: no gauge that answers: the limits of step 3") && count("the battery:") == 1, "said once");
}
static void
weak_battery(void)
{
	shown.percent = 49;
	all_busy(1);
	pinned_mc = 45000;
	run_for("lga_cpm=3 lga_cpufreq=4", 200);
	CHECK(at_step_3() && never_over_step_3() && has("the battery: too little charge (49%"), "nor with 49%");
}
static void
step_3_asks_nobody(void)
{
	all_busy(1);
	pinned_mc = 45000;
	run_for("lga_cpm=3 lga_cpufreq=3", 100);
	CHECK(asked_gauge == 0 && never_over_step_3() && !has("the battery:"), "step 3 does not ask the gauge, and a good battery lifts nothing");
}

/* good until 80 s, bad in one way for a second and a half, then good again */
static void (*goes_bad)(void);
static bool lost, back_early, back;
static void
bad_for_a_moment(void)
{
	const uint64_t ms = now_us / 1000;

	if (ms > 79000 && ms < 80000) {
		CHECK(at_step_4(), "at full speed before");
	}
	if (ms >= 80000 && ms < 81500) {
		goes_bad();
	} else {
		gauge = true;
		shown = (struct hakios_battery_shown){ .percent = 80, .mv = 4100, .ma = -500, .temperature_centi = 2500 };
	}
	lost = lost || (ms > 81100 && ms < 81500 && at_step_3());
	back_early = back_early || (ms > 82500 && ms < 140000 && !at_step_3());
	back = ms > 148000 && at_step_4();
}
static void
a_moment(void)
{
	world = bad_for_a_moment;
	all_busy(1);
	pinned_mc = 45000;
	run_for("lga_cpm=3 lga_cpufreq=4", 150);
	CHECK(lost, "slower within the second");
	CHECK(!back_early, "and for a minute no faster");
	CHECK(back, "then again");
}
static void is_low(void) { shown.percent = 39; }
static void sags(void) { shown.mv = 3500; }
static void is_cold(void) { shown.temperature_centi = 400; }
static void draws(void) { shown.ma = -5300; }
static void is_silent(void) { gauge = false; }
static void charge_falls(void) { goes_bad = is_low; a_moment(); }
static void voltage_sags(void) { goes_bad = sags; a_moment(); CHECK(has("the battery: its voltage is low (80%, 3500 mV"), "and says why"); }
static void gets_cold(void) { goes_bad = is_cold; a_moment(); }
static void much_drawn(void) { goes_bad = draws; a_moment(); }
static void gauge_stops(void) { goes_bad = is_silent; a_moment(); }

static void
own_limit(void)
{
	all_busy(1);
	pinned_mc = 45000;
	run_for("lga_cpm=3 lga_cpufreq=4 lga_cpufreq_max=1500", 75);
	CHECK(most_khz[0] == 1459000 && most_khz[1] == 1382000 && most_khz[3] == 1420000, "lga_cpufreq_max=1500");
}
static void own_limit_low(void) { all_busy(1); pinned_mc = 45000; run_for("lga_cpm=3 lga_cpufreq=4 lga_cpufreq_max=1", 15); CHECK(mhz(0) == 422 && mhz(3) == 614, "a limit under the floor is the floor"); }
static void own_limit_high(void) { all_busy(1); pinned_mc = 45000; run_for("lga_cpm=3 lga_cpufreq=3 lga_cpufreq_max=9000000", 15); CHECK(most_khz[0] == 1632000 && most_khz[3] == 2073000, "a higher one lifts nothing"); }

static double worst;
static void watch_hot(void) { worst = temp > worst ? temp : worst; if (now_us < 70000000) { done_ghz_s = 0; } else { all_busy(1); } }     /* after the battery's minute */
static void
full_load(void)
{
	world = watch_hot;
	all_busy(0.05);
	run_for("lga_cpm=3 lga_cpufreq=4", 185);
	const double ghz = done_ghz_s / 115 / 8;
	CHECK(worst < 85, "eight cores at full load for two minutes, all limits lifted: under the thermal driver's first level");
	CHECK(worst > 60, "(the model does heat)");
	CHECK(ghz > 1.2, "and faster than the safe speed all the while");
	printf("lga_cpufreq_driver_test: in the model eight busy cores with every limit lifted reach %.1f C and hold %.2f GHz each\n", worst, ghz);
}
static void
model(void)
{
	all_busy(1);
	run_for("lga_cpm=3 lga_cpufreq=1", 5);
	CHECK(peak > 85, "the model without the driver: over 85 C before the look is over");
}

static void freezes(void) { if (now_us > 8000000) { frozen = true; } }
static void
sensor_stops(void)
{
	world = freezes;
	all_busy(1);
	run_for("lga_cpm=3 lga_cpufreq=4", 60);
	CHECK(mhz(0) <= 1200 && mhz(1) <= 1200 && mhz(3) <= 1200, "the readings stop: the safe speed at most");
	CHECK(temp < 85, "and it stays cool enough");
}
static void unreads(void) { if (now_us > 8000000) { unread = true; } }
static void sensor_lost(void) { world = unreads; all_busy(1); pinned_mc = 40000; run_for("lga_cpm=3 lga_cpufreq=4", 12); CHECK(mhz(0) == 1190 && mhz(3) == 1152, "no zone answers: the safe speed"); }
static void presses(void) { pressure = now_us > 8000000 ? 2 : 0; }
static void
pressed(void)
{
	world = presses;
	all_busy(1);
	pinned_mc = 40000;
	run_for("lga_cpm=3 lga_cpufreq=4 lga_cpufreq_log=1", 12);
	CHECK(mhz(0) == 422 && mhz(1) == 499 && mhz(3) == 614, "pressure 2: the floor");
	CHECK(count("runs at ") > 4 && has("hot, 40 C"), "and the lines go on without asking a core that rests");
}

static void one_core(void) { all_busy(0.02); busy[7] = now_us > 5000000 && now_us < 9000000 ? 1 : 0.02; }
static uint32_t big_at_7s, little_at_7s;
static void burst(void) { one_core(); if (now_us > 7000000 && now_us < 7050000) { big_at_7s = mhz(3); little_at_7s = mhz(0); } }
static void
follows(void)
{
	world = burst;
	run_for("lga_cpm=3 lga_cpufreq=3", 12);
	CHECK(big_at_7s == 2073 && little_at_7s == 422, "one busy core: its cluster alone speeds up");
	CHECK(mhz(3) == 614, "and slows down when it is done");
	CHECK(writes < 60, "not a write in every window");
}

static void first_of_two(void) { all_busy(0.02); busy[5] = 1; pinned_mc = 40000; run_for("lga_cpm=3 lga_cpufreq=3", 6); CHECK(mhz(2) == 1785 && mhz(1) == 499, "the busiest core of a cluster counts, not the last"); }

static void parked_core(void) { idle_us[6] = 5; }
static void
asleep(void)
{
	never_idle[6] = true;                   /* a core that never started: it reads as one that is never idle */
	world = parked_core;
	all_busy(0.02);
	run_for("lga_cpm=3 lga_cpufreq=3", 6);
	CHECK(mhz(2) == 499, "a core the scheduler does not have is no busy one");
}

static uint32_t writes_at_9s;
static void caps_it(void) { writes_at_9s = now_us < 9000000 ? writes : writes_at_9s; if (now_us > 8000000 && now_us < 12000000) { slowest_allowed[1] = 10; reg[1] = reg[1] < 10 ? 10 : reg[1]; caps++; } else { slowest_allowed[1] = 0; } }
static void
lowered_by_cpm(void)
{
	world = caps_it;
	all_busy(1);
	pinned_mc = 40000;
	run_for("lga_cpm=3 lga_cpufreq=4", 11);
	CHECK(mhz(1) == 1382 && reg[1] == 10, "a level the CPM lowered stands");
	CHECK(writes == writes_at_9s, "and is not written over, window after window");
}
static void lowered_and_back(void) { world = caps_it; all_busy(1); pinned_mc = 40000; run_for("lga_cpm=3 lga_cpufreq=3", 25); CHECK(mhz(1) == 1785, "and rises again when the CPM lets it"); }

static void
stuck_register(void)
{
	stuck = 1;
	all_busy(0.02);
	pinned_mc = 40000;
	run_for("lga_cpm=3 lga_cpufreq=4", 10);
	CHECK(ended && has("cpu1g0: its register does not hold what is written: 0x1"), "a register that ignores what is written: said, and the end of it");
	CHECK(writes < 60, "no write for ever");
}
static void breaks(void) { if (now_us > 8000000) { garbage = 0; } }
static void
broken_register(void)
{
	world = breaks;
	all_busy(1);
	pinned_mc = 40000;
	run_for("lga_cpm=3 lga_cpufreq=4", 20);
	CHECK(ended && has("cpu0: its register does not hold what is written: 0x12345678"), "a register that turns to garbage");
	CHECK(mhz(1) == 1075 && mhz(2) == 1075 && mhz(3) == 1152, "the others are left at the safe speed, not at full");
}

static void
lines(void)
{
	all_busy(1);
	pinned_mc = 45000;
	run_for("lga_cpm=3 lga_cpufreq=3 lga_cpufreq_log=2", 13);
	CHECK(has("lga_cpufreq: cool, 45 C; cpu0 1632 of 1632 MHz, load 100%, runs at 1632; cpu1g0 1785 of 1785 MHz") && count("runs at ") >= 16, "a line every two seconds");
}
static void quiet(void) { all_busy(1); run_for("lga_cpm=3 lga_cpufreq=4", 60); CHECK(count("changes, lowered") <= 58 && measured == 4, "without it at most one a second, and no core is measured after the look"); }

int
main(void)
{
	scene("off", off);
	scene("zero", zero);
	scene("no such step", no_step);
	scene("no CPM", no_cpm);
	scene("QEMU", qemu);
	scene("a look", looks);
	scene("no tables", no_tables);
	scene("a register with no usable level", odd_register);
	scene("the safe speed", held_safe);
	scene("the safe speed, hot, and back", held_and_back);
	scene("no temperatures", blind);
	scene("idle", idles);
	scene("step 3's limits", stock_limits);
	scene("step 4's limits", most_limits);
	scene("step 4 without a gauge", no_gauge);
	scene("step 4 with a weak battery", weak_battery);
	scene("step 3 and the gauge", step_3_asks_nobody);
	scene("the charge falls", charge_falls);
	scene("the voltage sags", voltage_sags);
	scene("the battery gets cold", gets_cold);
	scene("too much is drawn", much_drawn);
	scene("the gauge stops", gauge_stops);
	scene("a limit of one's own", own_limit);
	scene("... too low", own_limit_low);
	scene("... too high", own_limit_high);
	scene("the model alone", model);
	scene("full load", full_load);
	scene("the readings stop", sensor_stops);
	scene("no zone answers", sensor_lost);
	scene("thermal pressure", pressed);
	scene("one busy core", follows);
	scene("the first core of two", first_of_two);
	scene("a core that never started", asleep);
	scene("lowered by the CPM", lowered_by_cpm);
	scene("... and let go", lowered_and_back);
	scene("a register that ignores writes", stuck_register);
	scene("a register that breaks", broken_register);
	scene("the log", lines);
	scene("the log without being asked", quiet);
	printf("lga_cpufreq_driver_test: %d scenes, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
