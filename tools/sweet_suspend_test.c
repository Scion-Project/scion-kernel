/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/sweet_suspend_test.c: host model and property test of drivers/power/exynos/hakios.sweet_suspend.h
 * (run by tools/sweet-suspend-test.sh under ASan/UBSan plus broken-variant checks).
 *
 * Tests:
 *   1. sweetsleep= bitmask gating (default off, Stage A never enables system sleep, core 0 never enters c2/CPD).
 *   2. Exynos 9810 PSCI power_state packing and ALIVE GPIO / GIC wake-source decoding & priority.
 *   3. Stage A core c2 and M3 cluster power-down (CPD) residency, cluster-1-only, and all-4-M3 invariants.
 *   4. 32-bit bank-0 trampoline routing, ALIVE CPU_INFORM classification, self-check refusals, and sweetc2max caps.
 *   5. Bounded residency watchdog (overdue timed and untimed E -1 cores, global trip, safe PMU==0 CPU_ON recovery).
 *   6. Stage B s2idle save/restore strict LIFO ordering (including deliberate out-of-order rejection tests).
 *   7. m3off=2 composition, PSCI CPU_OFF fallback to WFE-park, and mach_absolute_time pause across long sleeps.
 *   8. Randomized multi-seed state-machine model over interleaved Stage A, self-check/watchdog, m3off, and Stage B.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/power/exynos/hakios.sweet_suspend.h"

static int fails;
#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		fails++; \
		fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
		fprintf(stderr, __VA_ARGS__); \
		fputc('\n', stderr); \
	} \
} while (0)

static uint64_t rng = 0x51a7c0ffee123457ULL;
static uint64_t
rnd(uint64_t n)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return rng % n;
}

static void
test_boot_arg_gating(void)
{
	/* Default off (sweetsleep=0): nothing enabled. */
	CHECK(!sws_system_sleep_allowed(SWS_OFF), "sweetsleep=0 must disable system sleep");
	CHECK(sws_idle_cpu_mask(SWS_OFF) == 0u, "sweetsleep=0 must have empty c2 mask");
	CHECK(!sws_cpd_allowed(SWS_OFF), "sweetsleep=0 must disable CPD");
	CHECK(!sws_sec_cpu_off_wanted(SWS_OFF), "sweetsleep=0 must disable CPU_OFF");
	CHECK(!sws_psci_probe_wanted(SWS_OFF), "sweetsleep=0 must disable PSCI probe");
	CHECK(sws_auto_wake_secs(SWS_OFF) == 0u, "sweetsleep=0 must disable auto-wake");

	/* Stage A flags alone must NEVER enable system sleep. */
	uint32_t stage_a_all = SWS_F_PSCI_PROBE | SWS_F_IDLE_A55 | SWS_F_IDLE_M3 | SWS_F_CPD_M3 | SWS_F_SEC_CPU_OFF | SWS_F_AUTO_WAKE;
	CHECK(!sws_system_sleep_allowed(stage_a_all), "Stage A flags without SWS_F_S2IDLE must not enable system sleep");
	CHECK(!sws_sec_cpu_off_wanted(stage_a_all), "SWS_F_SEC_CPU_OFF without SWS_F_S2IDLE must be off");
	CHECK(sws_auto_wake_secs(stage_a_all) == 0u, "SWS_F_AUTO_WAKE without SWS_F_S2IDLE must return 0");

	/* Stage A masks: core 0 is NEVER in sws_idle_cpu_mask. */
	CHECK(sws_idle_cpu_mask(SWS_F_IDLE_A55) == 0x0eu, "A55 mask got 0x%x want 0x0e", sws_idle_cpu_mask(SWS_F_IDLE_A55));
	CHECK(sws_idle_cpu_mask(SWS_F_IDLE_M3) == 0xf0u, "M3 mask got 0x%x want 0xf0", sws_idle_cpu_mask(SWS_F_IDLE_M3));
	CHECK(sws_idle_cpu_mask(SWS_F_IDLE_A55 | SWS_F_IDLE_M3) == 0xfeu, "combined mask want 0xfe");
	for (uint32_t m = 0; m <= 0xffu; m++) {
		CHECK((sws_idle_cpu_mask(m) & 1u) == 0u, "core 0 appeared in idle mask for mode 0x%x", m);
	}

	/* CPD requires both IDLE_M3 and CPD_M3. */
	CHECK(!sws_cpd_allowed(SWS_F_CPD_M3), "CPD without IDLE_M3 must be refused");
	CHECK(!sws_cpd_allowed(SWS_F_IDLE_M3), "CPD without CPD_M3 must be refused");
	CHECK(sws_cpd_allowed(SWS_F_IDLE_M3 | SWS_F_CPD_M3), "CPD with IDLE_M3|CPD_M3 must be allowed");

	/* Stage B s2idle and auto-wake encoding. */
	CHECK(sws_system_sleep_allowed(SWS_F_S2IDLE), "sweetsleep=1 must allow Stage B s2idle");
	CHECK(sws_sec_cpu_off_wanted(SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF), "S2IDLE|SEC_CPU_OFF must enable CPU_OFF");
	CHECK(sws_auto_wake_secs(SWS_F_S2IDLE | SWS_F_AUTO_WAKE) == SWS_WAKE_SEC_DEFAULT,
	    "auto-wake default must be %u s", SWS_WAKE_SEC_DEFAULT);
	CHECK(sws_auto_wake_secs(SWS_F_S2IDLE | SWS_F_AUTO_WAKE | (42u << SWS_WAKE_SEC_SHIFT)) == 42u,
	    "explicit 42 s auto-wake failed");
}

static void
test_psci_and_wake_sources(void)
{
	/* Exynos 9810 PSCI 0.2 power_state bit packing. */
	CHECK(sws_psci_pack_state(0, 1, 0) == SWS_PSCI_STATE_C2, "C2 pack mismatch: 0x%x", sws_psci_pack_state(0, 1, 0));
	CHECK(sws_psci_pack_state(0, 0, 1) == SWS_PSCI_STATE_CPD, "CPD pack mismatch: 0x%x", sws_psci_pack_state(0, 0, 1));
	CHECK(sws_psci_pack_state(1, 0, 0) == SWS_PSCI_STATE_SICD, "SICD pack mismatch: 0x%x", sws_psci_pack_state(1, 0, 0));
	CHECK(sws_psci_pack_state(0, 0, 3) == SWS_PSCI_STATE_SLEEP, "SLEEP pack mismatch: 0x%x", sws_psci_pack_state(0, 0, 3));

	/* 32-bit EL3 entry PA routing: bank-1 (>= 4 GiB) MUST route through bank-0 trampoline. */
	CHECK(sws_psci_entry_pa(0ULL, SWS_SMP_TRAMPOLINE_PA) == 0ULL, "zero symbol PA must return 0");
	CHECK(sws_psci_entry_pa(0x80200000ULL, SWS_SMP_TRAMPOLINE_PA) == 0x80200000ULL, "bank-0 PA should pass through");
	CHECK(sws_psci_entry_pa(0x881580000ULL, SWS_SMP_TRAMPOLINE_PA) == (uint64_t)SWS_SMP_TRAMPOLINE_PA,
	    "bank-1 PA 0x881580000 must route through 32-bit trampoline 0x8fffe000");
	CHECK(sws_psci_entry_pa(0x881580000ULL, 0u) == 0ULL, "bank-1 PA without trampoline must fail closed (0)");

	/* ALIVE PMU CPU_INFORM classification: 0 clean, 1..6 stale hint, 0x10000 opt-in PSCI_C2, else unknown. */
	CHECK(sws_classify_cpu_inform(SWS_CPU_INFORM_C1) == SWS_INFORM_CLEAN, "0 must classify as CLEAN");
	CHECK(!sws_cpu_inform_may_clear(SWS_CPU_INFORM_C1, true), "CLEAN needs no clear");
	for (uint32_t v = 1u; v < SWS_CPU_INFORM_NUM; v++) {
		CHECK(sws_classify_cpu_inform(v) == SWS_INFORM_STALE_HINT, "hint %u must classify as STALE_HINT", v);
		CHECK(sws_cpu_inform_may_clear(v, false), "hint %u should be clearable by default", v);
	}
	CHECK(sws_classify_cpu_inform(SWS_CPU_INFORM_PSCI_C2) == SWS_INFORM_PSCI_C2,
	    "0x10000 must classify as PSCI_C2");
	CHECK(!sws_cpu_inform_may_clear(SWS_CPU_INFORM_PSCI_C2, false),
	    "0x10000 must NOT be clearable without opt-in flag");
	CHECK(sws_cpu_inform_may_clear(SWS_CPU_INFORM_PSCI_C2, true),
	    "0x10000 should be clearable with opt-in flag");
	static const uint32_t bad_informs[] = {
		SWS_CPU_INFORM_NUM, 8u, 0xffu, 0x1234u, 0xffffu, 0x10001u, 0x20000u, 0xdeadbeefu, 0xffffffffu
	};
	for (size_t i = 0; i < sizeof(bad_informs) / sizeof(bad_informs[0]); i++) {
		CHECK(sws_classify_cpu_inform(bad_informs[i]) == SWS_INFORM_UNKNOWN,
		    "unknown inform 0x%x must classify as UNKNOWN", bad_informs[i]);
		CHECK(!sws_cpu_inform_may_clear(bad_informs[i], true),
		    "unknown inform 0x%x must NEVER be clearable even with opt-in flag", bad_informs[i]);
	}

	/* PSCI CPU_SUSPEND 64-bit x0 classification (cpu5's 0xC0220000 must NEVER classify as OK). */
	CHECK(sws_classify_psci_suspend_rc(0ULL) == SWS_PSCI_RC_OK, "0 must classify as PSCI_RC_OK");
	for (int32_t e = -1; e >= -9; e--) {
		CHECK(sws_classify_psci_suspend_rc((uint64_t)(uint32_t)e) == SWS_PSCI_RC_STD_ERR,
		    "zero-extended PSCI err %d must classify as STD_ERR", e);
		CHECK(sws_classify_psci_suspend_rc((uint64_t)(int64_t)e) == SWS_PSCI_RC_STD_ERR,
		    "sign-extended PSCI err %d must classify as STD_ERR", e);
	}
	static const uint64_t non_psci[] = {
		0x00000000c0220000ULL, 0xffffffffc0220000ULL, 0x0000000100000000ULL,
		0x00000001ffffffffULL, 0x0000000000000001ULL, (uint64_t)(int64_t)-10, 0xdeadbeef00000000ULL
	};
	for (size_t i = 0; i < sizeof(non_psci) / sizeof(non_psci[0]); i++) {
		CHECK(sws_classify_psci_suspend_rc(non_psci[i]) == SWS_PSCI_RC_NON_PSCI,
		    "non-PSCI x0 0x%llx must classify as NON_PSCI", (unsigned long long)non_psci[i]);
	}

	/* Wake INTID allow-list & mapping. */
	static const uint32_t wake_ids[] = {
		SWS_INTID_RTC_ALARM, SWS_INTID_PMIC, SWS_INTID_BIXBY, SWS_INTID_WLAN_WAKE, SWS_INTID_POWER,
		SWS_INTID_PCIE_WAKE, SWS_INTID_MODEM_IPC, SWS_INTID_MODEM_ACTIVE, SWS_INTID_PCIE_RC,
		SWS_INTID_MODEM_FAIL, SWS_INTID_MCT_G0
	};
	for (size_t i = 0; i < sizeof(wake_ids) / sizeof(wake_ids[0]); i++) {
		CHECK(sws_is_wake_intid(wake_ids[i]), "INTID %u must be wake-eligible", wake_ids[i]);
		CHECK(sws_intid_to_wspi_bit(wake_ids[i]) != 0u, "INTID %u must map to a wake SPI bit", wake_ids[i]);
	}
	static const uint32_t non_wake[] = { 0, 1, 27, 32, 50, 281, 282, 283, 300, 511 };
	for (size_t i = 0; i < sizeof(non_wake) / sizeof(non_wake[0]); i++) {
		CHECK(!sws_is_wake_intid(non_wake[i]), "non-wake INTID %u wrongly allowed", non_wake[i]);
		CHECK(sws_intid_to_wspi_bit(non_wake[i]) == 0u, "non-wake INTID %u mapped to non-zero bit", non_wake[i]);
	}

	/* ALIVE GPIO active-low decoding (all high = idle/none). */
	const uint32_t all_high = 0xffu;
	CHECK(sws_decode_wake_reason(all_high, all_high, 0u, false) == SWS_WAKE_NONE, "all pins high must not wake");
	CHECK(sws_decode_wake_reason(all_high, all_high & ~SWS_PIN_POWER_GPA2, 0u, false) == SWS_WAKE_POWER_KEY,
	    "GPA2-4 low must decode as Power key");
	CHECK(sws_decode_wake_reason(all_high & ~SWS_PIN_BIXBY_GPA0, all_high, 0u, false) == SWS_WAKE_BIXBY_KEY,
	    "GPA0-6 low must decode as Bixby key");
	CHECK(sws_decode_wake_reason(all_high & ~SWS_PIN_PMIC_GPA0, all_high, 0u, false) == SWS_WAKE_PMIC_RTC,
	    "GPA0-1 low must decode as PMIC/RTC");
	/* Power key has highest priority even if auto-timer and radio SPIs fire simultaneously. */
	CHECK(sws_decode_wake_reason(all_high & ~SWS_PIN_BIXBY_GPA0, all_high & ~SWS_PIN_POWER_GPA2,
	    SWS_WSPI_WLAN | SWS_WSPI_MODEM, true) == SWS_WAKE_POWER_KEY, "Power key priority violated");
	CHECK(sws_decode_wake_reason(all_high, all_high, SWS_WSPI_SOC_RTC, true) == SWS_WAKE_SOC_RTC, "SoC RTC wake failed");
	CHECK(sws_decode_wake_reason(all_high, all_high, SWS_WSPI_WLAN, true) == SWS_WAKE_WLAN, "WLAN wake failed");
	CHECK(sws_decode_wake_reason(all_high, all_high, SWS_WSPI_MODEM, true) == SWS_WAKE_MODEM, "Modem wake failed");
	CHECK(sws_decode_wake_reason(all_high, all_high, SWS_WSPI_MCT, true) == SWS_WAKE_MCT, "MCT wake failed");
	CHECK(sws_decode_wake_reason(all_high, all_high, 0u, true) == SWS_WAKE_AUTO_TIMER, "Auto-timer wake failed");
}

static void
test_stage_a_c2_and_cpd(void)
{
	struct sws_machine m;
	sws_machine_init(&m, SWS_F_IDLE_A55 | SWS_F_IDLE_M3 | SWS_F_CPD_M3, 8u);

	/* Core 0 must never enter c2 or CPD. */
	CHECK(sws_idle_enter(&m, 0u, 100000u, 100000u) == 0u, "core 0 entered c2");

	/* Residency & history floors: A55=2000 us, M3=3500 us. */
	CHECK(sws_idle_enter(&m, 1u, 1999u, 5000u) == 0u, "A55 entered c2 below pred residency");
	CHECK(sws_idle_enter(&m, 1u, 5000u, 1999u) == 0u, "A55 entered c2 below history residency");
	CHECK(sws_idle_enter(&m, 1u, 2000u, 2000u) == SWS_PSCI_STATE_C2, "A55 did not enter c2 at 2000 us");
	CHECK(sws_idle_enter(&m, 2u, 20000u, 20000u) == SWS_PSCI_STATE_C2, "A55 core 2 did not enter c2");
	CHECK(sws_idle_enter(&m, 3u, 20000u, 20000u) == SWS_PSCI_STATE_C2, "A55 core 3 must stay c2 (never CPD on cluster 0)");
	CHECK(!m.cpd_active, "boot cluster 0 must NEVER activate CPD");

	/* M3 cores: CPD only when all 4 M3s are down AND pred >= 10000 us. */
	CHECK(sws_idle_enter(&m, 4u, 3499u, 5000u) == 0u, "M3 entered c2 below 3500 us");
	CHECK(sws_idle_enter(&m, 4u, 3500u, 3500u) == SWS_PSCI_STATE_C2, "M3 core 4 did not enter c2");
	CHECK(sws_idle_enter(&m, 5u, 15000u, 15000u) == SWS_PSCI_STATE_C2, "M3 core 5 should be c2 (only 2/4)");
	CHECK(sws_idle_enter(&m, 6u, 15000u, 15000u) == SWS_PSCI_STATE_C2, "M3 core 6 should be c2 (only 3/4)");
	CHECK(!m.cpd_active, "CPD activated with only 3/4 M3s down");
	/* 4th M3 with pred < 10000 us must stay c2, not CPD. */
	CHECK(sws_idle_enter(&m, 7u, 9999u, 9999u) == SWS_PSCI_STATE_C2, "4th M3 with 9999 us should be c2, not CPD");
	CHECK(!m.cpd_active, "CPD activated below 10000 us residency");
	CHECK(sws_idle_exit(&m, 7u) == 0, "M3 core 7 exit failed");
	/* Now 4th M3 with pred == 10000 us must trigger CPD! */
	CHECK(sws_idle_enter(&m, 7u, 10000u, 5000u) == SWS_PSCI_STATE_CPD, "4th M3 at 10000 us did not enter CPD");
	CHECK(m.cpd_active && m.cpd_entries == 1u, "CPD state/counter not updated");
	/* First M3 wake clears CPD and marks M3 PMU restore needed. */
	CHECK(sws_idle_exit(&m, 5u) == 0, "M3 core 5 wake from CPD failed");
	CHECK(!m.cpd_active && m.m3_pmu_restored, "CPD did not clear on first M3 wake");

	/* m3off=2 cores count as down for CPD! */
	for (uint32_t c = 1u; c < 8u; c++) {
		if (m.cpu[c] == SWS_CPU_C2 || m.cpu[c] == SWS_CPU_CPD) {
			CHECK(sws_idle_exit(&m, c) == 0, "cleanup exit cpu %u", c);
		}
	}
	CHECK(sws_m3off_set(&m, 6u, true) == 0 && sws_m3off_set(&m, 7u, true) == 0, "m3off offline 6,7 failed");
	CHECK(sws_idle_enter(&m, 4u, 20000u, 20000u) == SWS_PSCI_STATE_C2, "M3 core 4 c2");
	CHECK(sws_idle_enter(&m, 5u, 20000u, 20000u) == SWS_PSCI_STATE_CPD, "M3 CPD with cores 6,7 in m3off failed");
	CHECK(m.order_errors == 0u, "unexpected order errors in Stage A test: %llu", (unsigned long long)m.order_errors);
}

static void
test_selfcheck_and_watchdog(void)
{
	struct sws_machine m;
	sws_machine_init(&m, SWS_F_S2IDLE | SWS_F_IDLE_A55, 8u);

	/* Self-check: cpu1 gets 0x10000 without opt-in flag (must refuse even if readback ok);
	 * cpu2 gets 0x10000 with opt-in flag but failed readback (must refuse);
	 * cpu3 gets stale C2 hint that clears cleanly to 0 (must pass). */
	CHECK(sws_c2_selfcheck(&m, 1u, SWS_CPU_INFORM_PSCI_C2, true, true, true, true) == SWS_C2_REFUSE_INFORM,
	    "0x10000 without opt-in flag must be refused");
	CHECK(sws_c2_selfcheck_ex(&m, 1u, 0x10001u, true, true, true, true, true) == SWS_C2_REFUSE_INFORM,
	    "unknown 0x10001 must be refused even with opt-in flag");
	CHECK(sws_c2_selfcheck_ex(&m, 2u, SWS_CPU_INFORM_PSCI_C2, true, false, true, true, true) == SWS_C2_REFUSE_INFORM,
	    "0x10000 with failed clear readback must be refused");
	CHECK(sws_c2_selfcheck(&m, 2u, SWS_CPU_INFORM_C2, false, true, true, true) == SWS_C2_REFUSE_INFORM,
	    "stale hint with failed clear readback must be refused");
	CHECK(sws_c2_selfcheck(&m, 3u, SWS_CPU_INFORM_C2, true, true, true, true) == 0u,
	    "stale hint that cleared to 0 should pass self-check");
	CHECK(sws_c2_selfcheck(&m, 0u, 0u, true, true, true, true) != 0u, "boot cpu 0 self-check must refuse");
	/* Opt-in clear of exact 0x10000 with verified readback == 0 passes on cpu1 (re-refuse below for entry test). */
	CHECK(sws_c2_selfcheck_ex(&m, 1u, SWS_CPU_INFORM_PSCI_C2, true, true, true, true, true) == 0u,
	    "exact 0x10000 with opt-in flag and readback==0 should pass");
	CHECK(sws_c2_selfcheck(&m, 1u, 0x1234u, true, true, true, true) == SWS_C2_REFUSE_INFORM,
	    "unknown CPU_INFORM must be refused");

	/* Refused cores must NEVER enter c2 while a passing sibling core enters cleanly. */
	CHECK(sws_idle_enter_timed(&m, 1u, 10000u, 10000u, 100ULL, true, 0ULL) == 0u, "refused cpu1 entered c2");
	CHECK(sws_idle_enter_timed(&m, 2u, 10000u, 10000u, 100ULL, true, 0ULL) == 0u, "refused cpu2 entered c2");
	CHECK(m.c2_refuse_check == 2u, "refuse_check counter want 2 got %llu", (unsigned long long)m.c2_refuse_check);

	/* Verify sweetc2max cap (c2_max_entries = 2) on cpu3. */
	m.c2_max_entries = 2u;
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 1000ULL, true, 0ULL) == SWS_PSCI_STATE_C2, "cpu3 entry 1");
	/* Watchdog probe on untimed (E -1) entry at 1000 + 5000 = 6000 ms; waking on probe must NOT trip! */
	CHECK(sws_c2_watchdog_step(&m, 3u, 5999ULL, 0x0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_NONE, "probed early");
	CHECK(sws_c2_watchdog_step(&m, 3u, 6000ULL, 0x0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_PROBE_IPI,
	    "untimed core not probed at 5000 ms");
	CHECK(!m.c2_tripped && m.c2_wd[3] == SWS_WD_PROBING, "probe should not trip immediately");
	CHECK(sws_idle_exit(&m, 3u) == 0, "cpu3 wake on probe failed");
	CHECK(!m.c2_tripped && m.c2_stuck_count == 0u && m.c2_recover_ok == 0u, "normal probe wake miscounted");

	/* 2nd entry: hits cap afterwards. */
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 7000ULL, false, 7500ULL) == SWS_PSCI_STATE_C2, "cpu3 entry 2");
	CHECK(sws_idle_exit(&m, 3u) == 0, "cpu3 exit 2");
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 8000ULL, true, 0ULL) == 0u, "cpu3 exceeded c2_max_entries");
	CHECK(m.c2_refuse_limit == 1u, "c2_refuse_limit want 1 got %llu", (unsigned long long)m.c2_refuse_limit);

	/* Now lift cap, re-enable cpu1 cleanly, and model cpu3 entering untimed (E -1) and NEVER resuming
	 * with PMU_STATUS == 0x0 (core genuinely powered off -> safe PSCI CPU_ON recovery). */
	m.c2_max_entries = 0u;
	CHECK(sws_c2_selfcheck(&m, 1u, SWS_CPU_INFORM_C1, true, true, true, true) == 0u, "cpu1 clean check");
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 10000ULL, true, 0ULL) == SWS_PSCI_STATE_C2, "cpu3 stuck entry");
	CHECK(sws_c2_watchdog_step(&m, 3u, 15000ULL, 0x0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_PROBE_IPI, "stuck probe");
	CHECK(sws_c2_watchdog_step(&m, 3u, 16999ULL, 0x0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_NONE, "tripped before grace");
	CHECK(sws_c2_watchdog_step(&m, 3u, 17000ULL, 0x0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_RECOVER_CPU_ON,
	    "powered-off overdue core must trip and request safe CPU_ON recovery");
	CHECK(m.c2_tripped && m.c2_stuck_count == 1u && m.c2_recover_attempts == 1u && m.c2_wd[3] == SWS_WD_STUCK,
	    "watchdog trip counters/state wrong");
	/* Global disable: sibling cpu1 must be blocked from entering c2 after trip. */
	CHECK(sws_idle_enter_timed(&m, 1u, 10000u, 10000u, 17100ULL, true, 0ULL) == 0u,
	    "sibling cpu1 entered c2 after global watchdog trip");
	CHECK(m.c2_refuse_tripped == 1u, "c2_refuse_tripped want 1 got %llu", (unsigned long long)m.c2_refuse_tripped);
	/* System sleep must refuse while a core is stuck in c2. */
	CHECK(sws_begin_sleep(&m) < 0, "system sleep allowed while cpu3 stuck in c2");
	/* Repeated step while already stuck is a no-op (no double CPU_ON). */
	CHECK(sws_c2_watchdog_step(&m, 3u, 20000ULL, 0x0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_NONE, "double recovery");
	/* CPU_ON succeeds -> core resumes into sweet_c2_resume -> sws_idle_exit: recovery counted, trip stays latched. */
	CHECK(sws_idle_exit(&m, 3u) == 0, "recovered cpu3 exit failed");
	CHECK(m.c2_recover_ok == 1u && m.c2_wd[3] == SWS_WD_IDLE && m.c2_tripped, "recovery latch wrong");
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 21000ULL, true, 0ULL) == 0u, "recovered cpu3 re-entered after trip");

	/* Timed overdue core where PMU_STATUS == 0xF (still powered ON / hung): MUST trip WITHOUT issuing CPU_ON! */
	struct sws_machine m2;
	sws_machine_init(&m2, SWS_F_IDLE_A55, 8u);
	CHECK(sws_idle_enter_timed(&m2, 2u, 10000u, 10000u, 1000ULL, false, 1500ULL) == SWS_PSCI_STATE_C2, "m2 timed enter");
	CHECK(sws_c2_watchdog_step(&m2, 2u, 2499ULL, 0xfu, 5000u) == SWS_WD_NONE, "timed core probed before deadline+1s");
	CHECK(sws_c2_watchdog_step(&m2, 2u, 2500ULL, 0xfu, 5000u) == SWS_WD_PROBE_IPI, "timed core not probed at deadline+1s");
	CHECK(sws_c2_watchdog_step(&m2, 2u, 4500ULL, 0xfu, 5000u) == SWS_WD_STUCK_TRIP,
	    "powered-on overdue core must trip WITHOUT CPU_ON");
	CHECK(m2.c2_tripped && m2.c2_stuck_count == 1u && m2.c2_recover_attempts == 0u,
	    "powered-on stuck core wrongly attempted CPU_ON");
}

static void
test_stage_b_ordering_and_negative(void)
{
	struct sws_machine m;

	/* Negative 1: sleep refused when sweetsleep=0 (or Stage A only). */
	sws_machine_init(&m, SWS_F_IDLE_A55 | SWS_F_IDLE_M3, 8u);
	CHECK(sws_begin_sleep(&m) < 0, "sleep allowed without SWS_F_S2IDLE");

	/* Negative 2: boot CPU cannot suspend console or quiesce before all secondaries reach sleep path. */
	sws_machine_init(&m, SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF, 8u);
	CHECK(sws_begin_sleep(&m) == 0, "begin_sleep failed");
	CHECK(sws_idle_enter(&m, 1u, 50000u, 50000u) == 0u, "c2 must be blocked once sleep begins");
	CHECK(sws_suspend_console(&m) < 0, "console suspended while secondaries still online");
	CHECK(sws_quiesce_boot(&m, 1000ULL, 1000ULL) < 0, "boot quiesced while secondaries still online");

	/* Bring down secondaries (with core 5 already in m3off, and core 1 getting EL3 CPU_OFF refusal -> WFE fallback). */
	sws_machine_init(&m, SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF, 8u);
	CHECK(sws_m3off_set(&m, 5u, true) == 0, "m3off core 5");
	CHECK(sws_begin_sleep(&m) == 0, "begin_sleep");
	for (uint32_t c = 7u; c >= 1u; c--) {
		if (!sws_should_sleep_secondary(&m, c)) {
			CHECK(c == 5u, "wrong core %u skipped", c);
			continue;
		}
		CHECK(sws_halt_secondary(&m, c) == 0, "halt cpu %u", c);
		int32_t rc = (c <= 3u) ? -1 : 0;        /* simulate EL3 refusing CPU_OFF on A55s -> WFE fallback */
		CHECK(sws_quiesce_secondary(&m, c, true, rc) == 0, "quiesce cpu %u", c);
	}
	CHECK(m.sec_cpuoff_ok == 3u && m.sec_cpuoff_fallback == 3u, "CPU_OFF ok=%llu fallback=%llu",
	    (unsigned long long)m.sec_cpuoff_ok, (unsigned long long)m.sec_cpuoff_fallback);
	CHECK(m.cpu[1] == SWS_CPU_PARKED_WFE && m.cpu[7] == SWS_CPU_OFF_PSCI && m.cpu[5] == SWS_CPU_M3OFF,
	    "secondary states wrong");

	/* Negative 3: boot cannot quiesce before console_suspend. */
	CHECK(sws_quiesce_boot(&m, 5000ULL, 5000ULL) < 0, "boot quiesced before console_suspend");
	CHECK(sws_suspend_console(&m) == 0, "suspend_console");
	uint64_t sleep_abs = 100000000ULL, sleep_hw = 100000000ULL;
	CHECK(sws_quiesce_boot(&m, sleep_abs, sleep_hw) == 0, "quiesce_boot");

	/* Negative 4: cannot wake with SWS_WAKE_NONE, cannot resume console/secondaries before boot active actions. */
	CHECK(sws_wake_boot(&m, SWS_WAKE_NONE, sleep_hw + 93600000000ULL) < 0, "woke with SWS_WAKE_NONE");
	uint64_t wake_hw = sleep_hw + 93600000000ULL;   /* 1 hour at 26 MHz */
	CHECK(sws_wake_boot(&m, SWS_WAKE_POWER_KEY, wake_hw) == 0, "wake_boot failed");
	/* mach_absolute_time() on wake = wake_hw + abstime_offset MUST equal sleep_abs (paused across 1 h sleep!). */
	CHECK(wake_hw + m.abstime_offset == sleep_abs, "abstime not paused across sleep");
	CHECK(sws_resume_console(&m) < 0, "console resumed before IOCPURunPlatformActiveActions");
	CHECK(sws_wake_secondary(&m, 1u) < 0, "secondary woken before boot active + console resume");
	CHECK(sws_boot_active(&m) == 0, "boot_active failed");
	CHECK(sws_wake_secondary(&m, 1u) < 0, "secondary woken before console_resume");
	CHECK(sws_resume_console(&m) == 0, "resume_console failed");
	CHECK(sws_finish_resume(&m) < 0, "finish_resume allowed while secondaries still asleep");
	/* Core 5 (m3off) must NOT be woken by system sleep. */
	CHECK(sws_wake_secondary(&m, 5u) < 0, "m3off core 5 woken by system sleep");
	for (uint32_t c = 1u; c < 8u; c++) {
		if (c == 5u) {
			continue;
		}
		CHECK(sws_wake_secondary(&m, c) == 0, "wake cpu %u", c);
	}
	CHECK(sws_finish_resume(&m) == 0, "finish_resume failed");
	CHECK(m.phase == SWS_PHASE_AWAKE && m.saved_mask == 0u && m.c2_blocked == 0u && m.cpu[5] == SWS_CPU_M3OFF,
	    "post-resume invariants violated");
}

static void
test_randomized_model(int seeds)
{
	static const uint32_t modes[] = {
		SWS_F_S2IDLE,
		SWS_F_S2IDLE | SWS_F_IDLE_A55 | SWS_F_IDLE_M3,
		SWS_F_S2IDLE | SWS_F_IDLE_A55 | SWS_F_IDLE_M3 | SWS_F_CPD_M3,
		SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF | SWS_F_PSCI_PROBE | SWS_F_AUTO_WAKE,
		SWS_F_S2IDLE | SWS_F_IDLE_A55 | SWS_F_IDLE_M3 | SWS_F_CPD_M3 | SWS_F_SEC_CPU_OFF | SWS_F_AUTO_WAKE
	};
	static const uint32_t cpu_counts[] = { 1u, 4u, 8u };

	for (int s = 0; s < seeds; s++) {
		uint32_t mode = modes[rnd(sizeof(modes) / sizeof(modes[0]))];
		uint32_t ncpus = cpu_counts[rnd(sizeof(cpu_counts) / sizeof(cpu_counts[0]))];
		struct sws_machine m;
		sws_machine_init(&m, mode, ncpus);
		if (rnd(3u) == 0u) {
			m.c2_max_entries = 2u + (uint32_t)rnd(6u);
		}
		uint32_t refused_mask = 0u;
		bool allow_psci_c2 = rnd(2u) != 0u;
		for (uint32_t c = 1u; c < ncpus; c++) {
			uint64_t r = rnd(10u);
			uint32_t raw_inf = (r == 0u) ? SWS_CPU_INFORM_PSCI_C2 :
			    (r == 1u) ? (uint32_t)(SWS_CPU_INFORM_PSCI_C2 + 1u + rnd(4u)) :
			    (r == 2u) ? (uint32_t)(SWS_CPU_INFORM_NUM + rnd(16u)) :
			    (uint32_t)rnd(SWS_CPU_INFORM_NUM);
			bool clr_ok = rnd(10u) != 0u;
			uint32_t why = sws_c2_selfcheck_ex(&m, c, raw_inf, allow_psci_c2, clr_ok, true, true, true);
			if (raw_inf == SWS_CPU_INFORM_PSCI_C2 && (!allow_psci_c2 || !clr_ok)) {
				CHECK((why & SWS_C2_REFUSE_INFORM) != 0u, "seed %d 0x10000 wrongly passed", s);
			}
			if (sws_classify_cpu_inform(raw_inf) == SWS_INFORM_UNKNOWN) {
				CHECK((why & SWS_C2_REFUSE_INFORM) != 0u, "seed %d unknown 0x%x wrongly passed", s, raw_inf);
			}
			if (why != 0u) {
				refused_mask |= 1u << c;
			}
		}

		uint64_t hwclock = 26000000ULL * (10u + rnd(100u));
		uint64_t now_ms = 1000ULL;
		uint64_t abstime_offset = 0;
		uint64_t prev_abs = hwclock;
		uint64_t expected_cycles = 0;

		for (int cyc = 0; cyc < 50; cyc++) {
			/* Phase 1: random Stage A idle c2 / CPD + optional m3off churn while awake. */
			for (int step = 0; step < 12; step++) {
				hwclock += 26000ULL * (1u + rnd(50u));
				now_ms += 10u + rnd(500u);
				if (ncpus == 8u && rnd(5u) == 0u) {
					uint32_t mc = 5u + (uint32_t)rnd(3u);
					if (m.cpu[mc] == SWS_CPU_ONLINE) {
						CHECK(sws_m3off_set(&m, mc, true) == 0, "seed %d m3off off", s);
					} else if (m.cpu[mc] == SWS_CPU_M3OFF) {
						CHECK(sws_m3off_set(&m, mc, false) == 0, "seed %d m3off on", s);
					}
				}
				if (ncpus > 1u) {
					uint32_t c = 1u + (uint32_t)rnd(ncpus - 1u);
					if (m.cpu[c] == SWS_CPU_ONLINE) {
						uint32_t pred = (uint32_t)(500u + rnd(20000u));
						uint32_t last = (uint32_t)(500u + rnd(20000u));
						bool untimed = rnd(3u) == 0u;
						uint32_t ps = sws_idle_enter_timed(&m, c, pred, last, now_ms, untimed, now_ms + (pred / 1000u));
						if (ps != 0u) {
							CHECK((refused_mask & (1u << c)) == 0u, "seed %d refused cpu %u entered c2", s, c);
							CHECK(!m.c2_tripped, "seed %d entered c2 after trip", s);
							CHECK(m.c2_max_entries == 0u || m.c2_cpu_entries[c] <= m.c2_max_entries,
							    "seed %d cpu %u exceeded c2_max_entries", s, c);
						}
						if (ps == SWS_PSCI_STATE_CPD) {
							CHECK(c >= SWS_M3_FIRST && sws_cpd_allowed(mode) && pred >= SWS_RESIDENCY_CPD_US,
							    "seed %d invalid CPD on cpu %u", s, c);
						}
					} else if (m.cpu[c] == SWS_CPU_C2 || m.cpu[c] == SWS_CPU_CPD) {
						if (rnd(15u) == 0u) {
							/* Exercise watchdog probe -> overdue trip -> CPU_ON recovery. */
							now_ms += SWS_C2_UNTIMED_PROBE_MS + 100u;
							(void)sws_c2_watchdog_step(&m, c, now_ms, 0x0u, SWS_C2_UNTIMED_PROBE_MS);
							now_ms += SWS_C2_STUCK_GRACE_MS + 100u;
							enum sws_wd_action act = sws_c2_watchdog_step(&m, c, now_ms, 0x0u, SWS_C2_UNTIMED_PROBE_MS);
							if (act == SWS_WD_RECOVER_CPU_ON) {
								CHECK(m.c2_tripped, "seed %d recovery without trip", s);
							}
						}
						CHECK(sws_idle_exit(&m, c) == 0, "seed %d idle exit cpu %u", s, c);
					}
				}
			}

			/* Wake any cores still in Stage A c2 before IOCPUSleepKernel runs (XNU scheduler wakes them). */
			for (uint32_t c = 1u; c < ncpus; c++) {
				if (m.cpu[c] == SWS_CPU_C2 || m.cpu[c] == SWS_CPU_CPD) {
					CHECK(sws_idle_exit(&m, c) == 0, "seed %d pre-sleep exit cpu %u", s, c);
				}
			}

			/* Phase 2: full Stage B s2idle cycle. */
			CHECK(sws_begin_sleep(&m) == 0, "seed %d cyc %d begin_sleep", s, cyc);
			for (uint32_t c = ncpus; c > 1u; c--) {
				uint32_t idx = c - 1u;
				if (!sws_should_sleep_secondary(&m, idx)) {
					continue;
				}
				CHECK(sws_halt_secondary(&m, idx) == 0, "seed %d cyc %d halt %u", s, cyc, idx);
				bool try_off = sws_sec_cpu_off_wanted(mode);
				int32_t rc = (try_off && rnd(4u) == 0u) ? -1 : 0;
				CHECK(sws_quiesce_secondary(&m, idx, try_off, rc) == 0, "seed %d cyc %d quiesce %u", s, cyc, idx);
			}
			CHECK(sws_suspend_console(&m) == 0, "seed %d cyc %d suspend_console", s, cyc);

			uint64_t cur_abs = hwclock + abstime_offset;
			CHECK(cur_abs >= prev_abs, "seed %d cyc %d abstime went backwards", s, cyc);
			CHECK(sws_quiesce_boot(&m, cur_abs, hwclock) == 0, "seed %d cyc %d quiesce_boot", s, cyc);

			/* Sleep 1 s .. 3600 s and fire a valid wake event (checking no lost wake press). */
			uint64_t sleep_ticks = 26000000ULL * (1u + rnd(3600u));
			hwclock += sleep_ticks;
			uint32_t gpa0 = 0xffu, gpa2 = 0xffu, wspi = 0u;
			bool auto_exp = false;
			switch (rnd(8u)) {
			case 0: gpa2 &= ~SWS_PIN_POWER_GPA2; break;
			case 1: gpa0 &= ~SWS_PIN_BIXBY_GPA0; break;
			case 2: gpa0 &= ~SWS_PIN_PMIC_GPA0; break;
			case 3: wspi = SWS_WSPI_SOC_RTC; break;
			case 4: wspi = SWS_WSPI_WLAN; break;
			case 5: wspi = SWS_WSPI_MODEM; break;
			case 6: wspi = SWS_WSPI_MCT; break;
			default: auto_exp = true; break;
			}
			enum sws_wake_reason wr = sws_decode_wake_reason(gpa0, gpa2, wspi, auto_exp);
			CHECK(wr != SWS_WAKE_NONE, "seed %d cyc %d wake event lost", s, cyc);
			CHECK(sws_wake_boot(&m, wr, hwclock) == 0, "seed %d cyc %d wake_boot", s, cyc);
			abstime_offset = m.abstime_offset;
			CHECK(hwclock + abstime_offset == cur_abs, "seed %d cyc %d abstime drifted during sleep", s, cyc);
			prev_abs = hwclock + abstime_offset;

			CHECK(sws_boot_active(&m) == 0, "seed %d cyc %d boot_active", s, cyc);
			CHECK(sws_resume_console(&m) == 0, "seed %d cyc %d resume_console", s, cyc);
			for (uint32_t c = 1u; c < ncpus; c++) {
				if (m.cpu[c] == SWS_CPU_M3OFF) {
					continue;
				}
				CHECK(sws_wake_secondary(&m, c) == 0, "seed %d cyc %d wake %u", s, cyc, c);
			}
			CHECK(sws_finish_resume(&m) == 0, "seed %d cyc %d finish_resume", s, cyc);
			expected_cycles++;
		}
		CHECK(m.cycles == expected_cycles && m.order_errors == 0u && m.saved_mask == 0u && m.c2_blocked == 0u,
		    "seed %d final state bad (cycles=%llu err=%llu saved=%#x block=%u)", s,
		    (unsigned long long)m.cycles, (unsigned long long)m.order_errors, m.saved_mask, m.c2_blocked);
	}
}

int
main(int argc, char **argv)
{
	int seeds = argc > 1 ? atoi(argv[1]) : 500;
	test_boot_arg_gating();
	test_psci_and_wake_sources();
	test_stage_a_c2_and_cpd();
	test_selfcheck_and_watchdog();
	test_stage_b_ordering_and_negative();
	test_randomized_model(seeds);
	if (fails) {
		fprintf(stderr, "sweet_suspend_test: %d failure(s)\n", fails);
		return 1;
	}
	printf("sweet_suspend_test: sweetsleep gating, PSCI/wake decoding, Stage A c2/CPD and Stage B save/restore ordering hold (%d seeds)\n",
	    seeds);
	return 0;
}
