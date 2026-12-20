/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sweet_suspend_hw.h: Galaxy S9 (STARLTE, Exynos 9810) CPU idle and system suspend-to-idle hardware facts,
 * boot-arg gating, PSCI return / DENIED classification and backoff, M3 CPD entry decision, wake-source decoding,
 * and persistent warm-reset breadcrumb / PMU RST_STAT decoding. Plain C (also valid C++), no kernel headers.
 *
 * Included by hakios.sweet_suspend.h (both copied to osfmk/arm64/ by profiles/ios-27.copy) and exercised on a host
 * by tools/sweet_suspend_test.c (tools/sweet-suspend-test.sh).
 *
 * Hardware facts (Exynos 9810 DT /psci 0.1 IDs, power_state layout, ALIVE GPIO pins, GIC-400 SPI numbers, PMU
 * RST_STAT +0x404 / INFORM2 +0x808 / INFORM3 +0x80C / CPU_INFORM +0x860..+0x87C) are documented in
 * notes/scion/suspend-1216.md. Everything is gated off by default (sweetsleep=0).
 */
#ifndef HAKIOS_SWEET_SUSPEND_HW_H
#define HAKIOS_SWEET_SUSPEND_HW_H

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
#define SWS_F_WAKE_USB          (1u << 7)       /* s2idle: new USB controller events (console input, an attach) wake */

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

static inline bool
sws_usb_wake_wanted(uint32_t sweetsleep)
{
	return (sweetsleep & (SWS_F_S2IDLE | SWS_F_WAKE_USB)) == (SWS_F_S2IDLE | SWS_F_WAKE_USB);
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

/* Exynos 9810 PMU offsets (base 0x14060000) and APM mailbox for CPD. */
#define SWS_PMU_PA              0x14060000u
#define SWS_PMU_SIZE            0x8000u
#define SWS_PMU_RST_STAT        0x0404u         /* last hardware/SW reset cause (wdt_exynos.c, sec_debug) */
#define SWS_PMU_INFORM2         0x0808u         /* reboot flag (0x12345678 = reset) */
#define SWS_PMU_INFORM3         0x080Cu         /* reboot target (0x12345674 = recovery, 0x12345670 = normal) */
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

/* ---- Stage A PSCI CPU_SUSPEND return classification, DENIED class & backoff ------------------------------------- */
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

#define SWS_C2_DENIED_MAX_US        5000u       /* fast non-reset return <= 5 ms with live core => harmless DENIED */
#define SWS_C2_DENY_BACKOFF_BASE_MS 10u         /* initial per-core c2 backoff after 1st consecutive denial */
#define SWS_C2_DENY_BACKOFF_MAX_MS  1000u       /* cap on exponential backoff */

/* Operational outcome when PSCI CPU_SUSPEND returns without resetting the core. */
enum sws_c2_ret_class {
	SWS_C2_RET_OK = 0,              /* raw_x0 == 0: early wakeup, normal return */
	SWS_C2_RET_DENIED,              /* fast (<= 5 ms) non-zero x0 with live core: harmless EL3 denial, WFI + backoff */
	SWS_C2_RET_FAIL                 /* real failure: slow/hung return or core/PMU status not live */
};

static inline enum sws_c2_ret_class
sws_classify_c2_return(uint64_t raw_x0, uint64_t elapsed_us, bool core_alive)
{
	if (raw_x0 == 0ULL) {
		return SWS_C2_RET_OK;
	}
	if (core_alive && elapsed_us <= (uint64_t)SWS_C2_DENIED_MAX_US) {
		return SWS_C2_RET_DENIED;
	}
	return SWS_C2_RET_FAIL;
}

static inline uint32_t
sws_c2_denied_backoff_ms(uint32_t consec_denied)
{
	if (consec_denied == 0u) {
		return 0u;
	}
	uint32_t shift = consec_denied - 1u;
	if (shift > 10u) {
		shift = 10u;
	}
	uint32_t ms = SWS_C2_DENY_BACKOFF_BASE_MS << shift;
	return ms > SWS_C2_DENY_BACKOFF_MAX_MS ? SWS_C2_DENY_BACKOFF_MAX_MS : ms;
}

/* ---- Stage A residency, CPD decision & bounded watchdog constants ----------------------------------------------- */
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

/* M3 cluster power-down (CPD) decision and explicit rejection reasons. */
enum sws_cpd_reject {
	SWS_CPD_OK = 0,                 /* all 4 M3s in c2/m3off and entering + sibling remaining >= 10 ms */
	SWS_CPD_R_OFF,                  /* CPD disabled or APM mailbox unavailable */
	SWS_CPD_R_ACTIVE,               /* CPD already active */
	SWS_CPD_R_SIBLING_ON,           /* at least one non-m3off M3 is still online (not in c2) */
	SWS_CPD_R_SHORT,                /* entering M3 pred_us < 10000 us */
	SWS_CPD_R_SIBLING_SHORT         /* an already-sleeping sibling M3 has remaining residency < 10000 us */
};

static inline enum sws_cpd_reject
sws_cpd_decide(bool cpd_on, bool cpd_active, uint32_t m3_down_or_off_mask,
    uint32_t pred_us, uint32_t min_sib_rem_us)
{
	if (!cpd_on) {
		return SWS_CPD_R_OFF;
	}
	if (cpd_active) {
		return SWS_CPD_R_ACTIVE;
	}
	if ((m3_down_or_off_mask & 0xfu) != 0xfu) {
		return SWS_CPD_R_SIBLING_ON;
	}
	if (pred_us < SWS_RESIDENCY_CPD_US) {
		return SWS_CPD_R_SHORT;
	}
	if (min_sib_rem_us < SWS_RESIDENCY_CPD_US) {
		return SWS_CPD_R_SIBLING_SHORT;
	}
	return SWS_CPD_OK;
}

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

#define SWS_WSPI_POWER          (1u << 0)
#define SWS_WSPI_BIXBY          (1u << 1)
#define SWS_WSPI_PMIC           (1u << 2)
#define SWS_WSPI_SOC_RTC        (1u << 3)
#define SWS_WSPI_WLAN           (1u << 4)
#define SWS_WSPI_MODEM          (1u << 5)
#define SWS_WSPI_MCT            (1u << 6)
#define SWS_WSPI_USB            (1u << 7)       /* not a GIC SPI: new DWC3 events (sws_usb_events_new) */

/*
 * USB as a wake source (SWS_F_WAKE_USB). The DWC3 at 0x10C00000 (drivers/usb/hakios.dwc3.c) is polled by the gadget's
 * thread, not by its interrupt, and that thread does not run asleep: the controller still takes the host's OUT data
 * into the queued TRB and adds its event to event buffer 0, so GEVNTCOUNT (+0xC40C, bytes, [15:2]) only grows while
 * the phone sleeps. The wait loop compares it with the value at entry. Reads only: nothing is written to the
 * controller. An all-ones read (the block not clocked) never counts as an event.
 */
#define SWS_DWC3_PA             0x10C00000u
#define SWS_DWC3_SIZE           0x10000u
#define SWS_DWC3_GEVNTCOUNT     0xc40cu
#define SWS_DWC3_COUNT_MASK     0xfffcu

static inline bool
sws_usb_events_new(uint32_t at_entry, uint32_t now)
{
	if (at_entry == 0xffffffffu || now == 0xffffffffu) {
		return false;
	}
	return (now & SWS_DWC3_COUNT_MASK) > (at_entry & SWS_DWC3_COUNT_MASK);
}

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
	SWS_WAKE_USB,                   /* after the timer in the numbering: breadcrumbs keep their values */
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

/* Decode wake sources in priority order: physical keys -> PMIC/SoC RTC -> radio/MCT -> USB -> auto-wake timer. */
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
	if ((wake_spi_mask & SWS_WSPI_USB) != 0u) {
		return SWS_WAKE_USB;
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
		"wlan", "modem", "mct", "auto-timer", "usb"
	};
	return (unsigned int)r < (unsigned int)SWS_WAKE_COUNT ? names[r] : "unknown";
}

/* ---- Persistent warm-reset Stage B breadcrumb (non-secure reserved RAM 0x9105f000) & PMU RST_STAT --------------- */
/*
 * Physical page 0x9105f000 sits in Scion's own reserved window 0x90000000..0x92000000 (excluded from XNU extra_ram
 * by tools/ios27/adt-extra-ram.py, above fastboot DMA < 0x91050000 and below WARM_AREA_PA 0x91060000). Mapped via
 * ml_io_map() (uncached Device memory) and accessed strictly as aligned 32-bit words; survives warm resets so a
 * silent death during console-suspended sleep is reported at the next boot. Never touches PARAM, EFS, or RPMB.
 */
#define SWS_BREADCRUMB_PA       0x9105f000u
#define SWS_BREADCRUMB_MAGIC    0x31425753u     /* "SWB1" little-endian */
#define SWS_BREADCRUMB_VER      1u
#define SWS_BREADCRUMB_WORDS    16u             /* 64 bytes, all uint32_t (aligned Device-memory safe) */

/* Exynos 9810 PMU RST_STAT (+0x404) bits (facts from sec_debug_reset_reason.c and xnuloader/wdt_exynos.c). */
#define SWS_RST_PINRESET        (1u << 16)
#define SWS_RST_CHUB_WDT        (1u << 19)
#define SWS_RST_APM_WDT         (1u << 20)
#define SWS_RST_APM_SYS         (1u << 21)
#define SWS_RST_VTS_WDT         (1u << 22)
#define SWS_RST_CL1_WDT         (1u << 23)
#define SWS_RST_CL0_WDT         (1u << 24)
#define SWS_RST_AUD_WDT         (1u << 25)
#define SWS_RST_SSS_WDT         (1u << 26)
#define SWS_RST_WRESET          (1u << 28)
#define SWS_RST_SWRESET         (1u << 29)

enum sws_bc_step {
	SWS_BC_NONE = 0,
	SWS_BC_INIT,
	SWS_BC_PRE_SLEEP,
	SWS_BC_HALT_SEC,
	SWS_BC_QUIESCE_SEC,
	SWS_BC_CONSOLE_OFF,
	SWS_BC_QUIESCE_BOOT,
	SWS_BC_GIC_SAVE,
	SWS_BC_WFI_ENTER,
	SWS_BC_WFI_TICK,
	SWS_BC_WFI_EXIT,
	SWS_BC_GIC_RESTORE,
	SWS_BC_WAKE_BOOT,
	SWS_BC_BOOT_ACTIVE,
	SWS_BC_CONSOLE_ON,
	SWS_BC_KICK_SEC,
	SWS_BC_SEC_BACK,
	SWS_BC_FINISH_RESUME,
	SWS_BC_STEP_COUNT
};

struct sws_breadcrumb {
	uint32_t magic;
	uint32_t version;
	uint32_t seq;
	uint32_t boot_seq;
	uint32_t mode;
	uint32_t cycle;
	uint32_t step;
	uint32_t phase;
	uint32_t cpu;
	uint32_t saved_mask;
	uint32_t wake_reason;
	uint32_t order_err;
	uint32_t err_info;              /* (last_err_op << 16) | (last_err_phase << 8) | last_err_cpu */
	uint32_t cnt_lo;
	uint32_t cnt_hi;
	uint32_t csum;
};

static inline uint32_t
sws_bc_mix32(uint32_t h, uint32_t v)
{
	for (unsigned int i = 0u; i < 4u; i++) {
		h ^= (v >> (i * 8u)) & 0xffu;
		h *= 16777619u;
	}
	return h;
}

static inline uint32_t
sws_breadcrumb_checksum(const struct sws_breadcrumb *b)
{
	uint32_t h = 2166136261u;
	h = sws_bc_mix32(h, b->magic);
	h = sws_bc_mix32(h, b->version);
	h = sws_bc_mix32(h, b->seq);
	h = sws_bc_mix32(h, b->boot_seq);
	h = sws_bc_mix32(h, b->mode);
	h = sws_bc_mix32(h, b->cycle);
	h = sws_bc_mix32(h, b->step);
	h = sws_bc_mix32(h, b->phase);
	h = sws_bc_mix32(h, b->cpu);
	h = sws_bc_mix32(h, b->saved_mask);
	h = sws_bc_mix32(h, b->wake_reason);
	h = sws_bc_mix32(h, b->order_err);
	h = sws_bc_mix32(h, b->err_info);
	h = sws_bc_mix32(h, b->cnt_lo);
	h = sws_bc_mix32(h, b->cnt_hi);
	return h;
}

static inline void
sws_breadcrumb_seal(struct sws_breadcrumb *b)
{
	b->magic = SWS_BREADCRUMB_MAGIC;
	b->version = SWS_BREADCRUMB_VER;
	b->csum = sws_breadcrumb_checksum(b);
}

static inline bool
sws_breadcrumb_valid(const struct sws_breadcrumb *b)
{
	return b->magic == SWS_BREADCRUMB_MAGIC &&
	    b->version == SWS_BREADCRUMB_VER &&
	    b->step < (uint32_t)SWS_BC_STEP_COUNT &&
	    b->csum == sws_breadcrumb_checksum(b);
}

static inline const char *
sws_bc_step_name(enum sws_bc_step s)
{
	static const char *const names[SWS_BC_STEP_COUNT] = {
		"none", "init", "pre-sleep", "halt-sec", "quiesce-sec", "console-off",
		"quiesce-boot", "gic-save", "wfi-enter", "wfi-tick", "wfi-exit",
		"gic-restore", "wake-boot", "boot-active", "console-on",
		"kick-sec", "sec-back", "finish-resume"
	};
	return (unsigned int)s < (unsigned int)SWS_BC_STEP_COUNT ? names[s] : "unknown";
}

static inline const char *
sws_rst_stat_name(uint32_t rst_stat)
{
	if (rst_stat == 0u) { return "none"; }
	if ((rst_stat & SWS_RST_CL0_WDT) != 0u) { return "CL0_WDT"; }
	if ((rst_stat & SWS_RST_CL1_WDT) != 0u) { return "CL1_WDT"; }
	if ((rst_stat & SWS_RST_APM_WDT) != 0u) { return "APM_WDT"; }
	if ((rst_stat & SWS_RST_CHUB_WDT) != 0u) { return "CHUB_WDT"; }
	if ((rst_stat & SWS_RST_VTS_WDT) != 0u) { return "VTS_WDT"; }
	if ((rst_stat & SWS_RST_AUD_WDT) != 0u) { return "AUD_WDT"; }
	if ((rst_stat & SWS_RST_SSS_WDT) != 0u) { return "SSS_WDT"; }
	if ((rst_stat & SWS_RST_APM_SYS) != 0u) { return "APM_SYS"; }
	if ((rst_stat & SWS_RST_SWRESET) != 0u) { return "SWRESET"; }
	if ((rst_stat & SWS_RST_WRESET) != 0u) { return "WRESET"; }
	if ((rst_stat & SWS_RST_PINRESET) != 0u) { return "PINRESET"; }
	if ((rst_stat & 0xff00u) != 0u) { return "WARMRSTREQ"; }
	if ((rst_stat & 0x00ffu) != 0u) { return "DBGRSTREQ"; }
	return "other";
}

#endif /* HAKIOS_SWEET_SUSPEND_HW_H */
