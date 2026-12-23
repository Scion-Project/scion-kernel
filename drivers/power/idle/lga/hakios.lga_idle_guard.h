/* SPDX-License-Identifier: MIT-0 */
/*
 * May this kernel switch the Pixel 10's idle cores off (sweetc2=1, 2)? Two things outside this repository have to be there first, and a
 * kernel or an image made without one of them must refuse by itself:
 *
 *   the fork's    osfmk/arm64/sweet_c2.c with this phone's numbers and rules (hakios.idle_lga.h). Its header says so with
 *                 SWEET_C2_IDLE_DOWN. An older one has the Galaxy S9's numbers
 *   the shim's    a core that was off comes back at EL2, where the boot shim has to set it up again (scion-soc-lga, shim/start.S). A
 *                 shim that does says so when it is asked by HVC; an older one answers -1, as to every number it does not know
 *
 * Plain C; tools/idle_down_test.c. hakios.lga_idle_guard.c asks, and holds the cores on.
 */
#ifndef HAKIOS_LGA_IDLE_GUARD_H
#define HAKIOS_LGA_IDLE_GUARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* the shim's own call, of SMCCC's vendor-hypervisor range like its other one: "SF". It answers "SF" in bits 16 to 31 and its features below */
#define LGA_SHIM_FEATURES       0xC6005346ull
#define LGA_SHIM_MARK           0x5346u
#define LGA_SHIM_SUSPEND        (1u << 0)       /* a core that CPU_SUSPEND switched off gets its EL2 back */

/* NULL: they may be switched off; otherwise what is missing */
static inline const char *
lga_idle_guard(bool fork_has_rules, uint64_t shim_says)
{
	if (!fork_has_rules) {
		return "this kernel's sweet_c2.c has not the Pixel's numbers (the XNU fork's change is missing)";
	}
	if (shim_says >> 16 != LGA_SHIM_MARK || (shim_says & LGA_SHIM_SUSPEND) == 0) {
		return "the boot shim does not set a core up that comes back (its CPU_SUSPEND change is missing)";
	}
	return NULL;
}

#endif /* HAKIOS_LGA_IDLE_GUARD_H */
