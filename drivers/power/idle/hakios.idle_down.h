/* SPDX-License-Identifier: MIT-0 */
/*
 * Switching an idle core off through the firmware (PSCI CPU_SUSPEND, Arm DEN 0022), the part that is the same on every phone:
 * which cores may, when it is worth it, when another core has to wake it again, and whether the firmware reads the number it is
 * given the way it is meant. The phones' own numbers are a small table each: exynos/hakios.idle_exynos9810.h and
 * lga/hakios.idle_lga.h.
 *
 * The kernel's half is osfmk/arm64/sweet_c2.c in the XNU fork (sweetc2=): the call, the way back through the reset vector, the
 * timer that another core keeps, the watchdog and the counters. The core the kernel started on, its number 0, is never switched
 * off: it keeps the others' timers, which stop with their cores.
 * Plain C; tools/idle_down_test.c. docs/ios27/CPU-IDLE.md, docs/pixel10-idle.md.
 */
#ifndef HAKIOS_IDLE_DOWN_H
#define HAKIOS_IDLE_DOWN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IDLE_DOWN_CORES         8u
#define IDLE_DOWN_KINDS         4u      /* no phone here has more kinds of core */
#define IDLE_DOWN_NEVER         UINT64_MAX      /* no timer at all, or a history that is not asked for */

/* a kind of core, with the times of the phone's device tree (its idle-states) in microseconds */
struct idle_down_kind {
	const char *name;
	uint32_t enter_us;              /* entry-latency-us: from the call to off */
	uint32_t leave_us;              /* exit-latency-us: from the wake-up to running again */
	uint32_t stay_us;               /* min-residency-us: shorter than this costs more than it saves */
};

struct idle_down_soc {
	uint32_t power_state;           /* arm,psci-suspend-param: this core off, its cluster on */
	bool extended;                  /* power_state is in PSCI 1.0's extended format */
	uint32_t tries;                 /* how often a core may be switched off if sweetc2max= does not say; 0: no limit */
	uint32_t nkinds;
	struct idle_down_kind kinds[IDLE_DOWN_KINDS];   /* the little cores first */
	/* the kind of the kernel's core `cpu`, whose number from the chip (MPIDR) is `phys_id` */
	uint32_t (*kind_of)(uint32_t cpu, uint32_t phys_id);
};

/* StateType, the bit that says "power-down": bit 16 of the original format, bit 30 of the extended one (DEN 0022, 5.4.2) */
static inline bool
idle_down_is_off(uint32_t power_state, bool extended)
{
	return (power_state >> (extended ? 30 : 16) & 1u) != 0;
}

/*
 * NULL if this firmware reads the SoC's power_state as it is meant, or what is wrong. `version` is PSCI_VERSION's answer (PSCI
 * 0.1 has none and answers -1), `features` PSCI_FEATURES(CPU_SUSPEND)'s, which exists from 1.0 on; its bit 1 is the extended format.
 */
static inline const char *
idle_down_refuse(const struct idle_down_soc *soc, int64_t version, int64_t features)
{
	if (!idle_down_is_off(soc->power_state, soc->extended)) {
		return "the table's power_state is not a power-down";
	}
	if (version != -1 && version < 2) {
		return "PSCI_VERSION answered something that is neither a version nor NOT_SUPPORTED";
	}
	if (version < 0x10000) {
		return soc->extended ? "PSCI is older than 1.0: it has no extended power_state format" : NULL;
	}
	if (features < 0) {
		return "PSCI_FEATURES says CPU_SUSPEND is not supported";
	}
	if (((features & 2) != 0) != soc->extended) {
		return soc->extended ? "PSCI uses the original power_state format: the table's is the extended one"
		    : "PSCI uses the extended power_state format: the table's is the original one";
	}
	return NULL;
}

/* which cores may be switched off: mode 1 the little ones, 2 every one, never the kernel's core 0; `kind` by the kernel's numbers */
static inline uint32_t
idle_down_mask(uint32_t mode, const uint8_t kind[IDLE_DOWN_CORES], uint32_t cores)
{
	uint32_t mask = 0;

	for (uint32_t cpu = 1; cpu < cores && cpu < IDLE_DOWN_CORES; cpu++) {
		if (mode == 2 || (mode == 1 && kind[cpu] == 0)) {
			mask |= 1u << cpu;
		}
	}
	return mask;
}

/* worth it: nothing is due for as long as the core has to stay off, and its last idle lasted that long too */
static inline bool
idle_down_worth(uint64_t next, uint64_t last_idle, uint64_t stay)
{
	return next >= stay && last_idle >= stay;
}

/* why a core that may be switched off is not, now; all times in the kernel's ticks */
enum idle_down_answer {
	IDLE_DOWN_OFF = 0,              /* switch it off */
	IDLE_DOWN_HELD,                 /* a driver cannot wait for a core that has to be switched on first */
	IDLE_DOWN_LIMIT,                /* it was switched off as often as it may be */
	IDLE_DOWN_TIMED,                /* it has a timer, and only cores without one were asked for */
	IDLE_DOWN_SHORT,                /* its next timer is too near */
	IDLE_DOWN_HISTORY,              /* its last idle was too short */
	IDLE_DOWN_BACKOFF               /* the firmware said no a moment ago */
};

struct idle_down_ask {
	bool held;
	bool has_timer, only_without;
	uint64_t times, tries;          /* how often it was switched off, and may be (0: no limit) */
	uint64_t now, next;             /* next: from now to its next timer, IDLE_DOWN_NEVER without one */
	uint64_t last_idle;             /* how long its last idle lasted, IDLE_DOWN_NEVER to leave that out */
	uint64_t stay;                  /* its kind's stay_us */
	uint64_t not_before;            /* after a refusal; 0: none */
};

static inline enum idle_down_answer
idle_down_decide(const struct idle_down_ask *a)
{
	if (a->held) {
		return IDLE_DOWN_HELD;
	}
	if (a->tries != 0 && a->times >= a->tries) {
		return IDLE_DOWN_LIMIT;
	}
	if (a->only_without && a->has_timer) {
		return IDLE_DOWN_TIMED;
	}
	if (!idle_down_worth(a->next, a->last_idle, a->stay)) {
		return a->next < a->stay ? IDLE_DOWN_SHORT : IDLE_DOWN_HISTORY;
	}
	return a->now < a->not_before ? IDLE_DOWN_BACKOFF : IDLE_DOWN_OFF;
}

/* when core 0 has to wake a core whose timer is due at `due`: `lead` (its leave_us and a margin) earlier, or at once */
static inline uint64_t
idle_down_wake_at(uint64_t now, uint64_t due, uint64_t lead)
{
	return due > now && due - now > lead ? due - lead : now;
}

#endif /* HAKIOS_IDLE_DOWN_H */
