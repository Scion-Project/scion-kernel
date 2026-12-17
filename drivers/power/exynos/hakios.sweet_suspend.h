/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sweet_suspend.h: Galaxy S9 (STARLTE, Exynos 9810) CPU idle (Stage A: core c2 and M3 cluster power-down)
 * and system suspend-to-idle (Stage B: s2idle) policy, PSCI/wake-source encodings, and save/restore ordering state
 * machine. Plain C (also valid C++), no kernel headers: tools/sweet_suspend_test.c exercises this exact file on a
 * host under ASan/UBSan and broken-variant checks (tools/sweet-suspend-test.sh).
 *
 * Copied into the ios-27 fork at osfmk/arm64/hakios.sweet_suspend.h (profiles/ios-27.copy) and included by:
 *   - osfmk/arm64/sweet_suspend.c (Stage A probe + Stage B s2idle core/boot quiesce and wake)
 *   - osfmk/arm64/sweet_c2.c      (Stage A core c2 and M3 cluster power-down gating)
 *   - iokit/Kernel/arm/SweetCPU.cpp and iokit/Kernel/IOPMrootDomain.cpp
 *
 * Everything is gated off by default (sweetsleep=0) until the phone regression gate proves it. Hardware facts
 * (Exynos 9810 DT /psci 0.1 function IDs, power_state layout, ALIVE GPIO pins, GIC-400 SPI numbers, PMU offsets)
 * are documented in notes/scion/suspend-1216.md.
 */
#ifndef HAKIOS_SWEET_SUSPEND_H
#define HAKIOS_SWEET_SUSPEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Boot-arg sweetsleep= bitmask (0 = everything off, default) ------------------------------------------------- */
#define SWS_OFF                 0u
#define SWS_F_S2IDLE            (1u << 0)       /* Stage B: allow IOPMrootDomain sleep (s2idle, WFE secondaries) */
#define SWS_F_IDLE_A55          (1u << 1)       /* Stage A1: core c2 power-down on A55 cores 1..3 */
#define SWS_F_IDLE_M3           (1u << 2)       /* Stage A1: core c2 power-down on M3 cores 4..7 */
#define SWS_F_CPD_M3            (1u << 3)       /* Stage A2: M3 cluster power-down (requires SWS_F_IDLE_M3) */
#define SWS_F_SEC_CPU_OFF       (1u << 4)       /* Stage B+: power off non-boot CPUs via PSCI CPU_OFF */
#define SWS_F_PSCI_PROBE        (1u << 5)       /* Stage A0: read-only PSCI_VERSION / PSCI_FEATURES probe at boot */
#define SWS_F_AUTO_WAKE         (1u << 6)       /* Stage B unattended test: wake after [15:8] s (default 15 s) */

#define SWS_WAKE_SEC_SHIFT      8u
#define SWS_WAKE_SEC_MASK       0xffu
#define SWS_WAKE_SEC_DEFAULT    15u

static inline bool sws_system_sleep_allowed(uint32_t sweetsleep) {
	return (sweetsleep & SWS_F_S2IDLE) != 0u;
}

/* Cores eligible for Stage A idle c2 power-down: core 0 (boot/timer-keeper) is NEVER included. */
static inline uint32_t
sws_idle_cpu_mask(uint32_t sweetsleep)
{
	uint32_t mask = 0u;
	if ((sweetsleep & SWS_F_IDLE_A55) != 0u) {
		mask |= 0x0eu;          /* logical CPUs 1, 2, 3 (Cortex-A55) */
	}
	if ((sweetsleep & SWS_F_IDLE_M3) != 0u) {
		mask |= 0xf0u;          /* logical CPUs 4, 5, 6, 7 (Mongoose M3) */
	}
	return mask & ~1u;
}

static inline bool sws_cpd_allowed(uint32_t sweetsleep) {
	return (sweetsleep & (SWS_F_IDLE_M3 | SWS_F_CPD_M3)) == (SWS_F_IDLE_M3 | SWS_F_CPD_M3);
}
static inline bool sws_sec_cpu_off_wanted(uint32_t sweetsleep) {
	return (sweetsleep & (SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF)) == (SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF);
}
static inline bool sws_psci_probe_wanted(uint32_t sweetsleep) {
	return (sweetsleep & SWS_F_PSCI_PROBE) != 0u;
}

static inline uint32_t
sws_auto_wake_secs(uint32_t sweetsleep)
{
	if ((sweetsleep & (SWS_F_S2IDLE | SWS_F_AUTO_WAKE)) != (SWS_F_S2IDLE | SWS_F_AUTO_WAKE)) {
		return 0u;
	}
	uint32_t secs = (sweetsleep >> SWS_WAKE_SEC_SHIFT) & SWS_WAKE_SEC_MASK;
	return secs != 0u ? secs : SWS_WAKE_SEC_DEFAULT;
}

/* ---- Exynos 9810 PSCI & PMU hardware facts ---------------------------------------------------------------------- */
#define SWS_PSCI_VERSION        0x84000000ULL
#define SWS_PSCI_CPU_SUSPEND    0xC4000001ULL   /* S9 DT /psci cpu_suspend */
#define SWS_PSCI_CPU_OFF        0x84000002ULL   /* S9 DT /psci cpu_off */
#define SWS_PSCI_CPU_ON         0xC4000003ULL   /* S9 DT /psci cpu_on */
#define SWS_PSCI_AFFINITY_INFO  0xC4000004ULL
#define SWS_PSCI_FEATURES       0x8400000AULL
#define SWS_PSCI_SYSTEM_SUSPEND 0xC400000EULL   /* Not declared in S9 DT; probed read-only */

/* Original PSCI 0.2 power_state layout used by Exynos 9810 EL3: id[15:0] | StateType[16] | AffinityLevel[25:24]. */
static inline uint32_t
sws_psci_pack_state(uint16_t id, uint8_t state_type, uint8_t aff_level)
{
	return (uint32_t)id | (((uint32_t)(state_type & 1u)) << 16) | (((uint32_t)(aff_level & 3u)) << 24);
}

#define SWS_PSCI_STATE_C2       0x00010000u     /* id=0, type=1 (power-down), aff=0 (core) */
#define SWS_PSCI_STATE_CPD      0x01000000u     /* id=0, type=0, aff=1 (M3 cluster power-down) */
#define SWS_PSCI_STATE_SICD     0x00000001u     /* id=1, type=0, aff=0 (system idle) */
#define SWS_PSCI_STATE_SLEEP    0x03000000u     /* id=0, type=0, aff=3 (full SYSTEM_SLEEP, Stage C) */

/*
 * Exynos 9810 EL3 stores a 32-bit entry address for PSCI CPU_ON / CPU_SUSPEND. When symbol_pa is in bank 1
 * (>= 4 GiB, e.g. 0x881580000), callers must route through the bank-0 32-bit trampoline (0x8fffe000, below
 * the loader log page 0x8ffff000 and outside extra_ram). Returning 0 when trampoline_pa == 0 refuses truncation.
 */
#define SWS_SMP_TRAMPOLINE_PA   0x8fffe000u

static inline uint64_t
sws_psci_entry_pa(uint64_t symbol_pa, uint32_t trampoline_pa)
{
	if (symbol_pa == 0ULL) {
		return 0ULL;
	}
	if ((symbol_pa >> 32) != 0ULL) {
		return (uint64_t)trampoline_pa;
	}
	return symbol_pa;
}

/* Exynos 9810 PMU CPU_INFORM values (PMU 0x14060000 + 0x0860 + 4*p) and APM mailbox for CPD. */
#define SWS_PMU_PA              0x14060000u
#define SWS_PMU_SIZE            0x8000u
#define SWS_INTR_GEN_PA         0x14070000u
#define SWS_INTR_GEN_SIZE       0x1000u
#define SWS_APM_MBOX_PA         0x14100000u
#define SWS_APM_MBOX_SIZE       0x1000u
#define SWS_APM_MBOX_CPD_OFF    0x0010u         /* MAILBOX_APM2AP */
#define SWS_APM_MBOX_CPD_BIT    (1u << 24)
#define SWS_PMU_CL1_NONCPU_STAT 0x2044u         /* CLUSTER1_NONCPU_STATUS [3:0]: 0xF on, 0 off */

#define SWS_CPU_INFORM_C1       0u
#define SWS_CPU_INFORM_C2       1u
#define SWS_CPU_INFORM_CPD      2u
#define SWS_CPU_INFORM_SICD     3u
#define SWS_CPU_INFORM_SLEEP    4u
#define SWS_CPU_INFORM_SLEEP_USBL2 5u
#define SWS_CPU_INFORM_STOP     6u
#define SWS_CPU_INFORM_NUM      7u              /* flexpmu_cal_define_exynos9810.h CPU_INFORM_POWERMODE_NUM */
#define SWS_CPU_INFORM_PSCI_C2  SWS_PSCI_STATE_C2 /* 0x10000: observed at boot on S9 cpu1/cpu2 */
#define SWS_C2_F_CLEAR_INFORM_C2STATE (1u << 4) /* sweetc2flags=16: opt-in clear of exact 0x10000 */

/* Classify a pre-existing ALIVE PMU CPU_INFORM value before arming c2. */
enum sws_inform_class {
	SWS_INFORM_CLEAN = 0,           /* already 0 (C1) */
	SWS_INFORM_STALE_HINT,          /* 1..6: valid Exynos hint; clear via pmucal_cpu_enable */
	SWS_INFORM_PSCI_C2,             /* 0x10000: S9 cpu1/cpu2 boot value; clear ONLY with opt-in flag bit 4 */
	SWS_INFORM_UNKNOWN              /* anything else: refuse core without overwriting */
};

static inline enum sws_inform_class
sws_classify_cpu_inform(uint32_t raw)
{
	if (raw == SWS_CPU_INFORM_C1) {
		return SWS_INFORM_CLEAN;
	}
	if (raw < SWS_CPU_INFORM_NUM) {
		return SWS_INFORM_STALE_HINT;
	}
	if (raw == SWS_CPU_INFORM_PSCI_C2) {
		return SWS_INFORM_PSCI_C2;
	}
	return SWS_INFORM_UNKNOWN;
}

static inline bool
sws_cpu_inform_may_clear(uint32_t raw, bool allow_psci_c2)
{
	enum sws_inform_class ic = sws_classify_cpu_inform(raw);
	if (ic == SWS_INFORM_STALE_HINT) {
		return true;
	}
	if (ic == SWS_INFORM_PSCI_C2) {
		return allow_psci_c2;
	}
	return false;
}

/* Classify raw 64-bit x0 returned from PSCI CPU_SUSPEND (SMC64 0xC4000001). Never masks non-PSCI values (e.g.
 * 0xC0220000 observed on S9 cpu5) or unexpected upper-32-bit garbage as success. */
enum sws_psci_rc_class {
	SWS_PSCI_RC_OK = 0,             /* exact 0: early wakeup / aborted suspend without power-down */
	SWS_PSCI_RC_STD_ERR,            /* standard PSCI error -1..-9 (sign- or zero-extended 32-bit) */
	SWS_PSCI_RC_NON_PSCI            /* vendor/unexpected value (e.g. 0xC0220000) or non-zero upper 32 bits */
};

static inline enum sws_psci_rc_class
sws_classify_psci_suspend_rc(uint64_t raw_x0)
{
	if (raw_x0 == 0ULL) {
		return SWS_PSCI_RC_OK;
	}
	uint32_t hi = (uint32_t)(raw_x0 >> 32);
	int32_t lo = (int32_t)(uint32_t)raw_x0;
	if ((hi == 0u || hi == 0xffffffffu) && lo <= -1 && lo >= -9) {
		return SWS_PSCI_RC_STD_ERR;
	}
	return SWS_PSCI_RC_NON_PSCI;
}

/* Bounded residency watchdog windows (milliseconds) and self-check refusal bitmask. */
#define SWS_C2_UNTIMED_PROBE_MS 5000u           /* untimed (E -1) c2 entry -> soft SIGPnop probe after 5 s */
#define SWS_C2_TIMED_GRACE_MS   1000u           /* timed c2 entry -> soft probe 1 s past core-0 broadcast deadline */
#define SWS_C2_STUCK_GRACE_MS   2000u           /* grace after probe IPI before tripping overdue/stuck detector */
#define SWS_C2_REFUSE_IDS       (1u << 0)
#define SWS_C2_REFUSE_HANDLER   (1u << 1)
#define SWS_C2_REFUSE_PMU_STAT  (1u << 2)
#define SWS_C2_REFUSE_INFORM    (1u << 3)

enum sws_wd_state { SWS_WD_IDLE = 0, SWS_WD_PROBING, SWS_WD_STUCK };
enum sws_wd_action { SWS_WD_NONE = 0, SWS_WD_PROBE_IPI, SWS_WD_STUCK_TRIP, SWS_WD_RECOVER_CPU_ON };

/* Idle target residencies from the S9 DT (microseconds). */
#define SWS_RESIDENCY_A55_US    2000u
#define SWS_RESIDENCY_M3_US     3500u
#define SWS_RESIDENCY_CPD_US    10000u

/* ---- Wake sources (ALIVE GPIO read-only DAT + GIC-400 INTIDs = SPI + 32) ---------------------------------------- */
#define SWS_ALIVE_PA            0x14050000u
#define SWS_ALIVE_SIZE          0x1000u
#define SWS_GPA0_DAT            0x24u
#define SWS_GPA2_DAT            0x64u
#define SWS_PIN_POWER_GPA2      (1u << 4)       /* GPA2-4: active low (EINT20, SPI 56) */
#define SWS_PIN_BIXBY_GPA0      (1u << 6)       /* GPA0-6: active low (EINT6, SPI 42) */
#define SWS_PIN_PMIC_GPA0       (1u << 1)       /* GPA0-1: active low (EINT1, SPI 37, S2MPS18 PMIC/RTC IRQ) */

#define SWS_INTID_RTC_ALARM     63u             /* SoC RTC alarm (SPI 31) */
#define SWS_INTID_PMIC          69u             /* S2MPS18 PMIC / RTC IRQ (EINT1, SPI 37) */
#define SWS_INTID_BIXBY         74u             /* Bixby / Home key (EINT6, SPI 42) */
#define SWS_INTID_WLAN_WAKE     75u             /* WLAN_HOST_WAKE GPA0-7 (EINT7, SPI 43) */
#define SWS_INTID_POWER         88u             /* Power key GPA2-4 (EINT20, SPI 56) */
#define SWS_INTID_PCIE_WAKE     94u             /* PCIE_WAKE GPA3-2 (EINT26, SPI 62) */
#define SWS_INTID_MODEM_IPC     101u            /* Shannon mcu_ipc mailbox (SPI 69) */
#define SWS_INTID_MODEM_ACTIVE  106u            /* CP_ACTIVE (SPI 74) */
#define SWS_INTID_PCIE_RC       285u            /* PCIe0 RC (SPI 253) */
#define SWS_INTID_MODEM_FAIL    472u            /* CP_FAIL (SPI 440) */
#define SWS_INTID_MCT_G0        498u            /* MCT global comparator 0 (SPI 466) */

/* Wake-SPI summary bits for sws_decode_wake_reason() */
#define SWS_WSPI_POWER          (1u << 0)
#define SWS_WSPI_BIXBY          (1u << 1)
#define SWS_WSPI_PMIC           (1u << 2)
#define SWS_WSPI_SOC_RTC        (1u << 3)
#define SWS_WSPI_WLAN           (1u << 4)
#define SWS_WSPI_MODEM          (1u << 5)
#define SWS_WSPI_MCT            (1u << 6)

enum sws_wake_reason {
	SWS_WAKE_NONE = 0,
	SWS_WAKE_POWER_KEY,
	SWS_WAKE_BIXBY_KEY,
	SWS_WAKE_PMIC_RTC,
	SWS_WAKE_SOC_RTC,
	SWS_WAKE_WLAN,
	SWS_WAKE_MODEM,
	SWS_WAKE_MCT,
	SWS_WAKE_AUTO_TIMER,
	SWS_WAKE_COUNT
};

static inline bool
sws_is_wake_intid(uint32_t intid)
{
	switch (intid) {
	case SWS_INTID_POWER:
		return true;
	case SWS_INTID_RTC_ALARM: case SWS_INTID_PMIC: case SWS_INTID_BIXBY:
	case SWS_INTID_WLAN_WAKE: case SWS_INTID_PCIE_WAKE: case SWS_INTID_MODEM_IPC:
	case SWS_INTID_MODEM_ACTIVE: case SWS_INTID_PCIE_RC: case SWS_INTID_MODEM_FAIL:
	case SWS_INTID_MCT_G0:
		return true;
	default:
		return false;
	}
}

static inline uint32_t
sws_intid_to_wspi_bit(uint32_t intid)
{
	switch (intid) {
	case SWS_INTID_POWER:           return SWS_WSPI_POWER;
	case SWS_INTID_BIXBY:           return SWS_WSPI_BIXBY;
	case SWS_INTID_PMIC:            return SWS_WSPI_PMIC;
	case SWS_INTID_RTC_ALARM:       return SWS_WSPI_SOC_RTC;
	case SWS_INTID_WLAN_WAKE:
	case SWS_INTID_PCIE_WAKE:
	case SWS_INTID_PCIE_RC:         return SWS_WSPI_WLAN;
	case SWS_INTID_MODEM_IPC:
	case SWS_INTID_MODEM_ACTIVE:
	case SWS_INTID_MODEM_FAIL:      return SWS_WSPI_MODEM;
	case SWS_INTID_MCT_G0:          return SWS_WSPI_MCT;
	default:                        return 0u;
	}
}

/*
 * Decode wake sources in priority order: physical user keys first, then PMIC/SoC RTC, then radio/MCT, then
 * unattended auto-wake timer. gpa0_dat/gpa2_dat are raw ALIVE DAT reads (active-low pins).
 */
static inline enum sws_wake_reason
sws_decode_wake_reason(uint32_t gpa0_dat, uint32_t gpa2_dat, uint32_t wake_spi_mask, bool auto_timer_expired)
{
	if ((gpa2_dat & SWS_PIN_POWER_GPA2) == 0u || (wake_spi_mask & SWS_WSPI_POWER) != 0u) {
		return SWS_WAKE_POWER_KEY;
	}
	if ((gpa0_dat & SWS_PIN_BIXBY_GPA0) == 0u || (wake_spi_mask & SWS_WSPI_BIXBY) != 0u) {
		return SWS_WAKE_BIXBY_KEY;
	}
	if ((gpa0_dat & SWS_PIN_PMIC_GPA0) == 0u || (wake_spi_mask & SWS_WSPI_PMIC) != 0u) {
		return SWS_WAKE_PMIC_RTC;
	}
	if ((wake_spi_mask & SWS_WSPI_SOC_RTC) != 0u) {
		return SWS_WAKE_SOC_RTC;
	}
	if ((wake_spi_mask & SWS_WSPI_WLAN) != 0u) {
		return SWS_WAKE_WLAN;
	}
	if ((wake_spi_mask & SWS_WSPI_MODEM) != 0u) {
		return SWS_WAKE_MODEM;
	}
	if ((wake_spi_mask & SWS_WSPI_MCT) != 0u) {
		return SWS_WAKE_MCT;
	}
	if (auto_timer_expired) {
		return SWS_WAKE_AUTO_TIMER;
	}
	return SWS_WAKE_NONE;
}

static inline const char *
sws_wake_reason_name(enum sws_wake_reason r)
{
	static const char *const names[SWS_WAKE_COUNT] = {
		"none", "power-key", "bixby-key", "pmic-rtc", "soc-rtc",
		"wlan", "modem", "mct", "auto-timer"
	};
	return (unsigned int)r < (unsigned int)SWS_WAKE_COUNT ? names[r] : "unknown";
}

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
	SWS_PHASE_SEC_WAKE
};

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
	uint8_t c2_selfcheck_refused[SWS_MAX_CPUS], c2_in_untimed[SWS_MAX_CPUS];
	uint64_t c2_enter_ms[SWS_MAX_CPUS], c2_deadline_ms[SWS_MAX_CPUS], c2_probe_ms[SWS_MAX_CPUS];
	enum sws_wd_state c2_wd[SWS_MAX_CPUS];
	uint64_t wake_abstime, sleep_hwclock, abstime_offset;
	uint64_t cycles, c2_entries, cpd_entries;
	uint64_t c2_stuck_count, c2_probe_count, c2_recover_attempts, c2_recover_ok;
	uint64_t c2_refuse_check, c2_refuse_limit, c2_refuse_tripped;
	uint64_t sec_cpuoff_ok, sec_cpuoff_fallback, order_errors;
	enum sws_wake_reason last_wake;
	uint64_t wake_counts[SWS_WAKE_COUNT];
};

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
		m->order_errors++;
		return -1;
	}
	if (offline) {
		if (m->cpu[cpu] != SWS_CPU_ONLINE) {
			m->order_errors++;
			return -1;
		}
		m->cpu[cpu] = SWS_CPU_M3OFF;
	} else {
		if (m->cpu[cpu] != SWS_CPU_M3OFF) {
			m->order_errors++;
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
 * Stage A: decide and enter core c2 or M3 cluster power-down (CPD), tracking watchdog entry timestamps.
 * Returns the PSCI power_state to issue (SWS_PSCI_STATE_C2 or SWS_PSCI_STATE_CPD), or 0 for plain WFI.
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
	m->cpu[cpu] = SWS_CPU_C2;
	m->c2_entries++;
	m->c2_cpu_entries[cpu]++;
	m->c2_in_untimed[cpu] = untimed ? 1u : 0u;
	m->c2_enter_ms[cpu] = now_ms;
	m->c2_deadline_ms[cpu] = deadline_ms;
	m->c2_wd[cpu] = SWS_WD_IDLE;

	/* Stage A2: M3 cluster power-down only on cluster 1 when all 4 M3s are in c2/m3off and residency >= 10 ms. */
	if (cpu >= SWS_M3_FIRST && m->ncpus == SWS_MAX_CPUS && sws_cpd_allowed(m->mode) &&
	    pred_us >= SWS_RESIDENCY_CPD_US && !m->cpd_active) {
		bool all_m3_down = true;
		for (uint32_t c = SWS_M3_FIRST; c < SWS_MAX_CPUS; c++) {
			if (m->cpu[c] != SWS_CPU_C2 && m->cpu[c] != SWS_CPU_M3OFF) {
				all_m3_down = false;
				break;
			}
		}
		if (all_m3_down) {
			m->cpu[cpu] = SWS_CPU_CPD;
			m->cpd_active = true;
			m->cpd_entries++;
			return SWS_PSCI_STATE_CPD;
		}
	}
	return SWS_PSCI_STATE_C2;
}

static inline uint32_t
sws_idle_enter(struct sws_machine *m, uint32_t cpu, uint32_t pred_us, uint32_t last_idle_us)
{
	return sws_idle_enter_timed(m, cpu, pred_us, last_idle_us, 0ULL, false, 0ULL);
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
		m->order_errors++;
		return -1;
	}
	if (m->cpu[cpu] != SWS_CPU_C2 && m->cpu[cpu] != SWS_CPU_CPD) {
		m->order_errors++;
		return -1;
	}
	if (m->c2_wd[cpu] == SWS_WD_STUCK) {
		m->c2_recover_ok++;
	}
	m->c2_wd[cpu] = SWS_WD_IDLE;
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
		m->order_errors++;
		return -1;
	}
	for (uint32_t c = 1u; c < m->ncpus; c++) {
		if (m->c2_wd[c] == SWS_WD_STUCK) {
			m->order_errors++;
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
		m->order_errors++;
		return -1;
	}
	if (m->cpu[cpu] == SWS_CPU_M3OFF || m->cpu[cpu] != SWS_CPU_ONLINE) {
		m->order_errors++;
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
		m->order_errors++;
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
		m->order_errors++;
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
		m->order_errors++;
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
		m->order_errors++;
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
		m->order_errors++;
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
		m->order_errors++;
		return -1;
	}
	m->saved_mask &= ~SWS_RES_CONSOLE;
	m->phase = SWS_PHASE_CONSOLE_ON;
	return 0;
}

static inline int
sws_wake_secondary(struct sws_machine *m, uint32_t cpu)
{
	if (cpu == SWS_BOOT_CPU || cpu >= m->ncpus ||
	    (m->phase != SWS_PHASE_CONSOLE_ON && m->phase != SWS_PHASE_SEC_WAKE) ||
	    m->saved_mask != (SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS)) {
		m->order_errors++;
		return -1;
	}
	if (m->cpu[cpu] != SWS_CPU_PARKED_WFE && m->cpu[cpu] != SWS_CPU_OFF_PSCI) {
		m->order_errors++;
		return -1;
	}
	m->phase = SWS_PHASE_SEC_WAKE;
	m->cpu[cpu] = SWS_CPU_ONLINE;
	return 0;
}

static inline int
sws_finish_resume(struct sws_machine *m)
{
	if ((m->phase != SWS_PHASE_CONSOLE_ON && m->phase != SWS_PHASE_SEC_WAKE) ||
	    m->saved_mask != (SWS_RES_C2_BLOCK | SWS_RES_SEC_CPUS) ||
	    m->cpu[SWS_BOOT_CPU] != SWS_CPU_ONLINE) {
		m->order_errors++;
		return -1;
	}
	for (uint32_t c = 1u; c < m->ncpus; c++) {
		if (m->cpu[c] != SWS_CPU_ONLINE && m->cpu[c] != SWS_CPU_M3OFF) {
			m->order_errors++;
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
