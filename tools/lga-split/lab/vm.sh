#!/bin/bash
# SPDX-License-Identifier: MIT-0
# usage: vm.sh TEST DISK [LOG] [SECOND]     README.md. Image, android.cpio and root/ are looked for in $LAB (default: here).
# The processor is emulated (tcg): Android's own programs stop with SIGILL on what macOS's hypervisor shows of an Apple one.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
LAB=${LAB:-$HERE} TEST=$1 DISK=$2 LOG=$3 SECOND=$4
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
cp -R "$LAB/root" "$tmp/r"; mkdir -p "$tmp/r/android" "$tmp/r/lab" "$tmp/r/mnt"
(cd "$tmp/r/android" && cpio -idm < "$LAB/android.cpio" 2>/dev/null; rm -rf lib/modules)
cp "$HERE/init" "$tmp/r/init"; chmod 755 "$tmp/r/init"
cp "$HERE"/*.py "$HERE"/../gpt.py "$HERE"/../layout.py "$HERE"/../f2fs.py "$tmp/r/lab/"
(cd "$tmp/r" && find . | cpio -o -H newc 2>/dev/null | gzip -1 > "$tmp/initrd")
nvme=logical_block_size=4096,physical_block_size=4096
drive=(-blockdev "driver=file,filename=$DISK,node-name=f0,discard=unmap")
if [ -n "$LOG" ]; then
	: > "$LOG"
	drive+=(-blockdev "driver=file,filename=$LOG,node-name=l0" -blockdev driver=blklogwrites,node-name=d0,file=f0,log=l0,log-sector-size=4096)
else
	drive+=(-blockdev driver=raw,node-name=d0,file=f0,discard=unmap,detect-zeroes=unmap)
fi
drive+=(-device "nvme,serial=a,drive=d0,$nvme")
[ -z "$SECOND" ] || drive+=(-blockdev "driver=file,filename=$SECOND,node-name=e0" -device "nvme,serial=b,drive=e0,$nvme")
"${QEMU:-qemu-system-aarch64}" -M virt -accel tcg,thread=multi -cpu max,pauth-impdef=on -smp 4 -m "${MEM:-5G}" -nographic -no-reboot \
	-kernel "$LAB/Image" -initrd "$tmp/initrd" -append "console=ttyAMA0 loglevel=1 rdinit=/init lab=$TEST" "${drive[@]}"
