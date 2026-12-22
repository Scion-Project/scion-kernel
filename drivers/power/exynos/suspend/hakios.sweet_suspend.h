/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sweet_suspend.h: Galaxy S9 (STARLTE, Exynos 9810) CPU idle (Stage A: core c2 and M3 cluster power-down)
 * and system suspend-to-idle (Stage B: s2idle) state machine and save/restore ordering rules. Plain C (also valid
 * C++), no kernel headers: tools/sweet_suspend_test.c exercises this file and hakios.sweet_suspend_hw.h on a host
 * under ASan/UBSan and broken-variant checks (tools/sweet-suspend-test.sh).
 *
 * Copied into the ios-27 fork at osfmk/arm64/ (profiles/ios-27.copy) and included by:
 *   - osfmk/arm64/sweet_suspend.c (Stage A probe + Stage B s2idle core/boot quiesce, wake, and breadcrumb)
 *   - osfmk/arm64/sweet_c2.c      (Stage A core c2, DENIED backoff, and M3 CPD gating)
 *   - iokit/Kernel/arm/SweetCPU.cpp and iokit/Kernel/IOPMrootDomain.cpp
 */
#ifndef HAKIOS_SWEET_SUSPEND_H
#define HAKIOS_SWEET_SUSPEND_H

#include "hakios.sweet_suspend_hw.h"

/* ---- Stage A + Stage B Suspend / Resume State Machine & Save / Restore Ordering --------------------------------- */
#define SWS_MAX_CPUS            8u
#define SWS_BOOT_CPU            0u
#define SWS_M3_FIRST            4u
#define SWS_M3_MASK             0xf0u

enum sws_cpu_state {
	SWS_CPU_ONLINE = 0,
	SWS_CPU_C2,             /* Stage A1 core power-down */
	SWS_CPU_CPD,            /* Stage A2 M3 cluster power-down leader */
	SWS_CPU_M3OFF,          /* Offlined by m3off=2 (must be skipped by system sleep) */
	SWS_CPU_HALTING,        /* IOCPU::haltCPU() marked kIOCPUStateStopped, awaiting quiesceCPU() */
	SWS_CPU_PARKED_WFE,     /* Stage B secondary parked in WFE with ARM_CPU_ON_SLEEP_PATH */
	SWS_CPU_OFF_PSCI,       /* Stage B+ secondary powered off via PSCI CPU_OFF */
	SWS_CPU_WAKING,         /* Stage B secondary kicked asynchronously by processor_wake(), awaiting initCPU(false) */
	SWS_CPU_BOOT_ASLEEP     /* Boot CPU asleep inside quiesceCPU() */
};

enum sws_sys_phase {
	SWS_PHASE_AWAKE = 0,
	SWS_PHASE_PRE_SLEEP,
	SWS_PHASE_SEC_QUIESCE,
	SWS_PHASE_CONSOLE_OFF,
	SWS_PHASE_BOOT_QUIESCE,
	SWS_PHASE_SLEEPING,
	SWS_PHASE_BOOT_RESUME,
	SWS_PHASE_CONSOLE_ON,
	SWS_PHASE_SEC_WAKE,
	SWS_PHASE_COUNT
};

enum sws_err_op {
	SWS_OP_NONE = 0,
	SWS_OP_M3OFF,
	SWS_OP_IDLE_EXIT,
	SWS_OP_IDLE_RET,
	SWS_OP_BEGIN_SLEEP,
	SWS_OP_HALT_SEC,
	SWS_OP_QUIESCE_SEC,
	SWS_OP_SUSP_CON,
	SWS_OP_QUIESCE_BOOT,
	SWS_OP_WAKE_BOOT,
	SWS_OP_BOOT_ACTIVE,
	SWS_OP_RES_CON,
	SWS_OP_KICK_SEC,
	SWS_OP_WAKE_SEC,
	SWS_OP_FINISH_RES,
	SWS_OP_COUNT
};

static inline const char *
sws_phase_name(enum sws_sys_phase p)
{
	static const char *const names[SWS_PHASE_COUNT] = {
		"awake", "pre-sleep", "sec-quiesce", "console-off", "boot-quiesce",
		"sleeping", "boot-resume", "console-on", "sec-wake"
	};
	return (unsigned int)p < (unsigned int)SWS_PHASE_COUNT ? names[p] : "unknown";
}

static inline const char *
sws_err_op_name(enum sws_err_op op)
{
	static const char *const names[SWS_OP_COUNT] = {
		"none", "m3off", "idle-exit", "idle-ret", "begin-sleep", "halt-sec", "quiesce-sec",
		"susp-con", "quiesce-boot", "wake-boot", "boot-active", "res-con",
		"kick-sec", "wake-sec", "finish-res"
	};
	return (unsigned int)op < (unsigned int)SWS_OP_COUNT ? names[op] : "unknown";
}

/* Ordered save/restore resources (must be saved in ascending bit order, restored in exact reverse order). */
#define SWS_RES_C2_BLOCK        (1u << 0)
#define SWS_RES_SEC_CPUS        (1u << 1)
#define SWS_RES_CONSOLE         (1u << 2)
#define SWS_RES_PLAT_ACTIONS    (1u << 3)
#define SWS_RES_TIMEBASE        (1u << 4)
#define SWS_RES_GIC_SPIS        (1u << 5)
#define SWS_RES_WAKE_SOURCES    (1u << 6)

struct sws_machine {
	uint32_t mode, ncpus, saved_mask, c2_blocked, c2_max_entries;
	enum sws_sys_phase phase;
	enum sws_cpu_state cpu[SWS_MAX_CPUS];
	bool cpd_active, m3_pmu_restored, c2_tripped;
	uint32_t c2_cpu_entries[SWS_MAX_CPUS], c2_selfcheck_why[SWS_MAX_CPUS];
	uint32_t c2_consec_denied[SWS_MAX_CPUS];
	uint8_t c2_selfcheck_refused[SWS_MAX_CPUS], c2_in_untimed[SWS_MAX_CPUS];
	uint64_t c2_enter_ms[SWS_MAX_CPUS], c2_deadline_ms[SWS_MAX_CPUS], c2_probe_ms[SWS_MAX_CPUS];
	uint64_t c2_backoff_until_ms[SWS_MAX_CPUS], c2_last_deny_x0[SWS_MAX_CPUS];
	uint64_t c2_denied[SWS_MAX_CPUS], c2_fails[SWS_MAX_CPUS];
	enum sws_wd_state c2_wd[SWS_MAX_CPUS];
	uint64_t wake_abstime, sleep_hwclock, abstime_offset;
	uint64_t cycles, c2_entries, cpd_entries;
	uint64_t cpd_r_active, cpd_r_sibling, cpd_r_short, cpd_r_sib_short, cpd_blk_cpu[4];
	uint64_t c2_stuck_count, c2_probe_count, c2_recover_attempts, c2_recover_ok;
	uint64_t c2_refuse_check, c2_refuse_limit, c2_refuse_tripped, c2_refuse_backoff;
	uint64_t sec_cpuoff_ok, sec_cpuoff_fallback, order_errors;
	enum sws_err_op last_err_op;
	enum sws_sys_phase last_err_phase;
	uint32_t last_err_mask, last_err_cpu;
	enum sws_wake_reason last_wake;
	uint64_t wake_counts[SWS_WAKE_COUNT];
};

static inline void
sws_record_err(struct sws_machine *m, enum sws_err_op op, uint32_t cpu)
{
	m->order_errors++;
	m->last_err_op = op;
	m->last_err_phase = m->phase;
	m->last_err_mask = m->saved_mask;
	m->last_err_cpu = cpu;
}

static inline uint32_t
sws_pack_err_info(const struct sws_machine *m)
{
	return (((uint32_t)m->last_err_op & 0xffu) << 16) |
	    (((uint32_t)m->last_err_phase & 0xffu) << 8) |
	    (m->last_err_cpu & 0xffu);
}

static inline void
sws_machine_init(struct sws_machine *m, uint32_t mode, uint32_t ncpus)
{
	uint8_t *p = (uint8_t *)(void *)m;
	for (size_t i = 0; i < sizeof(*m); i++) {
		p[i] = 0u;
	}
	m->mode = mode;
	m->ncpus = ncpus > SWS_MAX_CPUS ? SWS_MAX_CPUS : ncpus;
	m->phase = SWS_PHASE_AWAKE;
}

static inline int
sws_m3off_set(struct sws_machine *m, uint32_t cpu, bool offline)
{
	if (cpu <= SWS_M3_FIRST || cpu >= m->ncpus || m->phase != SWS_PHASE_AWAKE) {
		sws_record_err(m, SWS_OP_M3OFF, cpu);
		return -1;
	}
	if (offline) {
		if (m->cpu[cpu] != SWS_CPU_ONLINE) {
			sws_record_err(m, SWS_OP_M3OFF, cpu);
			return -1;
		}
		m->cpu[cpu] = SWS_CPU_M3OFF;
	} else {
		if (m->cpu[cpu] != SWS_CPU_M3OFF) {
			sws_record_err(m, SWS_OP_M3OFF, cpu);
			return -1;
		}
		m->cpu[cpu] = SWS_CPU_ONLINE;
	}
	return 0;
}

/* Per-core c2 self-check: returns 0 on pass or refusal bitmask (SWS_C2_REFUSE_*). */
static inline uint32_t
sws_c2_selfcheck_ex(struct sws_machine *m, uint32_t cpu, uint32_t raw_inform, bool allow_psci_c2,
    bool clear_readback_ok, bool ids_ok, bool handler_ok, bool pmu_on)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus) {
		return SWS_C2_REFUSE_IDS;
	}
	uint32_t why = 0u;
	if (!ids_ok) { why |= SWS_C2_REFUSE_IDS; }
	if (!handler_ok) { why |= SWS_C2_REFUSE_HANDLER; }
	if (!pmu_on) { why |= SWS_C2_REFUSE_PMU_STAT; }
	if (sws_classify_cpu_inform(raw_inform) != SWS_INFORM_CLEAN) {
		if (!sws_cpu_inform_may_clear(raw_inform, allow_psci_c2) || !clear_readback_ok) {
			why |= SWS_C2_REFUSE_INFORM;
		}
	}
	m->c2_selfcheck_why[cpu] = why;
	m->c2_selfcheck_refused[cpu] = (why != 0u) ? 1u : 0u;
	return why;
}

static inline uint32_t
sws_c2_selfcheck(struct sws_machine *m, uint32_t cpu, uint32_t raw_inform, bool clear_readback_ok,
    bool ids_ok, bool handler_ok, bool pmu_on)
{
	return sws_c2_selfcheck_ex(m, cpu, raw_inform, false, clear_readback_ok, ids_ok, handler_ok, pmu_on);
}

/*
 * Stage A: decide and enter core c2 or M3 cluster power-down (CPD), tracking watchdog timestamps, denial backoff,
 * and CPD rejection reasons. Returns PSCI power_state (SWS_PSCI_STATE_C2 or SWS_PSCI_STATE_CPD), or 0 for WFI.
 */
static inline uint32_t
sws_idle_enter_timed(struct sws_machine *m, uint32_t cpu, uint32_t pred_us, uint32_t last_idle_us,
    uint64_t now_ms, bool untimed, uint64_t deadline_ms)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus || m->phase != SWS_PHASE_AWAKE || m->c2_blocked != 0u) {
		return 0u;
	}
	if (m->c2_tripped) {
		m->c2_refuse_tripped++;
		return 0u;
	}
	if (m->cpu[cpu] != SWS_CPU_ONLINE) {
		return 0u;
	}
	if ((sws_idle_cpu_mask(m->mode) & (1u << cpu)) == 0u) {
		return 0u;
	}
	if (m->c2_selfcheck_refused[cpu] != 0u) {
		m->c2_refuse_check++;
		return 0u;
	}
	if (m->c2_max_entries != 0u && m->c2_cpu_entries[cpu] >= m->c2_max_entries) {
		m->c2_refuse_limit++;
		return 0u;
	}
	uint32_t min_res = cpu < SWS_M3_FIRST ? SWS_RESIDENCY_A55_US : SWS_RESIDENCY_M3_US;
	if (pred_us < min_res || last_idle_us < min_res) {
		return 0u;
	}
	if (m->c2_backoff_until_ms[cpu] != 0ULL && now_ms < m->c2_backoff_until_ms[cpu]) {
		m->c2_refuse_backoff++;
		return 0u;
	}
	m->cpu[cpu] = SWS_CPU_C2;
	m->c2_entries++;
	m->c2_cpu_entries[cpu]++;
	m->c2_in_untimed[cpu] = untimed ? 1u : 0u;
	m->c2_enter_ms[cpu] = now_ms;
	m->c2_deadline_ms[cpu] = deadline_ms;
	m->c2_wd[cpu] = SWS_WD_IDLE;

	/* Stage A2: M3 cluster power-down on cluster 1 when all 4 M3s are in c2/m3off and residencies >= 10 ms. */
	if (cpu >= SWS_M3_FIRST && m->ncpus == SWS_MAX_CPUS && sws_cpd_allowed(m->mode)) {
		uint32_t m3_down = 0u;
		uint32_t min_sib_rem_us = UINT32_MAX;
		for (uint32_t c = SWS_M3_FIRST; c < SWS_MAX_CPUS; c++) {
			if (m->cpu[c] == SWS_CPU_C2 || m->cpu[c] == SWS_CPU_CPD || m->cpu[c] == SWS_CPU_M3OFF) {
				m3_down |= 1u << (c - SWS_M3_FIRST);
				if (c != cpu && m->cpu[c] == SWS_CPU_C2 && m->c2_in_untimed[c] == 0u &&
				    m->c2_deadline_ms[c] != 0ULL) {
					uint64_t rem_ms = m->c2_deadline_ms[c] > now_ms ? m->c2_deadline_ms[c] - now_ms : 0ULL;
					uint32_t rem_us = rem_ms > 4000000ULL ? UINT32_MAX : (uint32_t)(rem_ms * 1000ULL);
					if (rem_us < min_sib_rem_us) {
						min_sib_rem_us = rem_us;
					}
				}
			}
		}
		enum sws_cpd_reject cr = sws_cpd_decide(true, m->cpd_active, m3_down, pred_us, min_sib_rem_us);
		if (cr == SWS_CPD_OK) {
			m->cpu[cpu] = SWS_CPU_CPD;
			m->cpd_active = true;
			m->cpd_entries++;
			return SWS_PSCI_STATE_CPD;
		} else if (cr == SWS_CPD_R_SIBLING_ON) {
			m->cpd_r_sibling++;
			for (uint32_t i = 0u; i < 4u; i++) {
				if ((m3_down & (1u << i)) == 0u) {
					m->cpd_blk_cpu[i]++;
				}
			}
		} else if (cr == SWS_CPD_R_SHORT) {
			m->cpd_r_short++;
		} else if (cr == SWS_CPD_R_SIBLING_SHORT) {
			m->cpd_r_sib_short++;
		} else if (cr == SWS_CPD_R_ACTIVE) {
			m->cpd_r_active++;
		}
	}
	return SWS_PSCI_STATE_C2;
}

static inline uint32_t
sws_idle_enter(struct sws_machine *m, uint32_t cpu, uint32_t pred_us, uint32_t last_idle_us)
{
	return sws_idle_enter_timed(m, cpu, pred_us, last_idle_us, 0ULL, false, 0ULL);
}

/* Non-reset return from PSCI CPU_SUSPEND: classifies OK / DENIED (+ growing backoff) / FAIL and exits c2/CPD. */
static inline enum sws_c2_ret_class
sws_idle_return(struct sws_machine *m, uint32_t cpu, uint64_t raw_x0, uint64_t elapsed_us,
    bool core_alive, uint64_t now_ms)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus ||
	    (m->cpu[cpu] != SWS_CPU_C2 && m->cpu[cpu] != SWS_CPU_CPD)) {
		sws_record_err(m, SWS_OP_IDLE_RET, cpu);
		return SWS_C2_RET_FAIL;
	}
	m->c2_wd[cpu] = SWS_WD_IDLE;
	if (m->cpd_active && cpu >= SWS_M3_FIRST) {
		m->cpd_active = false;
	}
	m->cpu[cpu] = SWS_CPU_ONLINE;
	enum sws_c2_ret_class rc = sws_classify_c2_return(raw_x0, elapsed_us, core_alive);
	if (rc == SWS_C2_RET_OK) {
		m->c2_consec_denied[cpu] = 0u;
		m->c2_backoff_until_ms[cpu] = 0ULL;
	} else if (rc == SWS_C2_RET_DENIED) {
		m->c2_denied[cpu]++;
		m->c2_last_deny_x0[cpu] = raw_x0;
		uint32_t bo_ms = sws_c2_denied_backoff_ms(++m->c2_consec_denied[cpu]);
		m->c2_backoff_until_ms[cpu] = now_ms + (uint64_t)bo_ms;
	} else {
		m->c2_fails[cpu]++;
	}
	return rc;
}

/* Bounded residency watchdog step run on another core (e.g. core 0). */
static inline enum sws_wd_action
sws_c2_watchdog_step(struct sws_machine *m, uint32_t cpu, uint64_t now_ms, uint32_t pmu_status_after,
    uint32_t untimed_probe_ms)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus ||
	    (m->cpu[cpu] != SWS_CPU_C2 && m->cpu[cpu] != SWS_CPU_CPD)) {
		if (cpu < SWS_MAX_CPUS) {
			m->c2_wd[cpu] = SWS_WD_IDLE;
		}
		return SWS_WD_NONE;
	}
	if (m->c2_wd[cpu] == SWS_WD_IDLE) {
		uint64_t probe_at = m->c2_in_untimed[cpu] != 0u ?
		    (m->c2_enter_ms[cpu] + (uint64_t)(untimed_probe_ms != 0u ? untimed_probe_ms : SWS_C2_UNTIMED_PROBE_MS)) :
		    (m->c2_deadline_ms[cpu] + (uint64_t)SWS_C2_TIMED_GRACE_MS);
		if (now_ms >= probe_at) {
			m->c2_wd[cpu] = SWS_WD_PROBING;
			m->c2_probe_ms[cpu] = now_ms;
			m->c2_probe_count++;
			return SWS_WD_PROBE_IPI;
		}
		return SWS_WD_NONE;
	}
	if (m->c2_wd[cpu] == SWS_WD_PROBING) {
		if (now_ms >= m->c2_probe_ms[cpu] + (uint64_t)SWS_C2_STUCK_GRACE_MS) {
			m->c2_wd[cpu] = SWS_WD_STUCK;
			m->c2_stuck_count++;
			m->c2_tripped = true;
			if ((pmu_status_after & 0xfu) == 0u) {
				m->c2_recover_attempts++;
				return SWS_WD_RECOVER_CPU_ON;
			}
			return SWS_WD_STUCK_TRIP;
		}
	}
	return SWS_WD_NONE;
}

static inline int
sws_idle_exit(struct sws_machine *m, uint32_t cpu)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus) {
		sws_record_err(m, SWS_OP_IDLE_EXIT, cpu);
		return -1;
	}
	if (m->cpu[cpu] != SWS_CPU_C2 && m->cpu[cpu] != SWS_CPU_CPD) {
		sws_record_err(m, SWS_OP_IDLE_EXIT, cpu);
		return -1;
	}
	if (m->c2_wd[cpu] == SWS_WD_STUCK) {
		m->c2_recover_ok++;
	}
	m->c2_wd[cpu] = SWS_WD_IDLE;
	m->c2_consec_denied[cpu] = 0u;
	m->c2_backoff_until_ms[cpu] = 0ULL;
	if (m->cpd_active && cpu >= SWS_M3_FIRST) {
		m->cpd_active = false;
		m->m3_pmu_restored = true;
	}
	m->cpu[cpu] = SWS_CPU_ONLINE;
	return 0;
}

/* ---- Stage B System Sleep / Wake Transitions -------------------------------------------------------------------- */

static inline int
sws_begin_sleep(struct sws_machine *m)
{
	if (!sws_system_sleep_allowed(m->mode) || m->phase != SWS_PHASE_AWAKE || m->saved_mask != 0u) {
		sws_record_err(m, SWS_OP_BEGIN_SLEEP, SWS_BOOT_CPU);
		return -1;
	}
	for (uint32_t c = 1u; c < m->ncpus; c++) {
		if (m->c2_wd[c] == SWS_WD_STUCK) {
			sws_record_err(m, SWS_OP_BEGIN_SLEEP, c);
			return -1;
		}
	}
	m->c2_blocked++;
	m->saved_mask |= SWS_RES_C2_BLOCK;
	m->phase = SWS_PHASE_PRE_SLEEP;
	return 0;
}

static inline bool
sws_should_sleep_secondary(const struct sws_machine *m, uint32_t cpu)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus) {
		return false;
	}
	/* Skip cores already offlined by m3off=2 so XNU never offlines an offline processor twice. */
	return m->cpu[cpu] != SWS_CPU_M3OFF;
}

static inline int
sws_halt_secondary(struct sws_machine *m, uint32_t cpu)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus ||
	    (m->phase != SWS_PHASE_PRE_SLEEP && m->phase != SWS_PHASE_SEC_QUIESCE) ||
	    (m->saved_mask & SWS_RES_C2_BLOCK) == 0u) {
		sws_record_err(m, SWS_OP_HALT_SEC, cpu);
		return -1;
	}
	if (m->cpu[cpu] == SWS_CPU_M3OFF || m->cpu[cpu] != SWS_CPU_ONLINE) {
		sws_record_err(m, SWS_OP_HALT_SEC, cpu);
		return -1;
	}
	m->phase = SWS_PHASE_SEC_QUIESCE;
	m->cpu[cpu] = SWS_CPU_HALTING;
	return 0;
}

/* Called on the secondary core in SweetCPU::quiesceCPU(); psci_rc is 0 if CPU_OFF succeeded, else EL3 error. */
static inline int
sws_quiesce_secondary(struct sws_machine *m, uint32_t cpu, bool tried_cpu_off, int32_t psci_rc)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus || m->phase != SWS_PHASE_SEC_QUIESCE ||
	    m->cpu[cpu] != SWS_CPU_HALTING) {
		sws_record_err(m, SWS_OP_QUIESCE_SEC, cpu);
		return -1;
	}
	if (tried_cpu_off && psci_rc == 0) {
		m->cpu[cpu] = SWS_CPU_OFF_PSCI;
		m->sec_cpuoff_ok++;
	} else {
		if (tried_cpu_off && psci_rc != 0) {
			m->sec_cpuoff_fallback++;
		}
		m->cpu[cpu] = SWS_CPU_PARKED_WFE;
	}
	return 0;
}

static inline bool
sws_all_secondaries_asleep(const struct sws_machine *m)
{
	for (uint32_t c = 1u; c < m->ncpus; c++) {
		if (m->cpu[c] != SWS_CPU_PARKED_WFE && m->cpu[c] != SWS_CPU_OFF_PSCI && m->cpu[c] != SWS_CPU_M3OFF) {
			return false;
		}
	}
	return true;
}

static inline int
sws_suspend_console(struct sws_machine *m)
{
	if ((m->phase != SWS_PHASE_PRE_SLEEP && m->phase != SWS_PHASE_SEC_QUIESCE) ||
	    !sws_all_secondaries_asleep(m) || m->saved_mask != SWS_RES_C2_BLOCK) {
		sws_record_err(m, SWS_OP_SUSP_CON, SWS_BOOT_CPU);
		return -1;
	}
	m->saved_mask |= SWS_RES_SEC_CPUS | SWS_RES_CONSOLE;
	m->phase = SWS_PHASE_CONSOLE_OFF;
	return 0;
}

static inline int
sws_quiesce_boot(struct sws_machine *m, uint64_t abstime_now, uint64_t hwclock_now)
{
	if (m->phase != SWS_PHASE_CONSOLE_OFF ||
	    m->saved_mask != (SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS | SWS_RES_CONSOLE) ||
	    !sws_all_secondaries_asleep(m) || m->cpu[SWS_BOOT_CPU] != SWS_CPU_ONLINE) {
		sws_record_err(m, SWS_OP_QUIESCE_BOOT, SWS_BOOT_CPU);
		return -1;
	}
	m->cpu[SWS_BOOT_CPU] = SWS_CPU_BOOT_ASLEEP;
	m->wake_abstime = abstime_now;
	m->sleep_hwclock = hwclock_now;
	m->saved_mask |= SWS_RES_PLAT_ACTIONS | SWS_RES_TIMEBASE | SWS_RES_GIC_SPIS | SWS_RES_WAKE_SOURCES;
	m->phase = SWS_PHASE_SLEEPING;
	return 0;
}

/* Boot CPU wakes from WFI: latch reason, restore GIC SPIs, rebase timebase in arm_init_cpu(). */
static inline int
sws_wake_boot(struct sws_machine *m, enum sws_wake_reason reason, uint64_t hwclock_wake)
{
	const uint32_t want = SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS | SWS_RES_CONSOLE |
	    SWS_RES_PLAT_ACTIONS | SWS_RES_TIMEBASE | SWS_RES_GIC_SPIS | SWS_RES_WAKE_SOURCES;
	if (m->phase != SWS_PHASE_SLEEPING || m->saved_mask != want ||
	    m->cpu[SWS_BOOT_CPU] != SWS_CPU_BOOT_ASLEEP || reason == SWS_WAKE_NONE || reason >= SWS_WAKE_COUNT) {
		sws_record_err(m, SWS_OP_WAKE_BOOT, SWS_BOOT_CPU);
		return -1;
	}
	m->last_wake = reason;
	m->wake_counts[reason]++;
	m->cycles++;
	/* Exact arm64 cpu_timebase_init(FALSE) formula: rtclock_base_abstime = wake_abstime - ml_get_hwclock(). */
	m->abstime_offset = m->wake_abstime - hwclock_wake;
	m->saved_mask &= ~(SWS_RES_WAKE_SOURCES | SWS_RES_GIC_SPIS | SWS_RES_TIMEBASE);
	m->phase = SWS_PHASE_BOOT_RESUME;
	return 0;
}

/* SweetCPU::initCPU(false) on boot CPU: runs IOCPURunPlatformActiveActions() and self-IPI. */
static inline int
sws_boot_active(struct sws_machine *m)
{
	const uint32_t want = SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS | SWS_RES_CONSOLE | SWS_RES_PLAT_ACTIONS;
	if (m->phase != SWS_PHASE_BOOT_RESUME || m->saved_mask != want ||
	    m->cpu[SWS_BOOT_CPU] != SWS_CPU_BOOT_ASLEEP) {
		sws_record_err(m, SWS_OP_BOOT_ACTIVE, SWS_BOOT_CPU);
		return -1;
	}
	m->cpu[SWS_BOOT_CPU] = SWS_CPU_ONLINE;
	m->saved_mask &= ~SWS_RES_PLAT_ACTIONS;
	return 0;
}

static inline int
sws_resume_console(struct sws_machine *m)
{
	const uint32_t want = SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS | SWS_RES_CONSOLE;
	if (m->phase != SWS_PHASE_BOOT_RESUME || m->saved_mask != want ||
	    m->cpu[SWS_BOOT_CPU] != SWS_CPU_ONLINE) {
		sws_record_err(m, SWS_OP_RES_CON, SWS_BOOT_CPU);
		return -1;
	}
	m->saved_mask &= ~SWS_RES_CONSOLE;
	m->phase = SWS_PHASE_CONSOLE_ON;
	return 0;
}

/* Boot CPU kicks a sleeping secondary asynchronously (processor_wake -> SweetCPU::startCPU); NOT yet ONLINE! */
static inline int
sws_kick_secondary(struct sws_machine *m, uint32_t cpu)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus ||
	    (m->phase != SWS_PHASE_CONSOLE_ON && m->phase != SWS_PHASE_SEC_WAKE) ||
	    m->saved_mask != (SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS)) {
		sws_record_err(m, SWS_OP_KICK_SEC, cpu);
		return -1;
	}
	if (m->cpu[cpu] != SWS_CPU_PARKED_WFE && m->cpu[cpu] != SWS_CPU_OFF_PSCI) {
		sws_record_err(m, SWS_OP_KICK_SEC, cpu);
		return -1;
	}
	m->phase = SWS_PHASE_SEC_WAKE;
	m->cpu[cpu] = SWS_CPU_WAKING;
	return 0;
}

/* Secondary finishes arm_init_cpu() -> SweetCPU::initCPU(false) -> sweet_suspend_cpu_back(). */
static inline int
sws_wake_secondary(struct sws_machine *m, uint32_t cpu)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus ||
	    (m->phase != SWS_PHASE_CONSOLE_ON && m->phase != SWS_PHASE_SEC_WAKE) ||
	    m->saved_mask != (SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS)) {
		sws_record_err(m, SWS_OP_WAKE_SEC, cpu);
		return -1;
	}
	if (m->cpu[cpu] != SWS_CPU_WAKING && m->cpu[cpu] != SWS_CPU_PARKED_WFE && m->cpu[cpu] != SWS_CPU_OFF_PSCI) {
		sws_record_err(m, SWS_OP_WAKE_SEC, cpu);
		return -1;
	}
	m->phase = SWS_PHASE_SEC_WAKE;
	m->cpu[cpu] = SWS_CPU_ONLINE;
	return 0;
}

/* Must run ONLY after sched_restore_available_cores_after_sleep() waits for every secondary to reach ONLINE. */
static inline int
sws_finish_resume(struct sws_machine *m)
{
	if ((m->phase != SWS_PHASE_CONSOLE_ON && m->phase != SWS_PHASE_SEC_WAKE) ||
	    m->saved_mask != (SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS) ||
	    m->cpu[SWS_BOOT_CPU] != SWS_CPU_ONLINE) {
		sws_record_err(m, SWS_OP_FINISH_RES, SWS_BOOT_CPU);
		return -1;
	}
	for (uint32_t c = 1u; c < m->ncpus; c++) {
		if (m->cpu[c] != SWS_CPU_ONLINE && m->cpu[c] != SWS_CPU_M3OFF) {
			sws_record_err(m, SWS_OP_FINISH_RES, c);
			return -1;
		}
	}
	m->saved_mask = 0u;
	if (m->c2_blocked > 0u) {
		m->c2_blocked--;
	}
	m->phase = SWS_PHASE_AWAKE;
	return 0;
}

#endif /* HAKIOS_SWEET_SUSPEND_H */
