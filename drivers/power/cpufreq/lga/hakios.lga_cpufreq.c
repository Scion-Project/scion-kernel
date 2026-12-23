/* SPDX-License-Identifier: MIT-0 */
/*
 * The speed of the Pixel 10's CPU (Tensor G5). Each of its four clock domains has one register that takes a level, a step's
 * place in the table that belongs to the chip; the hardware and its firmware then change the voltage and the clock. No voltage is
 * ever set or asked for by this kernel, and no level outside the chip's own table is ever written.
 *
 * What is what is hakios.lga_speed_table.h, how fast it may go at a temperature hakios.lga_speed_ceiling.h, how fast it has to go
 * for the load ../hakios.scion_gov.c, the Galaxy S9's law (scion_rate(): the busiest core 60% busy, up at once, down after
 * 300 ms). docs/pixel10-cpu-speed.md has the first run on a phone step by step.
 *
 *   lga_cpufreq=1   a look, reading only: the clusters, their tables, the level each was last asked for, the speed a core of each
 *                   really runs at, and the limits this driver would keep
 *   lga_cpufreq=2   ... and from then on no cluster faster than the safe speed, less when it is hot, and none faster than the
 *                   boot loader left it
 *   lga_cpufreq=3   ... and the speed follows the load, from the lowest useful speed up to the stock device tree's soft limits
 *   lga_cpufreq=4   ... up to the highest speed Android allows in normal use, while the battery can carry it
 *                   (hakios.lga_speed_battery.h: needs the gauge, lga_spmi=2 max77779=2); until then as 3
 *   lga_cpufreq=0   (or nothing) not started: the clusters stay as the boot loader left them
 *   lga_cpufreq_max=N   no cluster over N MHz; it can only lower a limit
 *   lga_cpufreq_log=N   a line every N seconds: each cluster's speed, its ceiling, its load and what a core really runs at
 *
 * It needs lga_cpm=3, whose mailbox the tables come from. Over the safe speed it also needs the temperatures (lga_thermal=2 or
 * more): without a new one twice a second the safe speed is the most. Resting cores and shutting down are the thermal driver's.
 *
 * Sources for the registers, read for the facts, no code taken: Google's GPL-2.0 kernel modules for the Pixel 10
 * (google_cpufreq.c), the stock device tree (0x200c0790, eight bytes a domain; the shared cache's beside it) and omamobile's
 * google-lga-cpufreq.c, which drives them on a phone. The cache's own speed is only read here.
 *
 * Run on a made-up phone by tools/lga-cpufreq-test.sh, and with the whole kernel in QEMU, which has none of this and where nothing
 * is touched. Not run on a phone.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#if __has_include(<sys/hakios.battery_shown.h>)        /* the ios-27 tree's: the gauge's last report */
#include <sys/hakios.battery_shown.h>
#define HAVE_GAUGE 1
#endif
#include "hakios.lga_board.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_speed_battery.h"
#include "hakios.lga_speed_ceiling.h"
#include "hakios.lga_speed_table.h"
#include "hakios.lga_thermal_cores.h"  /* lga_thermal_core_of() */
#include "hakios.scion_gov.h"
#include "hakios.thermal_provider.h"

/* xnu-12377 has these in headers a driver sees; the iOS 16.5 base in none of them */
extern bool ml_cpu_idle_time(int cpu_id, uint64_t *idle);
extern processor_t cpu_to_processor(int cpu);
extern processor_t thread_bind(processor_t processor);
extern wait_result_t thread_block(thread_continue_t continuation);
extern kern_return_t kernel_thread_start_priority(thread_continue_t continuation, void *parameter, integer_t priority,
    thread_t *new_thread);
#include "hakios.core_mhz.h"          /* after the declarations it uses */

#define SPEED_PA                0x200c0000ULL
#define SPEED_SIZE              0x1000
#define SPEED_CACHE             0x780
#define SPEED_DOMAIN(d)         (0x790 + 8 * (d))
#define FIRST_MS                2000            /* the CPM's mailbox and the other cores have started by then */
#define WINDOW_MS               40
#define PRIORITY                92              /* over every ordinary thread: a full load must not keep it from slowing down */
#define KEPT_NOT                8               /* writes in a row that the register did not keep */
#define SAY_AT_MOST_MS          1000
#define BATTERY_MS              1000            /* the gauge itself is read every five seconds */
#define STEP_MOST               4
#define CORES                   8

static struct {
	struct cpm_speed_table table;
	struct lga_speeds speeds;
	struct scion_rate rate;
	uint32_t limit, load;                   /* kHz; per cent */
	uint32_t place, found;                  /* of the speed asked for; of the one the boot loader left */
	uint32_t kept_not;
} cluster[LGA_SPEED_CLUSTERS];
static struct cpm_speed_table cache = { .name = "dsu" };
static struct lga_speed_ceiling ceiling;
static struct lga_speed_battery battery;
static uint64_t idle_before[CORES], looked_at;
static vm_offset_t regs;
static uint32_t step, most_mhz, log_s, writes, lowered;

static uint32_t
rd(uint32_t off)
{
	return *(volatile uint32_t *)(regs + off);
}

/* a level of the table, and nothing else, goes into a register here and only here */
static bool
ask(uint32_t c, uint32_t place)
{
	const uint32_t level = cluster[c].speeds.level[place];

	*(volatile uint32_t *)(regs + SPEED_DOMAIN(c)) = level;
	writes++;
	cluster[c].place = place;
	/* a slower level found there is somebody lowering it (govern()); a faster one is a write that did nothing */
	cluster[c].kept_not = rd(SPEED_DOMAIN(c)) >= level ? 0 : cluster[c].kept_not + 1;
	return cluster[c].kept_not < KEPT_NOT;
}

/* the kernel's number of a core of the cluster that the scheduler has: one that has been idle; -1: none */
static int
a_cpu_of(uint32_t c)
{
	const ml_topology_info_t *topology = ml_get_topology_info();

	for (uint32_t i = 0; topology != NULL && i < topology->num_cpus; i++) {
		uint64_t idle = 0;

		if (lga_speed_cluster_of(lga_thermal_core_of(topology->cpus[i].phys_id)) == c &&
		    ml_cpu_idle_time((int)topology->cpus[i].cpu_id, &idle) && idle != 0) {
			return (int)topology->cpus[i].cpu_id;
		}
	}
	return -1;
}

/* each cluster's busiest core since the last time, in per cent; a core that never was idle is not the scheduler's yet */
static void
measure(void)
{
	const ml_topology_info_t *topology = ml_get_topology_info();
	const uint64_t now = mach_absolute_time(), span = now - looked_at;

	for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
		cluster[c].load = 0;
	}
	for (uint32_t i = 0; topology != NULL && i < topology->num_cpus && i < CORES; i++) {
		const uint32_t c = lga_speed_cluster_of(lga_thermal_core_of(topology->cpus[i].phys_id));
		uint64_t idle = 0, rested;

		if (c == LGA_SPEED_CLUSTERS || !ml_cpu_idle_time((int)topology->cpus[i].cpu_id, &idle)) {
			continue;
		}
		rested = idle - idle_before[i];
		if (looked_at != 0 && span != 0 && idle_before[i] != 0) {
			const uint32_t busy = rested < span ? (uint32_t)((span - rested) * 100 / span) : 0;

			cluster[c].load = busy > cluster[c].load ? busy : cluster[c].load;
		}
		idle_before[i] = idle;
	}
	looked_at = now;
}

/* what the register holds, in words for the log */
static void
held(uint32_t c, char *to, size_t size)
{
	const uint32_t reg = rd(SPEED_DOMAIN(c)), place = lga_speeds_place(&cluster[c].speeds, reg);

	if (place < cluster[c].speeds.n) {
		snprintf(to, size, "level %u, %u MHz", reg, cluster[c].speeds.khz[place] / 1000);
	} else {
		snprintf(to, size, "0x%x, which is no usable level", reg);
	}
}

static void
say_table(const struct cpm_speed_table *t)
{
	char text[480], item[24];

	text[0] = 0;
	for (uint32_t i = 0; i < t->steps; i++) {
		snprintf(item, sizeof(item), "%s%u%s/%u", i != 0 ? " " : "", t->step[i].mhz, t->step[i].usable ? "" : "(off)", t->step[i].mv);
		strlcat(text, item, sizeof(text));
	}
	say("lga_cpufreq: %s, MHz/mV from level 0: %s\n", t->name, text);
}

/* the most a cluster may do in this step with this battery, whatever the temperature */
static uint32_t
limit_of(const struct lga_speed_cluster *cl)
{
	uint32_t limit = step >= 4 && battery.why == LGA_SPEED_ENOUGH ? cl->most_khz : step >= 3 ? cl->normal_khz : cl->safe_khz;

	limit = most_mhz != 0 && most_mhz * 1000 < limit ? most_mhz * 1000 : limit;
	return limit > cl->floor_khz ? limit : cl->floor_khz;
}

/* the clusters, their tables, what they are asked for and what they run at. False: not one register may be written */
static bool
look(void)
{
	struct cpm_speed_table t[LGA_SPEED_CLUSTERS + 1];
	const char *why;
	char now[48];
	bool good = true;

	for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
		strlcpy(t[c].name, lga_speed_cluster[c].name, sizeof(t[c].name));
	}
	t[LGA_SPEED_CLUSTERS] = cache;
	why = hakios_lga_cpm_speed_tables(t, LGA_SPEED_CLUSTERS + 1);
	if (why != NULL) {
		say("lga_cpufreq: the speed tables: %s\n", why);
		return false;
	}
	for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
		const struct lga_speed_cluster *cl = &lga_speed_cluster[c];
		const struct lga_speeds *s = &cluster[c].speeds;

		cluster[c].table = t[c];
		why = lga_speeds_from(&cluster[c].table, &cluster[c].speeds);
		if (why != NULL) {
			say("lga_cpufreq: %s: %s: no speed is set\n", cl->name, why);
			good = false;
			continue;
		}
		say_table(&cluster[c].table);
		cluster[c].limit = limit_of(cl);
		held(c, now, sizeof(now));
		say("lga_cpufreq: %s: cores %u to %u, %u usable speeds of %u, asked for %s; a core runs at %u MHz; floor %u, safe %u, limit %u MHz\n",
		    cl->name, cl->first, cl->first + cl->cores - 1, s->n, cluster[c].table.steps, now, core_mhz(a_cpu_of(c)),
		    s->khz[lga_speeds_at_most(s, cl->floor_khz)] / 1000, s->khz[lga_speeds_at_most(s, cl->safe_khz)] / 1000,
		    s->khz[lga_speeds_at_most(s, cluster[c].limit)] / 1000);
		cluster[c].place = cluster[c].found = lga_speeds_place(s, rd(SPEED_DOMAIN(c)));
		good = good && cluster[c].found != s->n;
	}
	cache = t[LGA_SPEED_CLUSTERS];
	if (cache.found) {
		say_table(&cache);
		say("lga_cpufreq: the shared cache is asked for level %u; it is only read here\n", rd(SPEED_CACHE));
	}
	return good;
}

static const char *
why_text(enum lga_speed_why why)
{
	switch (why) {
	case LGA_SPEED_BLIND:   return "no temperature to go by";
	case LGA_SPEED_COOL:    return "cool";
	case LGA_SPEED_WARM:    return "warm";
	case LGA_SPEED_PRESSED: return "thermal pressure";
	case LGA_SPEED_HOT:     return "hot";
	}
	return "?";
}

static const char *
battery_text(enum lga_speed_battery_why why)
{
	switch (why) {
	case LGA_SPEED_NO_GAUGE: return "no gauge that answers";
	case LGA_SPEED_LOW:      return "too little charge";
	case LGA_SPEED_SAGS:     return "its voltage is low";
	case LGA_SPEED_COLD:     return "cold";
	case LGA_SPEED_DRAWN:    return "too much drawn";
	case LGA_SPEED_NOT_YET:  return "good, but not for a minute yet";
	case LGA_SPEED_ENOUGH:   return "good";
	}
	return "?";
}

/* step 4, once a second: may it go over step 3's limits, or no longer */
static void
look_at_battery(bool first)
{
	const enum lga_speed_battery_why was = battery.why;
	struct lga_speed_charge is = { .known = false };
#ifdef HAVE_GAUGE
	struct hakios_battery_shown shown;

	if (hakios_battery_latest(&shown)) {
		is = (struct lga_speed_charge){ true, shown.percent, shown.mv, shown.ma, shown.temperature_centi };
	}
#endif
	lga_speed_battery_look(&battery, &is, BATTERY_MS);
	for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
		cluster[c].limit = limit_of(&lga_speed_cluster[c]);
	}
	if (first || battery.why != was) {
		char numbers[64] = "";

		if (is.known) {
			snprintf(numbers, sizeof(numbers), " (%u%%, %u mV, %d mA, %d C)", is.percent, is.mv, is.ma, is.centi / 100);
		}
		say("lga_cpufreq: the battery: %s%s: the limits of step %u\n", battery_text(battery.why), numbers,
		    battery.why == LGA_SPEED_ENOUGH ? 4 : 3);
	}
}

static void
say_now(const struct lga_speed_heat *h, bool measured)
{
	char text[320], item[80];

	text[0] = 0;
	for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
		const struct lga_speeds *s = &cluster[c].speeds;

		snprintf(item, sizeof(item), "; %s %u of %u MHz, load %u%%", lga_speed_cluster[c].name, s->khz[cluster[c].place] / 1000,
		    s->khz[ceiling.place[c]] / 1000, cluster[c].load);
		strlcat(text, item, sizeof(text));
		if (measured) {
			snprintf(item, sizeof(item), ", runs at %u", core_mhz(a_cpu_of(c)));
			strlcat(text, item, sizeof(text));
		}
	}
	say("lga_cpufreq: %s, %d C%s; %u changes, lowered by others %u times\n", why_text(ceiling.why), (int)(h->max_mc / 1000), text, writes, lowered);
}

/* one cluster in one window; false: its register does not keep what is written */
static bool
govern(uint32_t c, const struct lga_speed_heat *h)
{
	const struct lga_speeds *s = &cluster[c].speeds;
	const uint32_t is = lga_speeds_place(s, rd(SPEED_DOMAIN(c)));
	uint32_t top, want;

	if (is == s->n) {
		return false;                   /* somebody else's word in it: nothing to go on from */
	}
	if (is > cluster[c].place) {
		lga_speed_ceiling_lowered(&ceiling, c, is);
		lowered++;
	}
	cluster[c].place = is;
	top = lga_speed_ceiling_of(&ceiling, c, s, cluster[c].limit, h->max_mc);
	if (step < 3) {
		want = cluster[c].found > top ? cluster[c].found : top;
	} else {
		const uint32_t floor = lga_speeds_at_least(s, lga_speed_cluster[c].floor_khz);

		want = lga_speeds_at_most(s, scion_rate(&cluster[c].rate, s->khz, s->n, s->khz[is], cluster[c].load, s->khz[floor],
		    s->khz[top], WINDOW_MS));
	}
	return want == is || ask(c, want);
}

/* the end of it: whoever still can is left at the safe speed at most, since nobody looks at the temperature from here on */
static void
leave(void)
{
	for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
		const struct lga_speeds *s = &cluster[c].speeds;
		const uint32_t safe = lga_speeds_at_most(s, lga_speed_cluster[c].safe_khz);

		if (lga_speeds_place(s, rd(SPEED_DOMAIN(c))) < safe) {
			(void)ask(c, safe);
		}
	}
	step = 1;
}

static void
run(void *arg __unused, wait_result_t wait __unused)
{
	enum lga_speed_why said = LGA_SPEED_COOL;
	uint32_t quiet_ms = SAY_AT_MOST_MS, line_ms = 0, battery_ms = 0;

	if (!look() && step >= 2) {
		say("lga_cpufreq: not everything is as expected: no speed is set in this run\n");
		step = 1;
	}
	if (step >= 2) {
		for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
			lga_speed_ceiling_begin(&ceiling, c, &cluster[c].speeds, cluster[c].limit);
		}
	}
	if (step >= 4) {
		look_at_battery(true);
	}
	while (step >= 2) {
		struct lga_speed_heat heat = { .caps = hakios_lga_cpm_caps() };

		heat.known = hakios_thermal_state(&heat.max_mc, &heat.pressure, &heat.reads);
		lga_speed_ceiling_look(&ceiling, &heat, WINDOW_MS);
		measure();
		battery_ms += WINDOW_MS;
		if (step >= 4 && battery_ms >= BATTERY_MS) {
			battery_ms = 0;
			look_at_battery(false);
		}
		for (uint32_t c = 0; c < LGA_SPEED_CLUSTERS; c++) {
			if (!govern(c, &heat)) {
				say("lga_cpufreq: %s: its register does not hold what is written: 0x%x. No speed is set any more, the others stay at the safe one\n",
				    lga_speed_cluster[c].name, rd(SPEED_DOMAIN(c)));
				leave();
				break;
			}
		}
		quiet_ms += WINDOW_MS;
		line_ms += WINDOW_MS;
		if (ceiling.why != said && quiet_ms >= SAY_AT_MOST_MS) {
			said = ceiling.why;
			quiet_ms = 0;
			say_now(&heat, false);
		}
		if (log_s != 0 && line_ms >= log_s * 1000) {
			line_ms = 0;
			say_now(&heat, heat.pressure == 0);     /* not when cores rest: this thread would wait for one */
		}
		IOSleep(WINDOW_MS);
	}
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	thread_t thread;

	if (kernel_thread_start_priority(run, NULL, PRIORITY, &thread) != KERN_SUCCESS) {
		say("lga_cpufreq: no thread to run in: nothing started\n");
		return;
	}
	thread_deallocate(thread);
}

__startup_func
static void
lga_cpufreq_init(void)
{
	thread_call_t call;
	uint64_t deadline;
	uint32_t cpm = 0;

	if (!PE_parse_boot_argn("lga_cpufreq", &step, sizeof(step)) || step == 0) {
		return;
	}
	if (step > STEP_MOST) {
		say("lga_cpufreq: %u is no step (0 to %u): not started\n", step, STEP_MOST);
		return;
	}
	if (!lga_board_is_phone()) {
		say("lga_cpufreq: this is no Pixel 10: nothing is read or written\n");
		return;
	}
	if (!PE_parse_boot_argn("lga_cpm", &cpm, sizeof(cpm)) || cpm < 3) {
		say("lga_cpufreq: the speed tables are the CPM's, and lga_cpm=3 is not on the command line: not started\n");
		return;
	}
	(void)PE_parse_boot_argn("lga_cpufreq_max", &most_mhz, sizeof(most_mhz));
	(void)PE_parse_boot_argn("lga_cpufreq_log", &log_s, sizeof(log_s));
	regs = ml_io_map((vm_offset_t)SPEED_PA, SPEED_SIZE);
	call = thread_call_allocate(start, NULL);
	if (regs == 0 || call == NULL) {
		say("lga_cpufreq: no mapping of the speed registers, or no call to start from: not started\n");
		return;
	}
	clock_interval_to_deadline(FIRST_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_cpufreq_init);
