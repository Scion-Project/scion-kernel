#!/bin/bash
# SPDX-License-Identifier: MIT-0
# Does the Pixel 10's iOS 27 kernel still start? The gate scion-ci runs after it builds one (ci/scion-ci/builds.py,
# build/kernel-p10-ios27), and what to run by hand before an image goes near a phone.
#
# The kernel (MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 make kernel) goes through the whole chain the phone uses, in QEMU:
# the Tensor G5's boot shim at EL2, xnuloader, XNU, two cores through the shim's PSCI, the kernel's own UFS driver reading
# a GUID partition table off QEMU's UFS device (read only on the host and in XNU), `userdata` mounted as the root, and
# process 1: this repository's static `hello` as /sbin/launchd. It passes when every line of WANT is in the log, in order,
# and no panic came before process 1 spoke. (The panic after it is hello leaving: process 1 may not exit.)
#
# What this does not show: anything of the phone. QEMU's `virt` has none of the Tensor G5's blocks, so no lga_* driver
# runs here (each is behind its own boot argument, none given, but the display's and the panel's, which start by themselves on the
# phone alone: drivers/soc/lga/hakios.lga_board.h); Google's cores, the boot loader's state, the panel and every
# timing are the phone's to answer. A pass means the kernel is whole; it does not mean it runs on a Pixel 10.
#
#   qemu/frankel-ios27-gate.sh [KERNEL]         (default ./hakios-kernel)
#
# env: ADT, a device tree of your own IPSW for the loader's identity (make loader), needed unless xnuloader/loader.efi is
#      there; OUT (out-frankel-gate); SECS (100). macOS only: the root is made with hdiutil.
set -eo pipefail
TOP=$(cd "$(dirname "$0")/.." && pwd)
cd "$TOP"
K=${1:-$TOP/hakios-kernel}
OUT=${OUT:-$TOP/out-frankel-gate}
SECS=${SECS:-100}
[ -f "$K" ] || { echo "frankel-ios27-gate: no kernel at $K (MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 make kernel)" >&2; exit 2; }
[ "$(uname)" = Darwin ] || { echo "frankel-ios27-gate: macOS only (hdiutil makes the root)" >&2; exit 2; }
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
	ADT=$ADT make loader > "$OUT/loader.log" 2>&1 || { tail -20 "$OUT/loader.log" >&2; exit 2; }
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
export QEMU_EXTRA="-drive file=$OUT/ufs-lun0.img,if=none,id=lu0,format=raw,readonly=on -device ufs,id=ufs0 -device ufs-lu,drive=lu0,bus=ufs0,lun=0"
# (process 1 leaving is a panic, after which QEMU stands still until qemu-test.sh's timeout: so the run is ended here, as
# soon as process 1 has spoken or the kernel has panicked, or after SECS)
socs/lga/shim/qemu-test.sh "$SECS" adt_layer=s9 cpus=2 hello_wait=20 ufs_native=4 ufs_native_soc=lga-qemu ufs_native_ro=1 \
	ufs_native_step=5 rd=ufsroot0 ufs_root=userdata > "$OUT/qemu.log" 2>&1 &
run=$!
waited=0
while kill -0 $run 2>/dev/null && [ $waited -lt "$SECS" ]; do
	grep -a -q -e 'Hello from user space on Darwin!' -e 'panic(' "$OUT/qemu.log" 2>/dev/null && break
	sleep 2
	waited=$((waited + 2))
done
sleep 2
pkill -f "qemu-system-aarch64.*$OUT/Image" 2>/dev/null || true
wait $run 2>/dev/null || true

python3 - "$OUT/qemu.log" <<'PY'
import sys
WANT = ["platform qemu-lga", "SWEET CPU: 2/2 CPUs initialized", "GPT right", "FRANKEL: root on the UFS partition userdata: found",
        "BSD root: ufsroot0", "Hello from user space on Darwin!"]
log = open(sys.argv[1], errors="replace").read()
at = 0
for want in WANT:
    found = log.find(want, at)
    if found < 0:
        last = [line for line in log[at:].splitlines() if line.strip()][-12:]
        sys.exit("frankel-ios27-gate: FAILED: no '%s' after the lines before it; the log's last lines:\n  %s\n(%s)"
                 % (want, "\n  ".join(last), sys.argv[1]))
    at = found
panic = log.find("panic(")
if 0 <= panic < at:
    sys.exit("frankel-ios27-gate: FAILED: a panic before process 1 spoke (%s)" % sys.argv[1])
print("frankel-ios27-gate: passed: shim, xnuloader, XNU on 2 cores, the root off the UFS device, process 1 (%d lines of log)"
      % log.count("\n"))
PY
