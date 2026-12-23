#!/bin/bash
# SPDX-License-Identifier: MIT-0
# usage: [BUS=ufs] vm.sh TEST DISK [LOG] [SECOND]     README.md. Image, android.cpio and root/ are looked for in $LAB (default: here).
# The processor is emulated (tcg): Android's own programs stop with SIGILL on what macOS's hypervisor shows of an Apple one.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
LAB=${LAB:-$HERE} TEST=$1 DISK=$2 LOG=$3 SECOND=$4
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
cp -R "$LAB/root" "$tmp/r"; mkdir -p "$tmp/r/android" "$tmp/r/lab" "$tmp/r/mnt"
(cd "$tmp/r/android" && cpio -idm < "$LAB/android.cpio" 2>/dev/null; rm -rf lib/modules)
cp "$HERE/init" "$tmp/r/init"; chmod 755 "$tmp/r/init"
cp "$HERE"/*.py "$HERE/adb" "$HERE"/../*.py "$HERE/../phone-write.sh" "$tmp/r/lab/"
(cd "$tmp/r" && find . | cpio -o -H newc 2>/dev/null | gzip -1 > "$tmp/initrd")
if [ "$BUS" = ufs ]; then	# as in the phone: one device, its units 0 and 1, blocks of 4096 bytes
	bus=(-device ufs,id=ufs0) unit0=ufs-lu,bus=ufs0,lun=0 unit1=ufs-lu,bus=ufs0,lun=1
else
	size=logical_block_size=4096,physical_block_size=4096
	bus=() unit0=nvme,serial=a,$size unit1=nvme,serial=b,$size
fi
file() {	# file NAME NODE: a disk image. On macOS QEMU writes a guest's "all zeros" out in full, 109 GB for one make_f2fs: use *.qcow2 there
	case $1 in
	*.qcow2) echo "driver=qcow2,node-name=$2,discard=unmap,file.driver=file,file.filename=$1" ;;
	*) echo "driver=file,filename=$1,node-name=$2,discard=unmap" ;;
	esac
}
drive=(-blockdev "$(file "$DISK" f0)")
if [ -n "$LOG" ]; then
	case $LOG in *.qcow2) ;; *) : > "$LOG" ;; esac
	drive+=(-blockdev "$(file "$LOG" l0)" -blockdev driver=blklogwrites,node-name=d0,file=f0,log=l0,log-sector-size=4096)
else
	drive+=(-blockdev driver=raw,node-name=d0,file=f0,discard=unmap,detect-zeroes=unmap)
fi
drive+=("${bus[@]}" -device "$unit0,drive=d0")
[ -z "$SECOND" ] || drive+=(-blockdev "$(file "$SECOND" e0)" -device "$unit1,drive=e0")
"${QEMU:-qemu-system-aarch64}" -M virt -accel tcg,thread=multi -cpu max,pauth-impdef=on -smp 4 -m "${MEM:-5G}" -nographic -no-reboot \
	-kernel "$LAB/Image" -initrd "$tmp/initrd" -append "console=ttyAMA0 loglevel=1 rdinit=/init lab=$TEST" "${drive[@]}"
