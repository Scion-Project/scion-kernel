/* SPDX-License-Identifier: MIT-0 */
/*
 * How a kernel on the Tensor G5 leaves: which call of Arm's PSCI (DEN 0022) ends a run, and the bounds of the timed
 * restart. Plain C, no kernel types: run on a computer (tools/lga-exit-test.sh). The kernel's side, which makes the
 * call, is hakios.lga_exit.c.
 */
#ifndef HAKIOS_LGA_EXIT_H
#define HAKIOS_LGA_EXIT_H

#include <stdint.h>

#define LGA_PSCI_SYSTEM_OFF     0x84000008u
#define LGA_PSCI_SYSTEM_RESET   0x84000009u

#define LGA_EXIT_AFTER_MIN_S    5u              /* shorter is a typing mistake: the phone would restart before anything showed */
#define LGA_EXIT_AFTER_MAX_S    86400u

enum lga_exit_kind {
	LGA_EXIT_OFF,           /* the system was asked to power off */
	LGA_EXIT_RESTART,       /* ... to restart */
	LGA_EXIT_PANIC,         /* the kernel panicked and asks for the restart after it */
	LGA_EXIT_OTHER,         /* anything else the platform expert may be asked: not this file's */
};

/* the PSCI function that ends the run, or 0: none is called (and the kernel goes on as it would without this driver) */
static inline uint32_t
lga_exit_psci(enum lga_exit_kind kind, int panic_restarts)
{
	switch (kind) {
	case LGA_EXIT_OFF:
		return LGA_PSCI_SYSTEM_OFF;
	case LGA_EXIT_RESTART:
		return LGA_PSCI_SYSTEM_RESET;
	case LGA_EXIT_PANIC:
		return panic_restarts ? LGA_PSCI_SYSTEM_RESET : 0;
	default:
		return 0;
	}
}

/* lga_exit_after=N: 1 and *secs set if a restart is to be timed; 0 if none was asked (N is 0); -1 if N is refused */
static inline int
lga_exit_after(uint32_t asked, uint32_t *secs)
{
	*secs = 0;
	if (asked == 0) {
		return 0;
	}
	if (asked < LGA_EXIT_AFTER_MIN_S || asked > LGA_EXIT_AFTER_MAX_S) {
		return -1;
	}
	*secs = asked;
	return 1;
}

#endif /* HAKIOS_LGA_EXIT_H */
