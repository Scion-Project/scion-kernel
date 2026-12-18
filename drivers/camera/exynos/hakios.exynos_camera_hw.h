// SPDX-License-Identifier: MIT-0
/*
 * The Exynos 9810 camera drivers' register and timing primitives, one copy for the S9's (starlte/hakios.exynos_camera.c,
 * starlte/hakios.exynos_camera_rear.c) and the S9+'s (star2lte/hakios.exynos_camera_star2.c): a 32-bit register read and
 * write, the clock in milliseconds, a spin of microseconds, one SMC to EL3 and a data-cache clean and invalidate by line.
 * Each was the same, character for character, in every file that now includes this (the camera refactor of 18 December,
 * notes in the pull request); static inline so that a file that does not use one does not warn.
 */
#ifndef HAKIOS_EXYNOS_CAMERA_HW_H
#define HAKIOS_EXYNOS_CAMERA_HW_H

#include <kern/clock.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>

static inline uint32_t
rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
}

/* by the clock, never sleeping: also on the run's way out */
static inline uint64_t
absolutetime_ms(uint64_t t)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(t, &ns);
	return ns / NSEC_PER_MSEC;
}

static inline void
spin_us(uint32_t us)
{
	uint64_t until;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
	}
}

/* One SMC to EL3 (through Carbon at EL2): x0 back. */
static inline uint64_t
smc(uint64_t function, uint64_t first, uint64_t second, uint64_t third)
{
	register uint64_t x0 __asm__("x0") = function;
	register uint64_t x1 __asm__("x1") = first;
	register uint64_t x2 __asm__("x2") = second;
	register uint64_t x3 __asm__("x3") = third;

	__asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) : :
            "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0;
}

static inline void
cache_flush(vm_offset_t start, uint32_t bytes)
{
	for (vm_offset_t line = start; line < start + bytes; line += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (line) : "memory");
	}
	__asm__ volatile ("dsb sy" : : : "memory");
}

#endif /* HAKIOS_EXYNOS_CAMERA_HW_H */
