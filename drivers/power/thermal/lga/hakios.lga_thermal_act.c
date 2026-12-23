/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's temperature driver does when it is hot: cores left idle, and the phone shut down
 * (hakios.lga_thermal_act.h). No register is written here: the first is a word with the scheduler, the second the system's
 * own way down, which ends in the firmware's power-off (drivers/soc/lga/restart, unless lga_restart=0).
 *
 * The shutdown runs in a thread of its own, as the Galaxy S9's does in the ios-27 tree: it waits for every process and the
 * file systems, and the thread that reads the temperatures must not wait with it. That one calls again once a second; when the
 * phone is still on after a minute, it is switched off without waiting any longer, since files matter less than a phone that
 * stays over its limit.
 */
#include <stdbool.h>
#include <stdint.h>
#include <IOKit/IOPlatformExpert.h>
#include <kern/processor.h>            /* sched_perfcontrol_update_recommended_cores() */
#include <kern/thread.h>
#include <machine/machine_routines.h>
#include <sys/reboot.h>
#include <sys/systm.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_thermal_act.h"
#include "hakios.lga_thermal_cores.h"

#define CORES                   8
#define HARD_AFTER              60              /* calls, one a second */

void
lga_thermal_rest_cores(uint32_t level)
{
	static uint32_t given = UINT32_MAX;     /* the scheduler's own state until it is told otherwise: every core */
	const ml_topology_info_t *topology = ml_get_topology_info();
	struct lga_thermal_core core[CORES];
	uint32_t n = 0, mask;

	if (topology == NULL || topology->boot_cpu == NULL) {
		return;
	}
	for (uint32_t i = 0; i < topology->num_cpus && n < CORES; i++) {
		core[n++] = (struct lga_thermal_core){ (uint8_t)topology->cpus[i].cpu_id, lga_thermal_core_of(topology->cpus[i].phys_id) };
	}
	mask = lga_thermal_cores(level, core, n, (uint8_t)topology->boot_cpu->cpu_id);
	if (mask != given) {
		sched_perfcontrol_update_recommended_cores(mask);
		given = mask;
		for (uint32_t i = 0; i < n; i++) {
			if ((mask & 1u << core[i].cpu) == 0) {
				say("lga_thermal: core %u (cpu %u) left idle\n", core[i].core, core[i].cpu);
			}
		}
		if (mask == UINT32_MAX) {
			say("lga_thermal: every core in use again\n");
		}
	}
}

static void
shut_down(void *arg __unused, wait_result_t wait __unused)
{
	(void)reboot_kernel(RB_HALT, NULL);
	say("lga_thermal: the system did not shut down\n");
	thread_terminate(current_thread());
}

void
lga_thermal_shut_down(void)
{
	static uint32_t calls;
	thread_t thread;

	if (PE_halt_restart == NULL) {
		if (calls++ == 0) {
			say("lga_thermal: no way to switch the phone off (lga_restart=0): only the chip's own limit is left\n");
		}
		return;
	}
	if (calls == 0 && kernel_thread_start(shut_down, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	if (++calls > HARD_AFTER) {
		say("lga_thermal: still on after %u s: switched off\n", HARD_AFTER);
		lga_thermal_cut_off();
	}
}

void
lga_thermal_cut_off(void)
{
	if (PE_halt_restart != NULL) {
		(void)PE_halt_restart(kPEHaltCPU);      /* PSCI's power-off: it does not come back when the firmware takes it */
		(void)PE_halt_restart(kPERestartCPU);   /* the boot loader at least lowers the load */
	}
}
