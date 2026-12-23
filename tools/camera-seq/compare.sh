#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/camera-seq/compare.sh [BASE]: the Galaxy S9 camera driver's sequences (register writes and reads, I2C, pins, SMCs,
# delays and its log lines) under every scenario of tools/camera-seq/scenarios, at BASE (default: the merge base with
# origin/main) and in the working tree, compared line by line. A difference fails (it prints the first lines of each), unless
# CAMSEQ_EXPECT_CHANGE=1: a pull request that changes the camera's behaviour on purpose says so (CI: the label
# "camera behaviour change") and its traces' differences are its evidence. Each scenario of the working tree is also run twice:
# the harness must be deterministic. And no scenario may write to a module's EEPROM (its calibration). An arm64 host only (the driver's inline assembly runs natively), or one with
# an emulator (CAMSEQ_RUN, seq.sh); elsewhere it says so and passes.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
case ${CAMSEQ_RUN:+emulated}$(uname -m) in
arm64 | aarch64 | emulated*) ;;
*)
	echo "camera-seq: skipped: this is $(uname -m), and the harness runs the driver natively on arm64"
	exit 0
	;;
esac
BASE=${1:-$(git -C "$ROOT" merge-base HEAD origin/main)}
W=$(mktemp -d "${TMPDIR:-/tmp}/camera-cmp.XXXXXX")
trap 'rm -rf "$W"' EXIT
mkdir -p "$W/base" "$W/out"
git -C "$ROOT" archive "$BASE" drivers socs userland/src/hakios.camera.h | tar -x -C "$W/base"
fail=0 changed=0
grep -v '^#' "$HERE/scenarios" | while read -r name secs args; do
	[ -n "$name" ] || continue
	sh "$HERE/seq.sh" "$W/base" "$W/out/$name.base" "$args" "$secs"
	sh "$HERE/seq.sh" "$ROOT" "$W/out/$name.new" "$args" "$secs"
	sh "$HERE/seq.sh" "$ROOT" "$W/out/$name.again" "$args" "$secs"
	n=$(wc -l < "$W/out/$name.new" | tr -d ' ')
	w=$(grep -c ' W[0-9]* \| i2c .* W ' "$W/out/$name.new" || true)
	# the calibration is read, never written: to the EEPROMs (0x51) only the register address before a read (no stop)
	if grep ' i2c [^:]*: 0x51 W ' "$W/out/$name.new" | grep -qv '(no stop)'; then
		echo "camera-seq: $name ($args): A WRITE TO A MODULE'S EEPROM:"
		grep ' i2c [^:]*: 0x51 W ' "$W/out/$name.new" | grep -v '(no stop)' | head -5
		echo fail > "$W/failed"
	fi
	if ! cmp -s "$W/out/$name.new" "$W/out/$name.again"; then
		echo "camera-seq: $name ($args): NOT DETERMINISTIC (two runs of the same tree differ)"
		diff "$W/out/$name.new" "$W/out/$name.again" | head -20
		echo fail > "$W/failed"
	elif cmp -s "$W/out/$name.base" "$W/out/$name.new"; then
		echo "camera-seq: $name ($args): the same, $n lines ($w writes)"
	else
		echo "camera-seq: $name ($args): DIFFERENT from $BASE"
		diff -u "$W/out/$name.base" "$W/out/$name.new" | head -60
		echo diff >> "$W/changed"
	fi
done
[ ! -e "$W/failed" ] || exit 1
if [ -e "$W/changed" ] && [ "${CAMSEQ_EXPECT_CHANGE:-0}" != 1 ]; then
	echo "camera-seq: the sequences changed; a behaviour change says so (CAMSEQ_EXPECT_CHANGE=1, CI's label \"camera behaviour change\")"
	exit 1
fi
