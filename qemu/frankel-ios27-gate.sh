#!/bin/bash
# SPDX-License-Identifier: MIT-0
# Does the Pixel 10's iOS 27 kernel still start? The gate scion-ci runs after it builds one (ci/scion-ci/builds.py,
# build/kernel-p10-ios27), and what to run by hand before an image goes near a phone.
#
# The kernel (MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 make kernel) goes through the whole chain the phone uses, in QEMU:
# the Tensor G5's boot shim at EL2, xnuloader, XNU, two cores through the shim's PSCI, the kernel's own UFS driver reading
# a GUID partition table off QEMU's UFS device (read only on the host and in XNU), `userdata` mounted as the root, and
# process 1: this repository's static `hello` as /sbin/launchd. Twice: once process 1 leaves (a panic), once the run's
# time is up (lga_restart_after=). Each time the kernel has to restart the machine by itself, and the console it kept in
# RAM (the zone Android's pstore shows on the phone) has to hold the run's lines when read the way Linux reads it:
# qemu/frankel-ios27-gate.py has the lines.
#
# What this does not show: anything of the phone. QEMU's `virt` has none of the Tensor G5's blocks, so no lga_* driver
# runs here (each is behind its own boot argument, none given, but the display's and the panel's, which start by themselves on the
# phone alone: drivers/soc/lga/board/hakios.lga_board.h); Google's cores, the boot loader's state, the panel and every
# timing are the phone's to answer. A pass means the kernel is whole; it does not mean it runs on a Pixel 10.
#
#   qemu/frankel-ios27-gate.sh [KERNEL]         (default ./hakios-kernel)
#
# env: ADT, the decoded device tree of your own IPSW for the loader's identity, needed unless xnuloader/loader.efi or
#      xnuloader/identity.h is there; GATE_OUT (out-frankel-gate: emptied first); SECS (100: how long one run may take).
#      macOS only: the root is made with hdiutil. OUT from outside is not read: scion-ci's jobs have it set to the
#      directory they keep the kernel in, and the gate emptied that, kernel and all, before it started it.
set -eo pipefail
TOP=$(cd "$(dirname "$0")/.." && pwd)
cd "$TOP"
K=${1:-$TOP/hakios-kernel}
OUT=${GATE_OUT:-$TOP/out-frankel-gate}
SECS=${SECS:-100}
[ -f "$K" ] || { echo "frankel-ios27-gate: no kernel at $K (MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 make kernel)" >&2; exit 2; }
[ "$(uname)" = Darwin ] || { echo "frankel-ios27-gate: macOS only (hdiutil makes the root)" >&2; exit 2; }
# the scratch directory is emptied below: never one with the kernel in it
[ ! "$K" -ef "$OUT/$(basename "$K")" ] || { echo "frankel-ios27-gate: the kernel $K is in GATE_OUT=$OUT, which the gate empties: give another" >&2; exit 2; }
[ -f socs/lga/shim/qemu-test.sh ] || python3 tools/hakios-device.py sync lga
rm -rf "$OUT"
mkdir -p "$OUT/bin" "$OUT/mnt"
# qemu-test.sh ends QEMU with timeout(1), which macOS does not have
command -v timeout >/dev/null || {
	printf '#!/bin/sh\nsecs=$1; shift\nexec perl -e '"'"'alarm shift; exec @ARGV'"'"' "$secs" "$@"\n' > "$OUT/bin/timeout"
	chmod +x "$OUT/bin/timeout"
	PATH=$OUT/bin:$PATH
}

if [ ! -f xnuloader/loader.efi ]; then
	[ -n "$ADT" ] || { echo "frankel-ios27-gate: no xnuloader/loader.efi, and no ADT= to make one with (make loader)" >&2; exit 2; }
	# the identity straight from the decoded tree (mkidentity.sh wants the IPSW's packed one); it stays in this worktree
	[ -f xnuloader/identity.h ] || { [ -f "$ADT" ] && python3 xnuloader/mkidentity.py "$ADT" > "$OUT/identity.h" && cp "$OUT/identity.h" xnuloader/identity.h; } ||
		{ echo "frankel-ios27-gate: no identity out of ADT=$ADT (xnuloader/mkidentity.py)" >&2; exit 2; }
	rm -f "$OUT/identity.h"
	make loader > "$OUT/loader.log" 2>&1 || { tail -20 "$OUT/loader.log" >&2; exit 2; }
fi
[ -f userland/hello ] || make hello > "$OUT/hello.log" 2>&1 || { tail -20 "$OUT/hello.log" >&2; exit 2; }

# the root: 16 MiB of HFSX with hello as /sbin/launchd, as `userdata` of a 4096-byte-block GPT
hdiutil create -quiet -size 16m -fs HFSX -volname IOSROOT -layout NONE "$OUT/root.dmg"
hdiutil attach -quiet -nobrowse -mountpoint "$OUT/mnt" "$OUT/root.dmg"
trap 'hdiutil detach -quiet "$OUT/mnt" 2>/dev/null || true' EXIT
mkdir -p "$OUT/mnt/sbin" "$OUT/mnt/dev"
cp userland/hello "$OUT/mnt/sbin/launchd"
hdiutil detach -quiet "$OUT/mnt"
trap - EXIT
python3 tools/mkgpt.py "$OUT/ufs-lun0.img" "userdata:20:$OUT/root.dmg" > /dev/null

export KERNEL=$K ROOT_IMG=$TOP/userland/hello OUT QEMU_CPU=cortex-a76 QEMU_SMP=2 QEMU_MEM=4G
# QEMU's RAM in a file, so that what the kernel left in the console zone (xnuloader's platform qemu-lga: 0xE0000000,
# 64 KB, 0xA0000000 into the RAM) can be read after the machine has gone, as Android reads the phone's after a restart
export QEMU_EXTRA="-drive file=$OUT/ufs-lun0.img,if=none,id=lu0,format=raw,readonly=on -device ufs,id=ufs0 -device ufs-lu,drive=lu0,bus=ufs0,lun=0 -object memory-backend-file,id=ram,size=4G,mem-path=$OUT/ram.bin,share=on -machine memory-backend=ram"

# run NAME ARGS...: one start of the kernel. It has to end by itself: the kernel restarts the machine (PSCI through the
# shim, drivers/soc/lga/restart/hakios.lga_restart.c), which ends QEMU. A machine still there after SECS is ended here and fails.
# wdt=-1: XNU's checks on how long interrupts stay masked read the host's clock here: a busy Mac failed them, not the kernel.
run() {
	name=$1
	shift
	rm -f "$OUT/ram.bin"
	socs/lga/shim/qemu-test.sh "$SECS" adt_layer=s9 wdt=-1 cpus=2 ufs_native=4 ufs_native_soc=lga-qemu ufs_native_ro=1 \
		ufs_native_step=5 rd=ufsroot0 ufs_root=userdata "$@" > "$OUT/$name.log" 2>&1 &
	pid=$!
	waited=0
	while kill -0 $pid 2>/dev/null && [ $waited -lt "$SECS" ]; do
		sleep 1
		waited=$((waited + 1))
	done
	stood=
	if kill -0 $pid 2>/dev/null; then
		stood=1
		pkill -f "qemu-system-aarch64.*$OUT/Image" 2>/dev/null || true
	fi
	wait $pid 2>/dev/null || true
	python3 "$TOP/qemu/frankel-ios27-gate.py" "$name" "$OUT/$name.log" "$OUT/ram.bin" "${stood:+stood}"
}

# 1. process 1 leaves after 5 s, which is a panic: the panic's restart
run panic hello_wait=5
# 2. process 1 stays; the kernel restarts the machine when its time is up
run timed hello_wait=300 lga_restart_after=60
echo "frankel-ios27-gate: passed"
