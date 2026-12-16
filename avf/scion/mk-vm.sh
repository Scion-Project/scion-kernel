#!/bin/bash
# SPDX-License-Identifier: MIT-0
# avf/scion/mk-vm.sh OUT: the iOS 16.5 (AVF) VM folder for the Scion app, built in one command on this machine.
#
# It makes what the Scion repository's "ios-bundle" workflow makes, minus the app and the encryption, for when Actions
# do not run or the files should never leave this computer:
#
#   OUT/vm/Image          avfboot (avf/shim), with the iPhone identity of your IPSW
#   OUT/vm/payload.bin    the kernel (ios-16.5 profile, every driver's default: no .config) and the small root (root.apfs)
#   OUT/vm/system.apfs    the system image, iOS 16.5 from your own IPSW (userland/build.sh GL=gfx REST=1)
#   OUT/vm/avf.properties avf/scion/avf.properties (PARAMS= appends boot-arguments to its params line)
#   OUT/register-install.py, OUT/SHA256SUMS, OUT/BUILD-INFO.txt (the commits, the profile, the tools and every file's hash)
#
# Then, with the phone on USB: Scion's tools/install-ios-bundle.sh, copied next to OUT/vm as OUT/install.sh, with the app
# as OUT/scion.apk (or the app already on the phone), installs it as "iOS 16.5 (AVF)". docs/CHRISTMAS-PIXEL10.md in the
# Scion repository is the walk-through.
#
#   avf/scion/mk-vm.sh OUT                 everything. Needs sysimage/ unpacked from your iOS 16.5 IPSW for iPhone10,3
#                                          (sysimage/unpack.sh IPSW, then xnuloader/mkidentity.sh): the small root takes
#                                          its launchd jobs from it too, so there is no build of the root without it
#   VK_DIR=DIR                             the guest's Vulkan (tools/gfxstream/mk-vk.sh ios, needs Xcode), as the workflow
#   JOBS=N                                 parallel compile jobs (default: the CPU count)
#   CHECK=1 avf/scion/mk-vm.sh OUT         rebuild nothing; check OUT's files against its SHA256SUMS and say what changed
#                                          in the tree since BUILD-INFO.txt was written
#
# What it refuses: an OUT inside this repository's work tree (the files carry Apple's code and your IPSW's identity and
# are never committed or published), a .config (the AVF guest is built with every driver's default, as the workflow
# builds it: `mv .config` first), and a kernel tree for another OS profile.
# Nothing here talks to a phone.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
TOP=$(cd "$HERE/../.." && pwd)
OUT=${1:?usage: avf/scion/mk-vm.sh OUT (a folder outside this repository)}
# where OUT is, before anything is made there (it may not exist yet)
OUT=$(python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$OUT")
cd "$TOP"
umask 022

die() { echo "mk-vm: $*" >&2; exit 1; }
sum() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }
step() { echo "== mk-vm: $*"; }

# --- the checks that need nothing built -----------------------------------------------------------------------
case "$OUT/" in
"$TOP"/*) die "$OUT is inside the repository ($TOP): the VM's files carry Apple's code and your identity; put them elsewhere" ;;
esac
mkdir -p "$OUT"
if [ "${CHECK:-0}" = 1 ]; then
	[ -f "$OUT/SHA256SUMS" ] || die "$OUT has no SHA256SUMS: nothing to check"
	(cd "$OUT" && if command -v sha256sum >/dev/null; then sha256sum -c SHA256SUMS; else shasum -a 256 -c SHA256SUMS; fi)
	was=$(sed -n 's/^scion-kernel *//p' "$OUT/BUILD-INFO.txt" | cut -d' ' -f1)
	now=$(git rev-parse HEAD)
	if [ "$was" = "$now" ]; then echo "mk-vm: the tree is still at $now"; else
		echo "mk-vm: the tree moved: $was -> $now; files that matter to the guest that changed:"
		git diff --stat "$was" "$now" -- avf xnuloader drivers xnu profiles userland | tail -20
	fi
	exit 0
fi
[ ! -f .config ] || die ".config exists: the AVF guest is built with every driver's default (no .config), as the ios-bundle workflow builds it; move it away first"
PROFILE=$(OS_PROFILE_QUIET=1 python3 tools/os-profile.py name)
[ "$PROFILE" = ios-16.5 ] || die "the OS profile is $PROFILE; the AVF guest is the ios-16.5 line (unset OS_PROFILE, or .os-profile)"
[ -f xnuloader/identity.h ] || die "no xnuloader/identity.h: unpack your IPSW (sysimage/unpack.sh IPSW) and run xnuloader/mkidentity.sh"
# userland/build.sh takes the root's launchd jobs from sysimage/rootfs and makes the system image only when sysimage/
# has its manifest and the shared cache (its DARWIN and CACHE): without them it builds a root with no Apple job and no
# system image, and says nothing
if [ ! -d sysimage/rootfs/System/Library/LaunchDaemons ] || [ ! -f sysimage/system.manifest ] ||
	[ ! -d sysimage/20F66__iPhone10,3_6 ]; then
	die "no unpacked iOS 16.5 IPSW in sysimage/ (sysimage/unpack.sh IPSW: rootfs/, system.manifest, 20F66__iPhone10,3_6/)"
fi
JOBS=${JOBS:-$( (sysctl -n hw.ncpu || nproc) 2>/dev/null || echo 4)}

# --- the kernel ---------------------------------------------------------------------------------------------------
step "the kernel (ios-16.5, every driver's default)"
[ -d xnu-src/xnu-8796.121.2 ] || xnu/apply.sh
KLOG="$OUT/kernel-build.log"
KERNEL_LOG="$KLOG" JOBS="$JOBS" tools/make-kernel.sh > "$KLOG.out" 2>&1 || { tail -40 "$KLOG.out"; die "the kernel did not build (log: $KLOG.out)"; }
grep -q '^make-kernel: built' "$KLOG.out" || { tail -20 "$KLOG.out"; die "make-kernel did not say built"; }
KERNEL=xnu-src/xnu-8796.121.2/BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837
[ -f "$KERNEL" ] || die "no $KERNEL"

# --- avfboot ------------------------------------------------------------------------------------------------------
step "avfboot"
avf/shim/build.sh > "$OUT/avfboot-build.log" 2>&1 || { cat "$OUT/avfboot-build.log"; die "avfboot did not build"; }

# --- the small root and the system image --------------------------------------------------------------------------
step "the small root and the system image (userland/build.sh GL=gfx REST=1)"
# shellcheck disable=SC1091
( . ./xnu-env.sh && cd userland && GL=gfx REST=1 ${VK_DIR:+VK_DIR="$VK_DIR"} bash build.sh ) > "$OUT/userland-build.log" 2>&1 ||
	{ tail -40 "$OUT/userland-build.log"; die "the user space did not build (log: $OUT/userland-build.log)"; }
[ -f userland/root.apfs ] || die "no userland/root.apfs"

# --- the folder ---------------------------------------------------------------------------------------------------
step "the VM folder: $OUT/vm"
mkdir -p "$OUT/vm"
python3 xnuloader/mkpayload.py -o "$OUT/vm/payload.bin" kernel="$KERNEL" ramdisk=userland/root.apfs > /dev/null
cp -p avf/shim/out/Image "$OUT/vm/Image"
cp -p avf/scion/avf.properties "$OUT/vm/avf.properties"
if [ -n "${PARAMS:-}" ]; then
	python3 - "$OUT/vm/avf.properties" "$PARAMS" <<'EOF'
import sys
p, extra = sys.argv[1], sys.argv[2]
lines = open(p).read().split('\n')
n = sum(1 for l in lines if l.startswith('params='))
if n != 1:
    sys.exit(f'mk-vm: {p} has {n} params= lines, expected 1')
open(p, 'w').write('\n'.join(l + ' ' + extra if l.startswith('params=') else l for l in lines))
EOF
fi
cp -p avf/scion/register-install.py "$OUT/register-install.py"
[ -f userland/system.apfs ] || die "the user space built no userland/system.apfs"
# a copy-on-write clone on APFS (cp -c), else a copy: the image is 2.5 GB
cp -c userland/system.apfs "$OUT/vm/system.apfs" 2>/dev/null || cp userland/system.apfs "$OUT/vm/system.apfs"

# --- what it is ---------------------------------------------------------------------------------------------------
FORK=$(OS_PROFILE_QUIET=1 python3 tools/os-profile.py get fork_commit)
DIRTY=$(git status --porcelain --untracked-files=no | wc -l | tr -d ' ')
{
	echo "iOS 16.5 (AVF) VM folder, built $(date -u +%Y-%m-%dT%H:%MZ) on $(uname -sm) by avf/scion/mk-vm.sh"
	echo "scion-kernel $(git rev-parse HEAD) ($([ "$DIRTY" = 0 ] && echo clean || echo "$DIRTY files changed, not committed"))"
	echo "profile      $PROFILE, xnu fork $FORK"
	echo "kernel       $KERNEL, $(wc -c < "$KERNEL" | tr -d ' ') bytes, sha256 $(sum "$KERNEL")"
	echo "root.apfs    $(wc -c < userland/root.apfs | tr -d ' ') bytes, sha256 $(sum userland/root.apfs)"
	echo "system.apfs  $(wc -c < "$OUT/vm/system.apfs" | tr -d ' ') bytes"
	echo "params       $(sed -n 's/^params=//p' "$OUT/vm/avf.properties")"
	echo "tools        $(clang --version 2>/dev/null | head -1); $(python3 --version 2>&1)"
	echo "Not for publishing: vm/ carries Apple's iOS files and the identity of the builder's own IPSW."
} > "$OUT/BUILD-INFO.txt"
(cd "$OUT" && find vm register-install.py -type f | sort | while read -r f; do echo "$(sum "$f")  $f"; done > SHA256SUMS)
cat "$OUT/BUILD-INFO.txt"
echo "mk-vm: done. Next: Scion's tools/install-ios-bundle.sh as $OUT/install.sh (and the app as $OUT/scion.apk), then ./install.sh"
