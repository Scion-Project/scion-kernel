#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Which cluster each QoS prefers on the Galaxy S9 and when it may spill to the other (drivers/power/exynos/cpufreq/hakios.amp_policy.h,
# the fork's osfmk/arm64/starlte_amp.c hands it to XNU's Edge scheduler): tools/amp_policy_test.c built against it under the
# address and undefined-behaviour sanitizers, and run. Then the same test against copies of the header each with one rule
# broken on purpose: every one must fail.
# usage: tools/amp-policy-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/amp_policy_test.c -o "$tmp/amp_policy_test"
"$tmp/amp_policy_test"

# broken on purpose: name|sed expression on the header
h=drivers/power/exynos/cpufreq/hakios.amp_policy.h
mkdir -p "$tmp/$(dirname "$h")" "$tmp/tools"
cp tools/amp_policy_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "amp-policy: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/amp_policy_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "amp-policy: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
utility stays on the M3s|s/return bucket >= AMP_BUCKET_UT ? AMP_E : AMP_P;/return bucket >= AMP_BUCKET_BG ? AMP_E : AMP_P;/
default leaves the M3s in mode 1|s/return bucket >= AMP_BUCKET_UT ? AMP_E : AMP_P;/return bucket >= AMP_BUCKET_DF ? AMP_E : AMP_P;/
the interface prefers the A55s|s/^\t\treturn AMP_P;$/\t\treturn AMP_E;/
background spills up|s/if (bucket >= AMP_BUCKET_BG) {/if (bucket > AMP_BUCKET_BG) {/
utility spills up freely|s/return amp_home(mode, bucket) == AMP_E ? weighted : free_spill;/return free_spill;/
spill down without weight|s/return weighted;        \/\* P -> E/return free_spill;        \/* P -> E/
realtime spills in the QoS modes|s/mode == AMP_MODE_SYMMETRIC || !amp_mode_valid(mode) ? free_spill : none;/mode == AMP_MODE_SYMMETRIC || amp_mode_valid(mode) ? free_spill : none;/
symmetric realtime pinned|s/return src == dst || mode == AMP_MODE_SYMMETRIC || !amp_mode_valid(mode) ? free_spill : none;/return src == dst || !amp_mode_valid(mode) ? free_spill : none;/
QoS modes keep the boot's 0xf1|s/return parked | AMP_E_CORES;/return parked == ~0u ? boot : parked;/
QoS modes offer parked M3s|s/return parked | AMP_E_CORES;/return ~0u;/
ui_cpu0 not stood down|s/!amp_mode_valid(mode) ? ui_cpu0 : 0u;/!amp_mode_valid(mode) ? ui_cpu0 : ui_cpu0;/
interface groups not exempt|s/return mode == AMP_MODE_QOS_UI_P \&\& ui ? AMP_P : amp_home(mode, bucket);/return (void)ui, amp_home(mode, bucket);/
every group exempt in mode 3|s/return mode == AMP_MODE_QOS_UI_P \&\& ui ? AMP_P : amp_home(mode, bucket);/return (void)ui, mode == AMP_MODE_QOS_UI_P ? AMP_P : amp_home(mode, bucket);/
mode 3 places as symmetric|s/^\tcase AMP_MODE_QOS_UI_P:$//
an unknown mode is not symmetric|s/return mode <= AMP_MODE_MAX;/return mode <= AMP_MODE_MAX + 2;/
tuned utility spills up freely|s/return bucket >= AMP_BUCKET_BG ? none : weighted;/return bucket >= AMP_BUCKET_BG ? none : free_spill;/
tuned background spills up|s/return bucket >= AMP_BUCKET_BG ? none : weighted;/return bucket > AMP_BUCKET_BG ? none : weighted;/
tuning ignores the interface's from|s/if (bucket < from \&\& bucket < ui_from) {/if (bucket < from \&\& ui_from != 0) {/
interface from in every mode|s/if (ui \&\& mode == AMP_MODE_QOS_UI_P) {/if (ui) {/
interface defaults to the daemons' rule|s/return amp_tune_from_valid(from) \&\& from != AMP_TUNE_MODE ? from : AMP_BUCKETS;/return amp_tune_from_valid(from) \&\& from != AMP_TUNE_MODE ? from : AMP_BUCKET_UT;/
tuning takes interactive buckets|s/from >= AMP_BUCKET_DF \&\& from <= AMP_BUCKETS/from >= AMP_BUCKET_FG \&\& from <= AMP_BUCKETS/
tuned spill unbounded|s/return spill == AMP_TUNE_MODE || spill <= AMP_SPILL_MAX;/return spill == AMP_TUNE_MODE || spill <= 4 * AMP_SPILL_MAX;/
tuned spill ignored|s/return amp_tune_spill_valid(t->spill) \&\& t->spill != AMP_TUNE_MODE ? t->spill : AMP_SPILL_WEIGHT;/return (void)t, AMP_SPILL_WEIGHT;/
down ignored|s/return amp_down(t) ? weighted : none;/return weighted;/
down inverted|s/return !amp_tune_down_valid(t->down) || t->down != 0u;/return amp_tune_down_valid(t->down) \&\& t->down == 0u;/
down takes any value|s/return down == AMP_TUNE_MODE || down <= 1u;/return down == AMP_TUNE_MODE || down <= 2u;/
BROKEN
echo "amp-policy: $n broken variants, each failed as it must"
