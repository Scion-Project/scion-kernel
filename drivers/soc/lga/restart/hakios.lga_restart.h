/* SPDX-License-Identifier: MIT-0 */
/*
 * How a kernel on the Tensor G5 leaves: which call of Arm's PSCI (DEN 0022) ends a run, and the bounds of the timed
 * restart. Plain C, no kernel types: run on a computer (tools/lga-restart-test.sh). The kernel's side, which makes the
 * call, is hakios.lga_restart.c.
 */
#ifndef HAKIOS_LGA_RESTART_H
#define HAKIOS_LGA_RESTART_H

#include <stdint.h>

#define LGA_PSCI_SYSTEM_OFF     0x84000008u
#define LGA_PSCI_SYSTEM_RESET   0x84000009u

#define LGA_RESTART_AFTER_MIN_S    5u              /* shorter is a typing mistake: the phone would restart before anything showed */
#define LGA_RESTART_AFTER_MAX_S    86400u

enum lga_end_kind {
	LGA_END_OFF,           /* the system was asked to power off */
	LGA_END_RESTART,       /* ... to restart */
	LGA_END_PANIC,         /* the kernel panicked and asks for the restart after it */
	LGA_END_OTHER,         /* anything else the platform expert may be asked: not this file's */
};

/* the PSCI function that ends the run, or 0: none is called (and the kernel goes on as it would without this driver) */
static inline uint32_t
lga_restart_psci(enum lga_end_kind kind, int panic_restarts)
{
	switch (kind) {
	case LGA_END_OFF:
		return LGA_PSCI_SYSTEM_OFF;
	case LGA_END_RESTART:
		return LGA_PSCI_SYSTEM_RESET;
	case LGA_END_PANIC:
		return panic_restarts ? LGA_PSCI_SYSTEM_RESET : 0;
	default:
		return 0;
	}
}

/* lga_restart_after=N: 1 and *secs set if a restart is to be timed; 0 if none was asked (N is 0); -1 if N is refused */
static inline int
lga_restart_after(uint32_t asked, uint32_t *secs)
{
	*secs = 0;
	if (asked == 0) {
		return 0;
	}
	if (asked < LGA_RESTART_AFTER_MIN_S || asked > LGA_RESTART_AFTER_MAX_S) {
		return -1;
	}
	*secs = asked;
	return 1;
}

#endif /* HAKIOS_LGA_RESTART_H */
