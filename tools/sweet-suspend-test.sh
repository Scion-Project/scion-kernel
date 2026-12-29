#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Galaxy S9 (STARLTE) CPU idle (Stage A: c2 + DENIED/backoff + M3 CPD) and suspend-to-idle (Stage B: s2idle +
# breadcrumb/RST_STAT) policy and state machine (drivers/power/exynos/suspend/hakios.sweet_suspend{,_hw}.h) on this host
# under ASan/UBSan; then thirty-eight broken copies of the headers must each fail.
# usage: tools/sweet-suspend-test.sh [seeds]
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
hw=drivers/power/exynos/suspend/hakios.sweet_suspend_hw.h
sm=drivers/power/exynos/suspend/hakios.sweet_suspend.h
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    tools/sweet_suspend_test.c -o "$tmp/t"
"$tmp/t" "${1:-500}"

# Broken-variant checks: each single-line mutation of either header must be caught by the test.
mkdir -p "$tmp/drivers/power/exynos/suspend" "$tmp/tools"
cp tools/sweet_suspend_test.c "$tmp/tools/"
n=0
broken() {
	n=$((n + 1))
	target="$1"
	cp "$hw" "$tmp/$hw"
	cp "$sm" "$tmp/$sm"
	sed "$2" "$target" > "$tmp/$target"
	if cmp -s "$target" "$tmp/$target"; then
		echo "sweet-suspend-test: broken copy $n ($3) did not change $target"
		exit 1
	fi
	cc -O1 -w "$tmp/tools/sweet_suspend_test.c" -o "$tmp/b$n"
	if timeout 60 "$tmp/b$n" 50 2>/dev/null >/dev/null; then
		echo "sweet-suspend-test: broken copy $n ($3) passed"
		exit 1
	fi
	echo "sweet-suspend-test: broken copy $n fails as it should: $3"
}

broken "$hw" 's/return (sweetsleep & SWS_F_S2IDLE) != 0u;/return true;/' "default sweetsleep=0 allowed system sleep"
broken "$hw" 's/return mask & ~1u;/return mask | 1u;/' "core 0 included in Stage A c2 mask"
broken "$hw" 's/SWS_F_IDLE_M3 | SWS_F_CPD_M3/SWS_F_CPD_M3/' "CPD allowed without IDLE_M3"
broken "$hw" 's/<< 24/<< 20/' "wrong PSCI AffinityLevel bit shift"
broken "$hw" 's/SWS_PIN_POWER_GPA2) == 0u/SWS_PIN_POWER_GPA2) != 0u/' "Power key polarity inverted (wake press lost)"
broken "$hw" 's/case SWS_INTID_POWER:/case 999u:/' "Power key GIC INTID 88 dropped from wake list"
broken "$hw" 's/if ((symbol_pa >> 32) != 0ULL)/if (0)/' "bank-1 entry PA passed to 32-bit EL3 without trampoline"
broken "$hw" 's/if (raw < SWS_CPU_INFORM_NUM)/if (1)/' "unknown CPU_INFORM >= 7 treated as clearable hint"
broken "$hw" 's/return SWS_INFORM_PSCI_C2;/return SWS_INFORM_STALE_HINT;/' "0x10000 treated as default-clearable hint without opt-in flag"
broken "$hw" 's/return allow_psci_c2;/return true;/' "0x10000 cleared even when opt-in flag bit 4 is off"
broken "$hw" 's/if (ic == SWS_INFORM_PSCI_C2)/if (ic != SWS_INFORM_CLEAN)/' "unknown CPU_INFORM values cleared when opt-in flag bit 4 is on"
broken "$hw" 's/return SWS_PSCI_RC_NON_PSCI;/return SWS_PSCI_RC_OK;/' "non-PSCI return 0xC0220000 masked as OK"
broken "$hw" 's/return SWS_PSCI_RC_OK;/return SWS_PSCI_RC_NON_PSCI;/' "PSCI return 0 misclassified as non-PSCI"
broken "$hw" 's/if (core_alive && elapsed_us <= (uint64_t)SWS_C2_DENIED_MAX_US)/if (1)/' "slow or dead-core return misclassified as harmless DENIED"
broken "$hw" 's/return SWS_C2_RET_DENIED;/return SWS_C2_RET_FAIL;/' "fast live-core denial misclassified as FAIL"
broken "$hw" 's/ms > SWS_C2_DENY_BACKOFF_MAX_MS/false/' "DENIED backoff not capped at 1000 ms"
broken "$hw" 's/if ((m3_down_or_off_mask & 0xfu) != 0xfu)/if (0)/' "CPD entered while an M3 is still online"
broken "$hw" 's/if (pred_us < SWS_RESIDENCY_CPD_US)/if (0)/' "CPD residency floor 10 ms ignored"
broken "$hw" 's/if (min_sib_rem_us < SWS_RESIDENCY_CPD_US)/if (0)/' "CPD sibling remaining residency < 10 ms ignored"
broken "$hw" 's/b->csum == sws_breadcrumb_checksum(b)/true/' "corrupted persistent breadcrumb checksum ignored"
broken "$hw" 's/if ((rst_stat & SWS_RST_CL0_WDT) != 0u)/if (0)/' "CL0 watchdog bit ignored in RST_STAT decoder"
broken "$sm" 's/if (cpu >= SWS_M3_FIRST && m->ncpus == SWS_MAX_CPUS/if (m->ncpus == SWS_MAX_CPUS/' "CPD allowed on boot cluster 0"
broken "$sm" 's/m->cpu\[cpu\] != SWS_CPU_M3OFF/true/' "m3off offline core not skipped during system sleep"
broken "$sm" 's/m->abstime_offset = m->wake_abstime - hwclock_wake;/m->abstime_offset = 0;/' "mach_absolute_time not paused across sleep"
broken "$sm" 's/!sws_all_secondaries_asleep(m)/false/' "boot CPU allowed to sleep while secondaries still online"
broken "$sm" 's/if (m->c2_selfcheck_refused\[cpu\] != 0u)/if (0)/' "core that failed c2 self-check still entered c2"
broken "$sm" 's/if (m->c2_max_entries != 0u && m->c2_cpu_entries\[cpu\] >= m->c2_max_entries)/if (0)/' "sweetc2max entry cap ignored"
broken "$sm" 's/if (m->c2_backoff_until_ms\[cpu\] != 0ULL && now_ms < m->c2_backoff_until_ms\[cpu\])/if (0)/' "per-core DENIED backoff ignored on re-entry"
broken "$sm" 's/m->c2_tripped = true;/m->c2_tripped = false;/' "overdue core did not trip global c2 disable"
broken "$sm" 's/if ((pmu_status_after & 0xfu) == 0u)/if (1)/' "watchdog issued CPU_ON while PMU still read core powered on"
broken "$sm" 's/m->cpu\[cpu\] = SWS_CPU_WAKING;/m->cpu[cpu] = SWS_CPU_ONLINE;/' "async kick marked secondary ONLINE prematurely (R3-7 bug)"
broken "$sm" 's/if (m->cpu\[c\] != SWS_CPU_ONLINE && m->cpu\[c\] != SWS_CPU_M3OFF)/if (0)/' "finish_resume allowed before secondaries finished waking (R3-7 bug)"
broken "$sm" 's/m->saved_mask = 0u;/m->saved_mask |= 0u;/' "saved_mask left dirty after finish_resume (breaks cycle 2)"
broken "$sm" 's/m->c2_consec_denied\[cpu\] = 0u;/m->c2_consec_denied[cpu] += 0u;/' "consecutive denials not reset on back-by-reset or OK"
broken "$hw" 's/return (sweetsleep \& (SWS_F_S2IDLE | SWS_F_WAKE_USB)) == (SWS_F_S2IDLE | SWS_F_WAKE_USB);/return (sweetsleep \& SWS_F_WAKE_USB) != 0u;/' "usb wake without s2idle"
broken "$hw" 's/(now \& SWS_DWC3_COUNT_MASK) > (at_entry \& SWS_DWC3_COUNT_MASK)/now != at_entry/' "any change of the raw count is a usb event"
broken "$hw" 's/if (at_entry == 0xffffffffu || now == 0xffffffffu) {/if (0) {/' "an all-ones read counts as usb events"
broken "$hw" 's/"auto-timer", "usb"/"usb", "auto-timer"/' "usb renumbered before the timer"
