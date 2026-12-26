#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Every scene of pvr-compositor with this Mac's GPU, then with the Pixel 10's driver, and how far they are apart (look.py). The
# pictures stay in TO: Apple's shaders drew them.
# usage: pvr-metal/tests/compositor/on-mac.sh PVR_COMPOSITOR TO [SCENE...]      (whole paths; made by pvr-metal/tests/compositor/build.py)
#   COMPOSITOR_FAMILY  which family of Apple's GPUs the Mac says it is (3, the Pixel's)
set -e
[ $# -ge 2 ] || { sed -n '3,6s/^# //p' "$0" >&2; exit 2; }
tool=$1 to=$2
shift 2
export COMPOSITOR_FAMILY=${COMPOSITOR_FAMILY:-3} COMPOSITOR_CACHE=${COMPOSITOR_CACHE:-$to/cache}
mkdir -p "$to" "$COMPOSITOR_CACHE"
[ $# -gt 0 ] || set -- $("$tool")
wrong=0
for scene; do
	for who in apple ours; do
		: >"$to/$scene.$who"
		nice "$tool" $who "$scene" "$to/$scene.$who" 2>"$to/$scene.$who.log" || echo "$scene: $who ended with $?"
	done
	grep '^\(REFUSED\|MISSING\)' "$to/$scene.ours.log" | sort | uniq -c
	python3 -I "$(dirname "$0")/look.py" "$to" "$scene" || wrong=1
done
exit $wrong
