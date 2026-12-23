/* SPDX-License-Identifier: MIT-0 */
/*
 * The line a second of lga_thermal_watch=1 (hakios.lga_thermal_watch.h):
 *
 *   lga_thermal: watch 12: BIG=61 BIG_MID=58 ... AOC=44 skin=36; idle 0:97 1:99 ... 6:12 7:-; level 0
 *
 * A zone's number, and the surface's, is its highest reading since the line before, "?" when it had none; a core's is the chip's
 * number and the per cent of that time it was idle, "-" for a core that is not running. Idle here is the scheduler's: its idle thread was on the
 * core. If the core wakes from WFI at once, over and over, that still counts as idle, and only the temperature shows it.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/processor.h>
#include <mach/processor_info.h>
#include <machine/machine_routines.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_thermal_cores.h"
#include "hakios.lga_thermal_watch.h"

#define CORES                   8

extern processor_t cpu_to_processor(int cpu);   /* kern/processor.h has it from xnu-12377 on; the iOS 16.5 base in no header */

/* a core's idle ticks since the start; false for one that is not running */
static bool
idle_ticks(uint32_t cpu, uint32_t *ticks)
{
	const processor_t processor = cpu_to_processor((int)cpu);
	processor_basic_info_data_t basic = { 0 };
	processor_cpu_load_info_data_t load = { { 0 } };
	mach_msg_type_number_t basics = PROCESSOR_BASIC_INFO_COUNT, loads = PROCESSOR_CPU_LOAD_INFO_COUNT;
	host_t host;

	if (processor == NULL ||
	    processor_info(processor, PROCESSOR_BASIC_INFO, &host, (processor_info_t)&basic, &basics) != KERN_SUCCESS || !basic.running ||
	    processor_info(processor, PROCESSOR_CPU_LOAD_INFO, &host, (processor_info_t)&load, &loads) != KERN_SUCCESS) {
		return false;
	}
	*ticks = load.cpu_ticks[CPU_STATE_IDLE];
	return true;
}

void
lga_thermal_watch(const struct lga_thermal *t, bool line)
{
	static int32_t peak[LGA_THERMAL_SENSORS];
	static bool seen[LGA_THERMAL_SENSORS], ran[CORES];
	static uint32_t before[CORES], lines;
	static uint64_t last_ns;
	const ml_topology_info_t *topology = ml_get_topology_info();
	char text[320], item[32];
	uint64_t now, ns;

	for (uint32_t i = 0; i < LGA_THERMAL_SENSORS; i++) {
		const struct thermal_reading *r = &t->s[i].reading;

		if (r->seen && r->missed == 0 && (!seen[i] || r->last_mc > peak[i])) {
			peak[i] = r->last_mc;
			seen[i] = true;
		}
	}
	if (!line) {
		return;
	}
	text[0] = 0;
	for (uint32_t i = 0; i < LGA_THERMAL_SENSORS; i++) {
		if (i >= CPM_THERMAL_ZONES && i != LGA_THERMAL_SKIN) {  /* the other slow ones are in the line a minute */
			continue;
		}
		if (seen[i]) {
			snprintf(item, sizeof(item), " %s=%d", lga_thermal_sensor(i).name, (int)(peak[i] / 1000));
		} else {
			snprintf(item, sizeof(item), " %s=?", lga_thermal_sensor(i).name);
		}
		strlcat(text, item, sizeof(text));
		seen[i] = false;
	}
	strlcat(text, "; idle", sizeof(text));
	clock_get_uptime(&now);
	absolutetime_to_nanoseconds(now, &ns);
	for (uint32_t i = 0; topology != NULL && i < topology->num_cpus && i < CORES; i++) {
		uint32_t ticks = 0;
		const bool runs = idle_ticks(topology->cpus[i].cpu_id, &ticks);
		const unsigned core = lga_thermal_core_of(topology->cpus[i].phys_id);

		if (runs && ran[i]) {
			snprintf(item, sizeof(item), " %u:%u", core, lga_watch_idle_percent(before[i], ticks, (ns - last_ns) / NSEC_PER_MSEC));
		} else {
			snprintf(item, sizeof(item), " %u:-", core);
		}
		strlcat(text, item, sizeof(text));
		before[i] = ticks;
		ran[i] = runs;
	}
	last_ns = ns;
	say("lga_thermal: watch %u:%s; level %u\n", lines++, text, t->ladder.level);
}
