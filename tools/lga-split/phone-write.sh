#!/system/bin/sh
# SPDX-License-Identifier: MIT-0
# usage: phone-write.sh DISK BLOCKS DIRECTORY
# Runs on the phone as root, started by phone.py: writes the partition table of LUN 0, one block of 4096 bytes at a time, each on the
# medium and read back from it before the next. All of it is on the phone before it starts, so a pulled cable does not stop it halfway.
# DIRECTORY holds: new, the blocks; list, a line "block sha256" for each; before and after, the sha256 of the disk's two ends.
# Android's shell counts in 32 bits: blocks and sectors fit (up to 1 TB), bytes would not.
trap '' HUP PIPE
D=$1 N=$2 W=$3
sum() { sha256sum | cut -c1-64; }
ends() {
	blockdev --flushbufs "$D"
	{ dd if="$D" bs=4096 count=6; dd if="$D" bs=4096 skip=$((N - 5)) count=5; } 2>/dev/null | sum
}
stop() { echo "STOPPED: $1"; exit 1; }

[ "$(blockdev --getsz "$D")" = $((N * 8)) ] || stop "$D is not a disk of that size. Nothing was written"
[ "$(ends)" = "$(cat "$W/before")" ] || stop "the table is not the one the plan was made for. Nothing was written"
while read -r at want; do
	{ [ "$at" -ge 1 ] && [ "$at" -le 5 ]; } || { [ "$at" -ge $((N - 5)) ] && [ "$at" -lt "$N" ]; } || stop "block $at is not the table's. Nothing was written"
done < "$W/list"
i=0
while read -r at want; do
	dd if="$W/new" of="$D" bs=4096 skip=$i seek="$at" count=1 conv=notrunc,fsync 2>/dev/null || stop "write $i, block $at"
	blockdev --flushbufs "$D"
	[ "$(dd if="$D" bs=4096 skip="$at" count=1 2>/dev/null | sum)" = "$want" ] || stop "write $i, block $at reads back as something else"
	i=$((i + 1))
done < "$W/list"
[ "$(ends)" = "$(cat "$W/after")" ] || stop "all is written, but the table is not the one planned"
echo "WRITTEN: $i blocks"
