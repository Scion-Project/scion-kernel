/* SPDX-License-Identifier: MIT-0 */
/*
 * The rate a core really runs at, in MHz, whatever anybody was asked for: this thread moved to it, and a chain of 32
 * dependent additions run CORE_MHZ_LOOPS times with interrupts off -- one addition a cycle on the S9's A55 and M3, and as far
 * as is known on the Pixel's cores, the loop's own subtraction and branch beside them -- timed with mach_absolute_time. 262144
 * cycles: 0.1 to 0.6 ms.
 * Bound to no core afterwards, before anything is worked out or logged. Not from interrupt context, and only for a core the scheduler has.
 *
 * The method is measure_mhz()'s of the Galaxy S9's governor (hakios.exynos_cpufreq.c), which still has its own copy: that file
 * is left alone until it is next changed for the S9.
 */
#ifndef HAKIOS_CORE_MHZ_H
#define HAKIOS_CORE_MHZ_H

#include <stdint.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <machine/machine_routines.h>

#define CORE_MHZ_LOOPS  8192

/* 0: there is no such core */
static inline uint32_t
core_mhz(int cpu)
{
	uint64_t loops = CORE_MHZ_LOOPS, x = 0, began, took, ns;
	boolean_t enabled;

	if (cpu < 0 || cpu_to_processor(cpu) == NULL) {
		return 0;
	}
	(void)thread_bind(cpu_to_processor(cpu));
	(void)thread_block(NULL);             /* over to it now */
	enabled = ml_set_interrupts_enabled(FALSE);
	began = mach_absolute_time();
	__asm__ volatile (
                "1:\n"
                ".rept 32\n"
                "add %0, %0, #1\n"
                ".endr\n"
                "subs %1, %1, #1\n"
                "b.ne 1b\n"
                : "+r" (x), "+r" (loops) : : "cc");
	took = mach_absolute_time() - began;
	(void)ml_set_interrupts_enabled(enabled);
	(void)thread_bind(NULL);
	(void)thread_block(NULL);             /* and off it, if the scheduler likes: what the caller does next is not this core's */
	absolutetime_to_nanoseconds(took, &ns);
	return ns != 0 && x == 32ull * CORE_MHZ_LOOPS ? (uint32_t)(32ull * CORE_MHZ_LOOPS * 1000 / ns) : 0;
}

#endif /* HAKIOS_CORE_MHZ_H */
