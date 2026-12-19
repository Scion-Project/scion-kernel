#!/bin/bash
# SPDX-License-Identifier: MIT-0
# gate channel/cachefix.sh ROOT_MOUNT: the dyld shared cache fixes every Scion root needs, made sure of on a channel root
# (mkroot.sh runs it on its clone). They are cache-pipeline steps 5c-5e (tools/ios27/fullroot/pipeline/cache-pipeline.sh),
# but a channel root is a clone of a base pulled from a phone, and a base whose cache lacks them passes that on to every
# channel made from it: the Dec 2026 bases did (check-root.sh: "Swift concurrency deadlines still assume 24 MHz"), so
# Task.sleep returned at once and Settings' indexing-progress row polled spotlightknowledged.updater in a loop (the updater
# at 35-45 % of an M3 while Settings is open; docs/ios27/TIMEBASE.md, docs/ios27/PACING.md).
#   5c swift-timebase.py  Swift concurrency's deadlines in the S9's 26 MHz ticks
#   5d audio-timebase.py  the audio stack's host clock in 26 MHz ticks
#   5e cntfrq-fix.py      the CNTFRQ_EL0 readers (CNTFRQ_FIX=0 skips it, as the pipeline does)
# Each tool is idempotent: a cache already patched is said and left alone. The root's cache is hard links of the cryptex's,
# so one write covers both. Afterwards each tool's dry run must say "already patched", or this fails (exit 1).
# TOOLS= (default: this checkout's tools/ios27) and PY= (python3) are for the test (gate/channel/cachefix-test.sh).
set -u
MNT=$1; TOOLS=${TOOLS:-$(cd "$(dirname "$0")/../../tools/ios27" && pwd)}; PY=${PY:-python3}
C=$MNT/System/Library/Caches/com.apple.dyld
[ -f "$C/dyld_shared_cache_arm64e" ] || { echo "cachefix: no cache at $C"; exit 1; }
fixes="swift-timebase audio-timebase"; [ "${CNTFRQ_FIX:-1}" = 1 ] && fixes="$fixes cntfrq-fix"
rc=0
for t in $fixes; do
	out=$("$PY" -I "$TOOLS/speed/$t.py" "$C" 2>&1) || { echo "cachefix: $t failed: $(echo "$out" | tail -1)"; rc=1; continue; }
	if "$PY" -I "$TOOLS/speed/$t.py" "$C" --dry-run 2>&1 | grep -q "already patched"; then
		echo "cachefix: $t: $(echo "$out" | grep -q "already patched" && echo "was already patched" || echo "patched now")"
	else
		echo "cachefix: $t: still not patched after the write"; rc=1
	fi
done
[ $rc = 0 ] && echo "CACHEFIX-OK" || echo "CACHEFIX-FAILED"
exit $rc
