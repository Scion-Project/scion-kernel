#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Galaxy S9 (STARLTE) CPU idle (Stage A: c2 + M3 CPD) and suspend-to-idle (Stage B: s2idle) policy and
# save/restore ordering state machine (drivers/power/exynos/hakios.sweet_suspend.h) on this host under
# ASan/UBSan; then twenty-three broken copies of the header must each fail.
# usage: tools/sweet-suspend-test.sh [seeds]
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
h=drivers/power/exynos/hakios.sweet_suspend.h
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    tools/sweet_suspend_test.c -o "$tmp/t"
"$tmp/t" "${1:-500}"

# Broken-variant checks: each single-line mutation must be caught by the test.
mkdir -p "$tmp/drivers/power/exynos" "$tmp/tools"
cp tools/sweet_suspend_test.c "$tmp/tools/"
n=0
broken() {
	n=$((n + 1))
	sed "$1" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "sweet-suspend-test: broken copy $n ($2) did not change the header"
		exit 1
	fi
	cc -O1 -w "$tmp/tools/sweet_suspend_test.c" -o "$tmp/b$n"
	if "$tmp/b$n" 50 2>/dev/null >/dev/null; then
		echo "sweet-suspend-test: broken copy $n ($2) passed"
		exit 1
	fi
	echo "sweet-suspend-test: broken copy $n fails as it should: $2"
}

broken 's/return (sweetsleep & SWS_F_S2IDLE) != 0u;/return true;/' "default sweetsleep=0 allowed system sleep"
broken 's/return mask & ~1u;/return mask | 1u;/' "core 0 included in Stage A c2 mask"
broken 's/SWS_F_IDLE_M3 | SWS_F_CPD_M3/SWS_F_CPD_M3/' "CPD allowed without IDLE_M3"
broken 's/<< 24/<< 20/' "wrong PSCI AffinityLevel bit shift"
broken 's/SWS_PIN_POWER_GPA2) == 0u/SWS_PIN_POWER_GPA2) != 0u/' "Power key polarity inverted (wake press lost)"
broken 's/case SWS_INTID_POWER:/case 999u:/' "Power key GIC INTID 88 dropped from wake list"
broken 's/if (cpu >= SWS_M3_FIRST &&/if (/' "CPD allowed on boot cluster 0"
broken 's/pred_us >= SWS_RESIDENCY_CPD_US/pred_us >= 0u/' "CPD residency floor 10 ms ignored"
broken 's/if (m->cpu\[c\] != SWS_CPU_C2 && m->cpu\[c\] != SWS_CPU_M3OFF)/if (0)/' "CPD entered while an M3 is still online"
broken 's/m->cpu\[cpu\] != SWS_CPU_M3OFF/true/' "m3off offline core not skipped during system sleep"
broken 's/m->abstime_offset = m->wake_abstime - hwclock_wake;/m->abstime_offset = 0;/' "mach_absolute_time not paused across sleep"
broken 's/!sws_all_secondaries_asleep(m)/false/' "boot CPU allowed to sleep while secondaries still online"
broken 's/if ((symbol_pa >> 32) != 0ULL)/if (0)/' "bank-1 entry PA passed to 32-bit EL3 without trampoline"
broken 's/if (raw < SWS_CPU_INFORM_NUM)/if (1)/' "unknown CPU_INFORM >= 7 treated as clearable hint"
broken 's/if (m->c2_selfcheck_refused\[cpu\] != 0u)/if (0)/' "core that failed c2 self-check still entered c2"
broken 's/if (m->c2_max_entries != 0u && m->c2_cpu_entries\[cpu\] >= m->c2_max_entries)/if (0)/' "sweetc2max entry cap ignored"
broken 's/m->c2_tripped = true;/m->c2_tripped = false;/' "overdue core did not trip global c2 disable"
broken 's/if ((pmu_status_after & 0xfu) == 0u)/if (1)/' "watchdog issued CPU_ON while PMU still read core powered on"
broken 's/return SWS_INFORM_PSCI_C2;/return SWS_INFORM_STALE_HINT;/' "0x10000 treated as default-clearable hint without opt-in flag"
broken 's/return allow_psci_c2;/return true;/' "0x10000 cleared even when opt-in flag bit 4 is off"
broken 's/if (ic == SWS_INFORM_PSCI_C2)/if (ic != SWS_INFORM_CLEAN)/' "unknown CPU_INFORM values cleared when opt-in flag bit 4 is on"
broken 's/return SWS_PSCI_RC_NON_PSCI;/return SWS_PSCI_RC_OK;/' "non-PSCI return 0xC0220000 masked as OK"
broken 's/if (raw_x0 == 0ULL)/if ((uint32_t)raw_x0 == 0u)/' "non-zero upper 32 bits of SMC64 x0 ignored as OK"
