/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/sweet_suspend_test.c: host model and property test of drivers/power/exynos/suspend/hakios.sweet_suspend.h and
 * hakios.sweet_suspend_hw.h (run by tools/sweet-suspend-test.sh under ASan/UBSan plus broken-variant checks).
 *
 * Tests:
 *   1. sweetsleep= bitmask gating (default off, Stage A never enables system sleep, core 0 never enters c2/CPD).
 *   2. Exynos 9810 PSCI power_state packing, 32-bit trampoline, CPU_INFORM, wake decoding, breadcrumb & RST_STAT.
 *   3. Stage A core c2, DENIED return classification + growing backoff, and M3 CPD residency/rejection accounting.
 *   4. Self-check refusals (including opt-in 0x10000 clear), sweetc2max caps, and bounded residency watchdog.
 *   5. Stage B s2idle strict LIFO ordering, exact R3-7 async-wake regression, and N-cycle state-equality property.
 *   6. Randomized multi-seed model over interleaved Stage A (with denials/backoff/CPD), watchdog, m3off, Stage B.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/power/exynos/suspend/hakios.sweet_suspend.h"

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
	CHECK(!sws_system_sleep_allowed(SWS_OFF), "sweetsleep=0 must disable system sleep");
	CHECK(sws_idle_cpu_mask(SWS_OFF) == 0u, "sweetsleep=0 must have empty c2 mask");
	CHECK(!sws_cpd_allowed(SWS_OFF), "sweetsleep=0 must disable CPD");
	CHECK(!sws_sec_cpu_off_wanted(SWS_OFF), "sweetsleep=0 must disable CPU_OFF");
	CHECK(!sws_psci_probe_wanted(SWS_OFF), "sweetsleep=0 must disable PSCI probe");
	CHECK(sws_auto_wake_secs(SWS_OFF) == 0u, "sweetsleep=0 must disable auto-wake");

	uint32_t stage_a_all = SWS_F_PSCI_PROBE | SWS_F_IDLE_A55 | SWS_F_IDLE_M3 | SWS_F_CPD_M3 | SWS_F_SEC_CPU_OFF | SWS_F_AUTO_WAKE;
	CHECK(!sws_system_sleep_allowed(stage_a_all), "Stage A flags without SWS_F_S2IDLE must not enable system sleep");
	CHECK(!sws_sec_cpu_off_wanted(stage_a_all), "SWS_F_SEC_CPU_OFF without SWS_F_S2IDLE must be off");
	CHECK(sws_auto_wake_secs(stage_a_all) == 0u, "SWS_F_AUTO_WAKE without SWS_F_S2IDLE must return 0");

	CHECK(sws_idle_cpu_mask(SWS_F_IDLE_A55) == 0x0eu, "A55 mask want 0x0e");
	CHECK(sws_idle_cpu_mask(SWS_F_IDLE_M3) == 0xf0u, "M3 mask want 0xf0");
	CHECK(sws_idle_cpu_mask(SWS_F_IDLE_A55 | SWS_F_IDLE_M3) == 0xfeu, "combined mask want 0xfe");
	for (uint32_t m = 0; m <= 0xffu; m++) {
		CHECK((sws_idle_cpu_mask(m) & 1u) == 0u, "core 0 appeared in idle mask for mode 0x%x", m);
	}

	CHECK(!sws_cpd_allowed(SWS_F_CPD_M3), "CPD without IDLE_M3 must be refused");
	CHECK(!sws_cpd_allowed(SWS_F_IDLE_M3), "CPD without CPD_M3 must be refused");
	CHECK(sws_cpd_allowed(SWS_F_IDLE_M3 | SWS_F_CPD_M3), "CPD with IDLE_M3|CPD_M3 must be allowed");

	CHECK(sws_system_sleep_allowed(SWS_F_S2IDLE), "sweetsleep=1 must allow Stage B s2idle");
	CHECK(sws_sec_cpu_off_wanted(SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF), "S2IDLE|SEC_CPU_OFF must enable CPU_OFF");
	CHECK(sws_auto_wake_secs(SWS_F_S2IDLE | SWS_F_AUTO_WAKE) == SWS_WAKE_SEC_DEFAULT, "auto-wake default wrong");
	CHECK(sws_auto_wake_secs(SWS_F_S2IDLE | SWS_F_AUTO_WAKE | (42u << SWS_WAKE_SEC_SHIFT)) == 42u, "42 s auto-wake failed");
}

static void
test_psci_wake_and_breadcrumb(void)
{
	CHECK(sws_psci_pack_state(0, 1, 0) == SWS_PSCI_STATE_C2, "C2 pack mismatch");
	CHECK(sws_psci_pack_state(0, 0, 1) == SWS_PSCI_STATE_CPD, "CPD pack mismatch");
	CHECK(sws_psci_pack_state(1, 0, 0) == SWS_PSCI_STATE_SICD, "SICD pack mismatch");
	CHECK(sws_psci_pack_state(0, 0, 3) == SWS_PSCI_STATE_SLEEP, "SLEEP pack mismatch");

	CHECK(sws_psci_entry_pa(0ULL, SWS_SMP_TRAMPOLINE_PA) == 0ULL, "zero PA must return 0");
	CHECK(sws_psci_entry_pa(0x80200000ULL, SWS_SMP_TRAMPOLINE_PA) == 0x80200000ULL, "bank-0 PA passthrough failed");
	CHECK(sws_psci_entry_pa(0x881580000ULL, SWS_SMP_TRAMPOLINE_PA) == (uint64_t)SWS_SMP_TRAMPOLINE_PA, "bank-1 trampoline failed");
	CHECK(sws_psci_entry_pa(0x881580000ULL, 0u) == 0ULL, "bank-1 PA without trampoline must fail closed");

	/* ALIVE PMU CPU_INFORM classification. */
	CHECK(sws_classify_cpu_inform(SWS_CPU_INFORM_C1) == SWS_INFORM_CLEAN, "0 must classify as CLEAN");
	CHECK(!sws_cpu_inform_may_clear(SWS_CPU_INFORM_C1, true), "CLEAN needs no clear");
	for (uint32_t v = 1u; v < SWS_CPU_INFORM_NUM; v++) {
		CHECK(sws_classify_cpu_inform(v) == SWS_INFORM_STALE_HINT && sws_cpu_inform_may_clear(v, false), "hint %u", v);
	}
	CHECK(sws_classify_cpu_inform(SWS_CPU_INFORM_PSCI_C2) == SWS_INFORM_PSCI_C2, "0x10000 class");
	CHECK(!sws_cpu_inform_may_clear(SWS_CPU_INFORM_PSCI_C2, false), "0x10000 must NOT clear without opt-in");
	CHECK(sws_cpu_inform_may_clear(SWS_CPU_INFORM_PSCI_C2, true), "0x10000 must clear with opt-in");
	static const uint32_t bad_inf[] = { SWS_CPU_INFORM_NUM, 8u, 0xffu, 0x1234u, 0x10001u, 0x20000u, 0xffffffffu };
	for (size_t i = 0; i < sizeof(bad_inf) / sizeof(bad_inf[0]); i++) {
		CHECK(sws_classify_cpu_inform(bad_inf[i]) == SWS_INFORM_UNKNOWN && !sws_cpu_inform_may_clear(bad_inf[i], true),
		    "unknown inform 0x%x must never clear", bad_inf[i]);
	}

	/* PSCI 64-bit x0 classification. */
	CHECK(sws_classify_psci_suspend_rc(0ULL) == SWS_PSCI_RC_OK, "0 must classify as OK");
	for (int32_t e = -1; e >= -9; e--) {
		CHECK(sws_classify_psci_suspend_rc((uint64_t)(uint32_t)e) == SWS_PSCI_RC_STD_ERR, "zext PSCI err %d", e);
		CHECK(sws_classify_psci_suspend_rc((uint64_t)(int64_t)e) == SWS_PSCI_RC_STD_ERR, "sext PSCI err %d", e);
	}
	static const uint64_t non_psci[] = {
		0x00000000c0220000ULL, 0xffffffffc0220000ULL, 0x0000000100000000ULL,
		0x00000001ffffffffULL, 0x0000000000000001ULL, (uint64_t)(int64_t)-10
	};
	for (size_t i = 0; i < sizeof(non_psci) / sizeof(non_psci[0]); i++) {
		CHECK(sws_classify_psci_suspend_rc(non_psci[i]) == SWS_PSCI_RC_NON_PSCI, "non-PSCI 0x%llx", (unsigned long long)non_psci[i]);
	}

	/* Wake INTID allow-list & ALIVE GPIO active-low decoding. */
	static const uint32_t wake_ids[] = {
		SWS_INTID_RTC_ALARM, SWS_INTID_PMIC, SWS_INTID_BIXBY, SWS_INTID_WLAN_WAKE, SWS_INTID_POWER,
		SWS_INTID_PCIE_WAKE, SWS_INTID_MODEM_IPC, SWS_INTID_MODEM_ACTIVE, SWS_INTID_PCIE_RC,
		SWS_INTID_MODEM_FAIL, SWS_INTID_MCT_G0
	};
	for (size_t i = 0; i < sizeof(wake_ids) / sizeof(wake_ids[0]); i++) {
		CHECK(sws_is_wake_intid(wake_ids[i]) && sws_intid_to_wspi_bit(wake_ids[i]) != 0u, "wake INTID %u", wake_ids[i]);
	}
	static const uint32_t non_wake[] = { 0, 1, 27, 32, 50, 281, 300, 511 };
	for (size_t i = 0; i < sizeof(non_wake) / sizeof(non_wake[0]); i++) {
		CHECK(!sws_is_wake_intid(non_wake[i]) && sws_intid_to_wspi_bit(non_wake[i]) == 0u, "non-wake %u", non_wake[i]);
	}
	const uint32_t hi = 0xffu;
	CHECK(sws_decode_wake_reason(hi, hi, 0u, false) == SWS_WAKE_NONE, "idle wake");
	CHECK(sws_decode_wake_reason(hi, hi & ~SWS_PIN_POWER_GPA2, 0u, false) == SWS_WAKE_POWER_KEY, "power key");
	CHECK(sws_decode_wake_reason(hi & ~SWS_PIN_BIXBY_GPA0, hi, 0u, false) == SWS_WAKE_BIXBY_KEY, "bixby key");
	CHECK(sws_decode_wake_reason(hi & ~SWS_PIN_PMIC_GPA0, hi, 0u, false) == SWS_WAKE_PMIC_RTC, "pmic");
	CHECK(sws_decode_wake_reason(hi & ~SWS_PIN_BIXBY_GPA0, hi & ~SWS_PIN_POWER_GPA2, SWS_WSPI_WLAN, true) == SWS_WAKE_POWER_KEY, "power prio");
	CHECK(sws_decode_wake_reason(hi, hi, SWS_WSPI_SOC_RTC, true) == SWS_WAKE_SOC_RTC, "soc rtc");
	CHECK(sws_decode_wake_reason(hi, hi, SWS_WSPI_WLAN, true) == SWS_WAKE_WLAN, "wlan");
	CHECK(sws_decode_wake_reason(hi, hi, SWS_WSPI_MODEM, true) == SWS_WAKE_MODEM, "modem");
	CHECK(sws_decode_wake_reason(hi, hi, SWS_WSPI_MCT, true) == SWS_WAKE_MCT, "mct");
	CHECK(sws_decode_wake_reason(hi, hi, 0u, true) == SWS_WAKE_AUTO_TIMER, "auto timer");

	/* USB as a wake source: gated by bit 7 together with s2idle, decoded after the radios and before the timer. */
	CHECK(!sws_usb_wake_wanted(SWS_OFF) && !sws_usb_wake_wanted(SWS_F_WAKE_USB), "usb wake needs s2idle");
	CHECK(!sws_usb_wake_wanted(0x0f77u) && !sws_usb_wake_wanted(0x37u), "the R4/S5 sets do not wake on usb");
	CHECK(sws_usb_wake_wanted(SWS_F_S2IDLE | SWS_F_WAKE_USB), "s2idle + bit 7 wakes on usb");
	CHECK(sws_auto_wake_secs(SWS_F_S2IDLE | SWS_F_WAKE_USB) == 0u, "bit 7 is not the auto-wake bit");
	CHECK(sws_auto_wake_secs(0x3cc1u) == 60u && sws_usb_wake_wanted(0x3cc1u), "bit 7 leaves the timer field alone");
	CHECK(sws_decode_wake_reason(hi, hi, SWS_WSPI_USB, true) == SWS_WAKE_USB, "usb before the timer");
	CHECK(sws_decode_wake_reason(hi, hi, SWS_WSPI_USB, false) == SWS_WAKE_USB, "usb");
	CHECK(sws_decode_wake_reason(hi, hi & ~SWS_PIN_POWER_GPA2, SWS_WSPI_USB, false) == SWS_WAKE_POWER_KEY, "power before usb");
	CHECK(sws_decode_wake_reason(hi, hi, SWS_WSPI_USB | SWS_WSPI_MCT, false) == SWS_WAKE_MCT, "mct before usb");
	CHECK(SWS_WAKE_AUTO_TIMER == 8 && SWS_WAKE_USB == 9 && SWS_WAKE_COUNT == 10, "breadcrumb wake numbers kept");
	CHECK(strcmp(sws_wake_reason_name(SWS_WAKE_USB), "usb") == 0 &&
	    strcmp(sws_wake_reason_name(SWS_WAKE_AUTO_TIMER), "auto-timer") == 0, "wake names");
	for (uint32_t id = 0; id < 512u; id++) {
		CHECK(sws_intid_to_wspi_bit(id) != SWS_WSPI_USB, "no GIC INTID maps to the usb bit (%u)", id);
	}
	CHECK(!sws_usb_events_new(0x100u, 0x100u), "no new events");
	CHECK(sws_usb_events_new(0x100u, 0x104u), "one new event");
	CHECK(sws_usb_events_new(0u, 4u), "first event");
	CHECK(!sws_usb_events_new(0x100u, 0x0fcu), "a count that fell is not a wake");
	CHECK(!sws_usb_events_new(0x100u, 0x101u), "bits [1:0] are not events");
	CHECK(!sws_usb_events_new(0x100u, 0xffff0100u), "bits above [15:2] are ignored");
	CHECK(!sws_usb_events_new(0xffffffffu, 4u) && !sws_usb_events_new(0u, 0xffffffffu), "all-ones reads never wake");

	/* Persistent warm-reset breadcrumb (64 B aligned) & PMU RST_STAT decoding. */
	CHECK(sizeof(struct sws_breadcrumb) == SWS_BREADCRUMB_WORDS * sizeof(uint32_t), "breadcrumb size must be 64 B");
	struct sws_breadcrumb bc = { 0 };
	CHECK(!sws_breadcrumb_valid(&bc), "zeroed breadcrumb must be invalid");
	bc.seq = 7u; bc.boot_seq = 2u; bc.mode = SWS_F_S2IDLE; bc.cycle = 2u; bc.step = SWS_BC_WFI_ENTER;
	bc.phase = SWS_PHASE_SLEEPING; bc.cpu = 0u; bc.saved_mask = 0x7fu; bc.cnt_lo = 0x12345678u;
	sws_breadcrumb_seal(&bc);
	CHECK(sws_breadcrumb_valid(&bc), "sealed breadcrumb must validate");
	bc.step ^= 1u;
	CHECK(!sws_breadcrumb_valid(&bc), "corrupted step must fail checksum");
	bc.step ^= 1u;
	bc.step = SWS_BC_STEP_COUNT;
	sws_breadcrumb_seal(&bc);
	CHECK(!sws_breadcrumb_valid(&bc), "out-of-range step must fail validation");
	CHECK(strcmp(sws_rst_stat_name(0u), "none") == 0, "rst 0");
	CHECK(strcmp(sws_rst_stat_name(SWS_RST_SWRESET), "SWRESET") == 0, "rst swreset");
	CHECK(strcmp(sws_rst_stat_name(SWS_RST_PINRESET), "PINRESET") == 0, "rst pinreset");
	CHECK(strcmp(sws_rst_stat_name(SWS_RST_CL0_WDT | SWS_RST_SWRESET), "CL0_WDT") == 0, "wdt must take priority over swreset");
	CHECK(strcmp(sws_rst_stat_name(SWS_RST_CL1_WDT), "CL1_WDT") == 0, "rst cl1 wdt");
	CHECK(strcmp(sws_rst_stat_name(SWS_RST_APM_WDT), "APM_WDT") == 0, "rst apm wdt");
}

static void
test_denied_and_backoff(void)
{
	/* Classification: exact 0 => OK; fast (<=5 ms) non-zero + alive => DENIED; slow or dead => FAIL. */
	CHECK(sws_classify_c2_return(0ULL, 22ULL, true) == SWS_C2_RET_OK, "0 must be OK");
	CHECK(sws_classify_c2_return(0x00000000ffffffffULL, 22ULL, true) == SWS_C2_RET_DENIED, "R3-1 cpu5 0xffffffff must be DENIED");
	CHECK(sws_classify_c2_return(0xffffffffc0220000ULL, 25ULL, true) == SWS_C2_RET_DENIED, "R3-6 cpu4 0xc0220000 must be DENIED");
	CHECK(sws_classify_c2_return(0x0000000100000000ULL, SWS_C2_DENIED_MAX_US, true) == SWS_C2_RET_DENIED, "at 5 ms boundary DENIED");
	CHECK(sws_classify_c2_return(0xffffffffc0220000ULL, SWS_C2_DENIED_MAX_US + 1u, true) == SWS_C2_RET_FAIL, "slow return must be FAIL");
	CHECK(sws_classify_c2_return(0x00000000ffffffffULL, 22ULL, false) == SWS_C2_RET_FAIL, "dead core must be FAIL");

	/* Exponential backoff schedule: 0, 10, 20, 40, 80, 160, 320, 640, 1000, 1000. */
	static const uint32_t want_bo[] = { 0u, 10u, 20u, 40u, 80u, 160u, 320u, 640u, 1000u, 1000u, 1000u };
	for (uint32_t i = 0; i < (uint32_t)(sizeof(want_bo) / sizeof(want_bo[0])); i++) {
		CHECK(sws_c2_denied_backoff_ms(i) == want_bo[i], "backoff(%u)=%u want %u", i, sws_c2_denied_backoff_ms(i), want_bo[i]);
	}

	/* State-machine backoff enforcement, growth, reset on resume/OK, and real failure separation. */
	struct sws_machine m;
	sws_machine_init(&m, SWS_F_IDLE_M3, 8u);
	CHECK(sws_idle_enter_timed(&m, 4u, 20000u, 20000u, 1000ULL, false, 1020ULL) == SWS_PSCI_STATE_C2, "cpu4 enter 1");
	CHECK(sws_idle_return(&m, 4u, 0xffffffffc0220000ULL, 22ULL, true, 1000ULL) == SWS_C2_RET_DENIED, "cpu4 denied 1");
	CHECK(m.c2_denied[4] == 1u && m.c2_fails[4] == 0u && m.c2_consec_denied[4] == 1u &&
	    m.c2_backoff_until_ms[4] == 1010ULL && m.c2_last_deny_x0[4] == 0xffffffffc0220000ULL, "deny 1 state wrong");
	/* During backoff [1000, 1010): refused with WFI fallback, sibling cpu5 unaffected. */
	CHECK(sws_idle_enter_timed(&m, 4u, 20000u, 20000u, 1009ULL, false, 1029ULL) == 0u, "cpu4 entered during 10 ms backoff");
	CHECK(m.c2_refuse_backoff == 1u, "refuse_backoff want 1");
	CHECK(sws_idle_enter_timed(&m, 5u, 20000u, 20000u, 1009ULL, false, 1029ULL) == SWS_PSCI_STATE_C2, "sibling cpu5 blocked by cpu4 backoff");
	CHECK(sws_idle_exit(&m, 5u) == 0, "cpu5 exit");
	/* At 1010 ms: allowed again; 2nd consecutive denial grows backoff to 20 ms -> until 1030 ms. */
	CHECK(sws_idle_enter_timed(&m, 4u, 20000u, 20000u, 1010ULL, false, 1030ULL) == SWS_PSCI_STATE_C2, "cpu4 enter 2");
	CHECK(sws_idle_return(&m, 4u, 0x00000000ffffffffULL, 24ULL, true, 1010ULL) == SWS_C2_RET_DENIED, "cpu4 denied 2");
	CHECK(m.c2_denied[4] == 2u && m.c2_consec_denied[4] == 2u && m.c2_backoff_until_ms[4] == 1030ULL, "deny 2 state wrong");
	CHECK(sws_idle_enter_timed(&m, 4u, 20000u, 20000u, 1029ULL, false, 1049ULL) == 0u, "cpu4 entered during 20 ms backoff");
	CHECK(m.c2_refuse_backoff == 2u, "refuse_backoff want 2");
	/* Back-by-reset clears consecutive denials & backoff. */
	CHECK(sws_idle_enter_timed(&m, 4u, 20000u, 20000u, 1030ULL, false, 1050ULL) == SWS_PSCI_STATE_C2, "cpu4 enter 3");
	CHECK(sws_idle_exit(&m, 4u) == 0, "cpu4 back-by-reset");
	CHECK(m.c2_consec_denied[4] == 0u && m.c2_backoff_until_ms[4] == 0ULL, "backoff not cleared on back-by-reset");
	/* Slow non-zero return counts as real FAIL, NOT DENIED. */
	CHECK(sws_idle_enter_timed(&m, 4u, 20000u, 20000u, 1060ULL, false, 1080ULL) == SWS_PSCI_STATE_C2, "cpu4 enter 4");
	CHECK(sws_idle_return(&m, 4u, 0xffffffffc0220000ULL, 8000ULL, true, 1068ULL) == SWS_C2_RET_FAIL, "slow return must be FAIL");
	CHECK(m.c2_fails[4] == 1u && m.c2_denied[4] == 2u && m.order_errors == 0u, "fail vs denied miscounted");
}

static void
test_stage_a_c2_and_cpd(void)
{
	/* Pure sws_cpd_decide() coverage for every rejection reason. */
	CHECK(sws_cpd_decide(false, false, 0xfu, 20000u, 20000u) == SWS_CPD_R_OFF, "CPD off");
	CHECK(sws_cpd_decide(true, true, 0xfu, 20000u, 20000u) == SWS_CPD_R_ACTIVE, "CPD active");
	CHECK(sws_cpd_decide(true, false, 0xeu, 20000u, 20000u) == SWS_CPD_R_SIBLING_ON, "CPD sibling online");
	CHECK(sws_cpd_decide(true, false, 0xfu, 9999u, 20000u) == SWS_CPD_R_SHORT, "CPD self short");
	CHECK(sws_cpd_decide(true, false, 0xfu, 20000u, 9999u) == SWS_CPD_R_SIBLING_SHORT, "CPD sibling short");
	CHECK(sws_cpd_decide(true, false, 0xfu, 10000u, 10000u) == SWS_CPD_OK, "CPD ok");

	struct sws_machine m;
	sws_machine_init(&m, SWS_F_IDLE_A55 | SWS_F_IDLE_M3 | SWS_F_CPD_M3, 8u);
	CHECK(sws_idle_enter(&m, 0u, 100000u, 100000u) == 0u, "core 0 entered c2");
	CHECK(sws_idle_enter(&m, 1u, 1999u, 5000u) == 0u && sws_idle_enter(&m, 1u, 5000u, 1999u) == 0u, "A55 residency");
	CHECK(sws_idle_enter(&m, 1u, 2000u, 2000u) == SWS_PSCI_STATE_C2, "A55 cpu1");
	CHECK(sws_idle_enter(&m, 2u, 20000u, 20000u) == SWS_PSCI_STATE_C2, "A55 cpu2");
	CHECK(sws_idle_enter(&m, 3u, 20000u, 20000u) == SWS_PSCI_STATE_C2 && !m.cpd_active, "cluster 0 must never CPD");

	/* M3 cores with timed sibling deadlines: verify blocker histogram, short, and sib_short counters. */
	CHECK(sws_idle_enter_timed(&m, 4u, 3499u, 5000u, 1000ULL, false, 1003ULL) == 0u, "M3 < 3500 us");
	CHECK(sws_idle_enter_timed(&m, 5u, 20000u, 20000u, 1000ULL, false, 1004ULL) == SWS_PSCI_STATE_C2, "M3 cpu5 short dl");
	CHECK(m.cpd_r_sibling == 1u && m.cpd_blk_cpu[0] == 1u && m.cpd_blk_cpu[2] == 1u && m.cpd_blk_cpu[3] == 1u, "blk hist 1");
	CHECK(sws_idle_enter_timed(&m, 6u, 20000u, 20000u, 1000ULL, true, 0ULL) == SWS_PSCI_STATE_C2, "M3 cpu6");
	CHECK(sws_idle_enter_timed(&m, 4u, 20000u, 20000u, 1000ULL, true, 0ULL) == SWS_PSCI_STATE_C2, "M3 cpu4");
	CHECK(m.cpd_r_sibling == 3u && m.cpd_blk_cpu[0] == 2u && m.cpd_blk_cpu[3] == 3u, "blk hist 3");
	/* All 4 M3s down, cpu7 pred=20 ms, BUT sibling cpu5 only has 4 ms left => SWS_CPD_R_SIBLING_SHORT! */
	CHECK(sws_idle_enter_timed(&m, 7u, 20000u, 20000u, 1000ULL, false, 1020ULL) == SWS_PSCI_STATE_C2, "sib_short must block CPD");
	CHECK(!m.cpd_active && m.cpd_r_sib_short == 1u, "cpd_r_sib_short want 1");
	CHECK(sws_idle_exit(&m, 7u) == 0 && sws_idle_exit(&m, 5u) == 0, "exit 7 & 5");
	/* Now cpu5 sleeps 25 ms; cpu7 enters with 9999 us => cpd_r_short; then 10000 us => CPD! */
	CHECK(sws_idle_enter_timed(&m, 5u, 25000u, 25000u, 1000ULL, false, 1025ULL) == SWS_PSCI_STATE_C2, "M3 cpu5 25 ms");
	CHECK(sws_idle_enter_timed(&m, 7u, 9999u, 9999u, 1000ULL, false, 1010ULL) == SWS_PSCI_STATE_C2, "cpu7 9999 us not CPD");
	CHECK(!m.cpd_active && m.cpd_r_short == 1u, "cpd_r_short want 1");
	CHECK(sws_idle_exit(&m, 7u) == 0, "cpu7 exit");
	CHECK(sws_idle_enter_timed(&m, 7u, 10000u, 5000u, 1000ULL, false, 1010ULL) == SWS_PSCI_STATE_CPD, "4th M3 CPD");
	CHECK(m.cpd_active && m.cpd_entries == 1u, "CPD active");
	CHECK(sws_idle_exit(&m, 5u) == 0 && !m.cpd_active && m.m3_pmu_restored, "CPD wake");

	/* m3off=2 cores count as down for CPD! */
	for (uint32_t c = 1u; c < 8u; c++) {
		if (m.cpu[c] == SWS_CPU_C2 || m.cpu[c] == SWS_CPU_CPD) {
			CHECK(sws_idle_exit(&m, c) == 0, "cleanup cpu %u", c);
		}
	}
	CHECK(sws_m3off_set(&m, 6u, true) == 0 && sws_m3off_set(&m, 7u, true) == 0, "m3off 6,7");
	CHECK(sws_idle_enter(&m, 4u, 20000u, 20000u) == SWS_PSCI_STATE_C2, "M3 cpu4 c2");
	CHECK(sws_idle_enter(&m, 5u, 20000u, 20000u) == SWS_PSCI_STATE_CPD, "CPD with m3off 6,7 failed");
	CHECK(m.order_errors == 0u, "Stage A order errors: %llu", (unsigned long long)m.order_errors);
}

static void
test_selfcheck_and_watchdog(void)
{
	struct sws_machine m;
	sws_machine_init(&m, SWS_F_S2IDLE | SWS_F_IDLE_A55, 8u);
	CHECK(sws_c2_selfcheck(&m, 1u, SWS_CPU_INFORM_PSCI_C2, true, true, true, true) == SWS_C2_REFUSE_INFORM, "0x10000 no opt-in");
	CHECK(sws_c2_selfcheck_ex(&m, 1u, 0x10001u, true, true, true, true, true) == SWS_C2_REFUSE_INFORM, "0x10001 opt-in");
	CHECK(sws_c2_selfcheck_ex(&m, 2u, SWS_CPU_INFORM_PSCI_C2, true, false, true, true, true) == SWS_C2_REFUSE_INFORM, "bad rb");
	CHECK(sws_c2_selfcheck(&m, 2u, SWS_CPU_INFORM_C2, false, true, true, true) == SWS_C2_REFUSE_INFORM, "stale bad rb");
	CHECK(sws_c2_selfcheck(&m, 3u, SWS_CPU_INFORM_C2, true, true, true, true) == 0u, "stale clear ok");
	CHECK(sws_c2_selfcheck(&m, 0u, 0u, true, true, true, true) != 0u, "cpu0 selfcheck");
	CHECK(sws_c2_selfcheck_ex(&m, 1u, SWS_CPU_INFORM_PSCI_C2, true, true, true, true, true) == 0u, "0x10000 opt-in ok");
	CHECK(sws_c2_selfcheck(&m, 1u, 0x1234u, true, true, true, true) == SWS_C2_REFUSE_INFORM, "unknown inform");

	CHECK(sws_idle_enter_timed(&m, 1u, 10000u, 10000u, 100ULL, true, 0ULL) == 0u, "refused cpu1");
	CHECK(sws_idle_enter_timed(&m, 2u, 10000u, 10000u, 100ULL, true, 0ULL) == 0u, "refused cpu2");
	CHECK(m.c2_refuse_check == 2u, "refuse_check want 2");

	m.c2_max_entries = 2u;
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 1000ULL, true, 0ULL) == SWS_PSCI_STATE_C2, "cpu3 #1");
	CHECK(sws_c2_watchdog_step(&m, 3u, 5999ULL, 0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_NONE, "early probe");
	CHECK(sws_c2_watchdog_step(&m, 3u, 6000ULL, 0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_PROBE_IPI, "probe at 5 s");
	CHECK(!m.c2_tripped && sws_idle_exit(&m, 3u) == 0 && m.c2_stuck_count == 0u, "probe wake");
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 7000ULL, false, 7500ULL) == SWS_PSCI_STATE_C2, "cpu3 #2");
	CHECK(sws_idle_exit(&m, 3u) == 0, "cpu3 exit #2");
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 8000ULL, true, 0ULL) == 0u && m.c2_refuse_limit == 1u, "cap");

	m.c2_max_entries = 0u;
	CHECK(sws_c2_selfcheck(&m, 1u, SWS_CPU_INFORM_C1, true, true, true, true) == 0u, "cpu1 clean");
	CHECK(sws_idle_enter_timed(&m, 3u, 10000u, 10000u, 10000ULL, true, 0ULL) == SWS_PSCI_STATE_C2, "cpu3 stuck");
	CHECK(sws_c2_watchdog_step(&m, 3u, 15000ULL, 0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_PROBE_IPI, "stuck probe");
	CHECK(sws_c2_watchdog_step(&m, 3u, 16999ULL, 0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_NONE, "pre-grace");
	CHECK(sws_c2_watchdog_step(&m, 3u, 17000ULL, 0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_RECOVER_CPU_ON, "CPU_ON recover");
	CHECK(m.c2_tripped && m.c2_stuck_count == 1u && m.c2_recover_attempts == 1u, "trip state");
	CHECK(sws_idle_enter_timed(&m, 1u, 10000u, 10000u, 17100ULL, true, 0ULL) == 0u && m.c2_refuse_tripped == 1u, "global trip");
	CHECK(sws_begin_sleep(&m) < 0, "sleep while stuck");
	CHECK(sws_c2_watchdog_step(&m, 3u, 20000ULL, 0u, SWS_C2_UNTIMED_PROBE_MS) == SWS_WD_NONE, "no double recovery");
	CHECK(sws_idle_exit(&m, 3u) == 0 && m.c2_recover_ok == 1u && m.c2_tripped, "recovered");

	struct sws_machine m2;
	sws_machine_init(&m2, SWS_F_IDLE_A55, 8u);
	CHECK(sws_idle_enter_timed(&m2, 2u, 10000u, 10000u, 1000ULL, false, 1500ULL) == SWS_PSCI_STATE_C2, "m2 timed");
	CHECK(sws_c2_watchdog_step(&m2, 2u, 2500ULL, 0xfu, 5000u) == SWS_WD_PROBE_IPI, "m2 probe");
	CHECK(sws_c2_watchdog_step(&m2, 2u, 4500ULL, 0xfu, 5000u) == SWS_WD_STUCK_TRIP && m2.c2_recover_attempts == 0u, "no CPU_ON if PMU on");
}

/* External Stage B hardware state tracked alongside sws_machine for multi-cycle state-equality checks. */
struct stage_b_env {
	uint32_t gic_spi_mask, gic_spi_saved, wake_mask;
	bool console_suspended, auto_timer_armed, c2_armed;
};

static void
run_stage_b_cycle(struct sws_machine *m, struct stage_b_env *env, uint64_t *hwclock, uint64_t *abstime_offset,
    uint64_t sleep_ticks, enum sws_wake_reason expect_wr, bool try_off, bool fallback_a55, bool reverse_wake_order)
{
	/* Snapshot full pre-sleep state: post-wake state MUST equal this bit-for-bit! */
	const enum sws_sys_phase pre_phase = m->phase;
	const uint32_t pre_saved = m->saved_mask, pre_c2blk = m->c2_blocked;
	const uint32_t pre_gic = env->gic_spi_mask;
	const bool pre_con = env->console_suspended, pre_c2 = env->c2_armed;
	enum sws_cpu_state pre_cpu[SWS_MAX_CPUS];
	memcpy(pre_cpu, m->cpu, sizeof(pre_cpu));

	CHECK(sws_begin_sleep(m) == 0, "begin_sleep");
	env->c2_armed = false;
	for (uint32_t c = m->ncpus - 1u; c >= 1u; c--) {
		if (!sws_should_sleep_secondary(m, c)) {
			continue;
		}
		CHECK(sws_halt_secondary(m, c) == 0, "halt cpu %u", c);
		int32_t rc = (try_off && fallback_a55 && c <= 3u) ? -1 : 0;
		CHECK(sws_quiesce_secondary(m, c, try_off, rc) == 0, "quiesce cpu %u", c);
	}
	CHECK(sws_suspend_console(m) == 0, "suspend_console");
	env->console_suspended = true;

	uint64_t sleep_abs = *hwclock + *abstime_offset;
	CHECK(sws_quiesce_boot(m, sleep_abs, *hwclock) == 0, "quiesce_boot");
	env->gic_spi_saved = env->gic_spi_mask;
	env->gic_spi_mask &= env->wake_mask;            /* starlte_gic_sleep_save() */
	env->auto_timer_armed = (sws_auto_wake_secs(m->mode) != 0u);

	*hwclock += sleep_ticks;
	env->auto_timer_armed = false;                  /* CNTV auto-wake expired and masked */
	env->gic_spi_mask = env->gic_spi_saved;         /* starlte_gic_sleep_restore() */
	CHECK(sws_wake_boot(m, expect_wr, *hwclock) == 0, "wake_boot");
	*abstime_offset = m->abstime_offset;
	CHECK(*hwclock + *abstime_offset == sleep_abs, "mach_absolute_time not paused across sleep");
	CHECK(sws_boot_active(m) == 0, "boot_active");
	CHECK(sws_resume_console(m) == 0, "resume_console");
	env->console_suspended = false;

	/* Async secondary wake: kick ALL non-m3off secondaries first (processor_wake), finish MUST fail before they arrive! */
	uint32_t kicked = 0u;
	for (uint32_t c = 1u; c < m->ncpus; c++) {
		if (m->cpu[c] == SWS_CPU_M3OFF) {
			continue;
		}
		CHECK(sws_kick_secondary(m, c) == 0, "kick cpu %u", c);
		kicked |= 1u << c;
	}
	/* Secondaries complete arm_init_cpu() -> SweetCPU::initCPU(false) -> sws_wake_secondary() asynchronously. */
	for (uint32_t step = 0u; step + 1u < m->ncpus; step++) {
		uint32_t c = reverse_wake_order ? (m->ncpus - 1u - step) : (1u + step);
		if ((kicked & (1u << c)) == 0u) {
			continue;
		}
		CHECK(sws_wake_secondary(m, c) == 0, "wake cpu %u", c);
	}
	/* Only after sched_restore_available_cores_after_sleep() waits for all secondaries! */
	CHECK(sws_finish_resume(m) == 0, "finish_resume");
	env->c2_armed = true;

	/* Strict state equality: post-wake k == pre-sleep k. */
	CHECK(m->phase == pre_phase && m->saved_mask == pre_saved && m->c2_blocked == pre_c2blk, "phase/mask/c2blk drift");
	CHECK(memcmp(m->cpu, pre_cpu, sizeof(pre_cpu)) == 0, "cpu[] state drift after wake");
	CHECK(env->gic_spi_mask == pre_gic && env->console_suspended == pre_con &&
	    env->c2_armed == pre_c2 && !env->auto_timer_armed, "hardware env drift after wake");
}

static void
test_stage_b_ordering_and_multicycle(void)
{
	struct sws_machine m;
	/* Negative 1 & 2: sleep refused without S2IDLE; console/boot refused before secondaries sleep. */
	sws_machine_init(&m, SWS_F_IDLE_A55 | SWS_F_IDLE_M3, 8u);
	CHECK(sws_begin_sleep(&m) < 0, "sleep allowed without SWS_F_S2IDLE");
	sws_machine_init(&m, SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF, 8u);
	CHECK(sws_begin_sleep(&m) == 0, "begin_sleep");
	CHECK(sws_idle_enter(&m, 1u, 50000u, 50000u) == 0u, "c2 allowed during sleep");
	CHECK(sws_suspend_console(&m) < 0 && sws_quiesce_boot(&m, 1000ULL, 1000ULL) < 0, "premature console/boot");

	/* Exact R3-7 Cycle-1/Cycle-2 regression: calling sws_finish_resume() while kicked secondaries are still WAKING
	 * MUST fail with order_errors == 1, record last_err_op == SWS_OP_FINISH_RES, and wedge Cycle 2! */
	sws_machine_init(&m, SWS_F_S2IDLE | SWS_F_AUTO_WAKE, 8u);
	CHECK(sws_begin_sleep(&m) == 0, "r37 begin");
	for (uint32_t c = 7u; c >= 1u; c--) {
		CHECK(sws_halt_secondary(&m, c) == 0 && sws_quiesce_secondary(&m, c, false, 0) == 0, "r37 sec %u", c);
	}
	CHECK(sws_suspend_console(&m) == 0 && sws_quiesce_boot(&m, 1000ULL, 1000ULL) == 0, "r37 boot sleep");
	CHECK(sws_wake_boot(&m, SWS_WAKE_NONE, 2000ULL) < 0, "wake with NONE");
	m.order_errors = 0u;
	CHECK(sws_wake_boot(&m, SWS_WAKE_AUTO_TIMER, 390001000ULL) == 0, "r37 wake boot");
	CHECK(sws_resume_console(&m) < 0 && sws_kick_secondary(&m, 1u) < 0, "before boot_active");
	CHECK(sws_boot_active(&m) == 0 && sws_kick_secondary(&m, 1u) < 0 && sws_resume_console(&m) == 0, "boot_active->console");
	m.order_errors = 0u;
	for (uint32_t c = 1u; c < 8u; c++) {
		CHECK(sws_kick_secondary(&m, c) == 0, "r37 kick %u", c);
	}
	for (uint32_t c = 1u; c <= 5u; c++) {
		CHECK(sws_wake_secondary(&m, c) == 0, "r37 arrive %u", c);
	}
	/* cpu6 & cpu7 still SWS_CPU_WAKING (exact R3-7 premature post_resume before sched_restore_available_cores_after_sleep)! */
	CHECK(sws_finish_resume(&m) < 0, "finish_resume allowed while cpu6/7 still SWS_CPU_WAKING");
	CHECK(m.order_errors == 1u && m.last_err_op == SWS_OP_FINISH_RES &&
	    m.last_err_phase == SWS_PHASE_SEC_WAKE && m.last_err_cpu == 6u, "r37 err detail mismatch");
	CHECK(sws_wake_secondary(&m, 6u) == 0 && sws_wake_secondary(&m, 7u) == 0, "r37 late arrivals");
	/* Without calling finish_resume again (exact R3-7 wedged state), Cycle 2 begin_sleep fails! */
	CHECK(sws_begin_sleep(&m) < 0 && m.last_err_op == SWS_OP_BEGIN_SLEEP, "r37 cycle-2 wedge not caught");

	/* Multi-cycle Stage B property test: 25 consecutive cycles (WFE + CPU_OFF/fallback + m3off), exact state equality. */
	static const uint32_t mc_modes[] = {
		SWS_F_S2IDLE | SWS_F_AUTO_WAKE,
		SWS_F_S2IDLE | SWS_F_SEC_CPU_OFF | SWS_F_AUTO_WAKE | (15u << SWS_WAKE_SEC_SHIFT)
	};
	for (size_t mi = 0; mi < 2u; mi++) {
		sws_machine_init(&m, mc_modes[mi], 8u);
		if (mi == 1u) {
			CHECK(sws_m3off_set(&m, 5u, true) == 0, "mc m3off cpu5");
		}
		struct stage_b_env env = { .gic_spi_mask = 0xdeadbeefu, .wake_mask = 0x00ff00ffu, .c2_armed = true };
		uint64_t hwclock = 26000000ULL * 60ULL, offset = 0ULL;
		for (uint32_t k = 0; k < 25u; k++) {
			enum sws_wake_reason wr = (k % 3u == 0u) ? SWS_WAKE_AUTO_TIMER :
			    (k % 3u == 1u) ? SWS_WAKE_POWER_KEY : SWS_WAKE_PMIC_RTC;
			run_stage_b_cycle(&m, &env, &hwclock, &offset, 26000000ULL * (15u + k),
			    wr, mi == 1u, (k & 1u) != 0u, (k & 2u) != 0u);
		}
		CHECK(m.cycles == 25u && m.order_errors == 0u && m.saved_mask == 0u && m.c2_blocked == 0u,
		    "multicycle mode %zu bad final state (cyc=%llu err=%llu)", mi,
		    (unsigned long long)m.cycles, (unsigned long long)m.order_errors);
		if (mi == 1u) {
			CHECK(m.cpu[5] == SWS_CPU_M3OFF && m.sec_cpuoff_ok > 0u && m.sec_cpuoff_fallback > 0u, "mc cpuoff stats");
			CHECK(sws_kick_secondary(&m, 5u) < 0, "m3off core kicked");
		}
	}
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
			    (r == 2u) ? (uint32_t)(SWS_CPU_INFORM_NUM + rnd(16u)) : (uint32_t)rnd(SWS_CPU_INFORM_NUM);
			bool clr_ok = rnd(10u) != 0u;
			uint32_t why = sws_c2_selfcheck_ex(&m, c, raw_inf, allow_psci_c2, clr_ok, true, true, true);
			if (raw_inf == SWS_CPU_INFORM_PSCI_C2 && (!allow_psci_c2 || !clr_ok)) {
				CHECK((why & SWS_C2_REFUSE_INFORM) != 0u, "seed %d 0x10000", s);
			}
			if (sws_classify_cpu_inform(raw_inf) == SWS_INFORM_UNKNOWN) {
				CHECK((why & SWS_C2_REFUSE_INFORM) != 0u, "seed %d unknown inform", s);
			}
			if (why != 0u) {
				refused_mask |= 1u << c;
			}
		}

		uint64_t hwclock = 26000000ULL * (10u + rnd(100u)), now_ms = 1000ULL;
		uint64_t abstime_offset = 0ULL, prev_abs = hwclock, expected_cycles = 0ULL;

		for (int cyc = 0; cyc < 30; cyc++) {
			for (int step = 0; step < 12; step++) {
				hwclock += 26000ULL * (1u + rnd(50u));
				now_ms += 5u + rnd(200u);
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
						uint32_t pred = (uint32_t)(500u + rnd(25000u));
						uint32_t last = (uint32_t)(500u + rnd(25000u));
						bool untimed = rnd(3u) == 0u;
						uint32_t ps = sws_idle_enter_timed(&m, c, pred, last, now_ms, untimed, now_ms + (pred / 1000u));
						if (ps != 0u) {
							CHECK((refused_mask & (1u << c)) == 0u && !m.c2_tripped, "seed %d bad enter", s);
							CHECK(m.c2_max_entries == 0u || m.c2_cpu_entries[c] <= m.c2_max_entries, "seed %d cap", s);
							CHECK(m.c2_backoff_until_ms[c] == 0ULL || now_ms >= m.c2_backoff_until_ms[c], "seed %d entered in backoff", s);
						}
						if (ps == SWS_PSCI_STATE_CPD) {
							CHECK(c >= SWS_M3_FIRST && sws_cpd_allowed(mode) && pred >= SWS_RESIDENCY_CPD_US, "seed %d CPD", s);
						}
					} else if (m.cpu[c] == SWS_CPU_C2 || m.cpu[c] == SWS_CPU_CPD) {
						uint64_t ev = rnd(16u);
						if (ev == 0u) {
							/* Fast EL3 denial with live core -> DENIED + backoff. */
							uint64_t dx0 = (rnd(2u) == 0u) ? 0x00000000ffffffffULL : 0xffffffffc0220000ULL;
							CHECK(sws_idle_return(&m, c, dx0, 22ULL, true, now_ms) == SWS_C2_RET_DENIED, "seed %d deny", s);
						} else if (ev == 1u) {
							CHECK(sws_idle_return(&m, c, 0ULL, 22ULL, true, now_ms) == SWS_C2_RET_OK, "seed %d ret0", s);
						} else {
							if (ev == 2u) {
								now_ms += SWS_C2_UNTIMED_PROBE_MS + 100u;
								(void)sws_c2_watchdog_step(&m, c, now_ms, 0u, SWS_C2_UNTIMED_PROBE_MS);
								now_ms += SWS_C2_STUCK_GRACE_MS + 100u;
								enum sws_wd_action act = sws_c2_watchdog_step(&m, c, now_ms, 0u, SWS_C2_UNTIMED_PROBE_MS);
								if (act == SWS_WD_RECOVER_CPU_ON) {
									CHECK(m.c2_tripped, "seed %d rec", s);
								}
							}
							CHECK(sws_idle_exit(&m, c) == 0, "seed %d exit", s);
						}
					}
				}
			}

			for (uint32_t c = 1u; c < ncpus; c++) {
				if (m.cpu[c] == SWS_CPU_C2 || m.cpu[c] == SWS_CPU_CPD) {
					CHECK(sws_idle_exit(&m, c) == 0, "seed %d pre-sleep exit", s);
				}
			}

			CHECK(sws_begin_sleep(&m) == 0, "seed %d begin_sleep", s);
			for (uint32_t c = ncpus; c > 1u; c--) {
				uint32_t idx = c - 1u;
				if (!sws_should_sleep_secondary(&m, idx)) {
					continue;
				}
				CHECK(sws_halt_secondary(&m, idx) == 0, "seed %d halt %u", s, idx);
				bool try_off = sws_sec_cpu_off_wanted(mode);
				int32_t rc = (try_off && rnd(4u) == 0u) ? -1 : 0;
				CHECK(sws_quiesce_secondary(&m, idx, try_off, rc) == 0, "seed %d quiesce %u", s, idx);
			}
			CHECK(sws_suspend_console(&m) == 0, "seed %d susp_con", s);
			uint64_t cur_abs = hwclock + abstime_offset;
			CHECK(cur_abs >= prev_abs && sws_quiesce_boot(&m, cur_abs, hwclock) == 0, "seed %d quiesce_boot", s);

			hwclock += 26000000ULL * (1u + rnd(3600u));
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
			CHECK(wr != SWS_WAKE_NONE && sws_wake_boot(&m, wr, hwclock) == 0, "seed %d wake_boot", s);
			abstime_offset = m.abstime_offset;
			CHECK(hwclock + abstime_offset == cur_abs, "seed %d abstime", s);
			prev_abs = hwclock + abstime_offset;
			CHECK(sws_boot_active(&m) == 0 && sws_resume_console(&m) == 0, "seed %d boot_active/res_con", s);
			for (uint32_t c = 1u; c < ncpus; c++) {
				if (m.cpu[c] != SWS_CPU_M3OFF) {
					CHECK(sws_kick_secondary(&m, c) == 0, "seed %d kick %u", s, c);
				}
			}
			for (uint32_t c = ncpus; c > 1u; c--) {
				uint32_t idx = c - 1u;
				if (m.cpu[idx] != SWS_CPU_M3OFF) {
					CHECK(sws_wake_secondary(&m, idx) == 0, "seed %d wake %u", s, idx);
				}
			}
			CHECK(sws_finish_resume(&m) == 0, "seed %d finish_resume", s);
			expected_cycles++;
		}
		CHECK(m.cycles == expected_cycles && m.order_errors == 0u && m.saved_mask == 0u && m.c2_blocked == 0u,
		    "seed %d final state bad (cyc=%llu err=%llu)", s, (unsigned long long)m.cycles, (unsigned long long)m.order_errors);
	}
}

int
main(int argc, char **argv)
{
	int seeds = argc > 1 ? atoi(argv[1]) : 500;
	test_boot_arg_gating();
	test_psci_wake_and_breadcrumb();
	test_denied_and_backoff();
	test_stage_a_c2_and_cpd();
	test_selfcheck_and_watchdog();
	test_stage_b_ordering_and_multicycle();
	test_randomized_model(seeds);
	if (fails) {
		fprintf(stderr, "sweet_suspend_test: %d failure(s)\n", fails);
		return 1;
	}
	printf("sweet_suspend_test: sweetsleep gating, DENIED/backoff, CPD accounting, breadcrumb/RST_STAT, and multi-cycle Stage B hold (%d seeds)\n",
	    seeds);
	return 0;
}
