/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's cores held on when sweetc2= asks for them to be switched off and this kernel or its boot shim cannot bring them back
 * (hakios.lga_idle_guard.h). The hold is the one a driver takes that cannot wait for a core to come back, and it is never let go: the
 * self-check still runs and says what it finds, sweetc2dry= still measures, no core is switched off. It is taken long before
 * sweet_c2.c arms itself, which is once every core runs. Without sweetc2= nothing is asked. docs/pixel10-idle.md.
 */

#if __has_include(<arm64/sweet_c2.h>)   /* the iOS 16.5 base has no sweetc2=, so nothing to hold back */

#include <stdint.h>
#include <arm64/sweet_c2.h>
#include <kern/startup.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include "hakios.lga_idle_guard.h"

#ifdef SWEET_C2_IDLE_DOWN
#define FORK_HAS_RULES true
#else
#define FORK_HAS_RULES false
#endif

/* SMCCC: x0 to x3 come back, x4 to x17 may be lost */
static uint64_t
ask_shim(uint64_t number)
{
	register uint64_t x0 __asm__("x0") = number;
	register uint64_t x1 __asm__("x1") = 0;
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;

	__asm__ volatile ("hvc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) : :
	    "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "cc", "memory");
	return x0;
}

__startup_func
static void
lga_idle_guard_init(void)
{
	uint32_t mode = 0;

	if (!PE_parse_boot_argn("sweetc2", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	const char *why = lga_idle_guard(FORK_HAS_RULES, ask_shim(LGA_SHIM_FEATURES));
	if (why == NULL) {
		say("lga_idle: sweetc2=%u: the fork's rules and the shim's way back are there\n", mode);
		return;
	}
	sweet_c2_block(1);
	say("lga_idle: sweetc2=%u REFUSED, no core is switched off: %s\n", mode, why);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_FIRST, lga_idle_guard_init);

#endif
