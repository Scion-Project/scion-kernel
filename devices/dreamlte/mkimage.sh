#!/bin/bash
# SPDX-License-Identifier: MIT-0
# Galaxy S8 (SM-G950F, dreamlte) boot image builder:
#   devices/dreamlte/mkimage.sh [-o xnu-dreamlte.img] [-k kernel] [-r root.apfs] [-l loader.efi] [-s SECS] [-q] [-n] [boot-args...]
# The kernel is make dreamlte_defconfig kernel's; the boot-arguments are that configuration's with a run's own over them (-n: only
# the run's). The UEFI is not here: mkxnuimg.py takes it from a Mu-Silicium tree built for dreamlte (uefi/README.md), or UEFI_FD=.
set -e
START=$PWD
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
OUT=$ROOT/xnu-dreamlte.img K=$ROOT/hakios-kernel RD=$ROOT/userland/root.apfs L=$ROOT/xnuloader/loader.efi SECS=120 VERBOSE=-v
DEFAULTS=1
while getopts o:k:r:l:s:qn opt; do
	case $opt in
	o) OUT=$OPTARG ;; k) K=$OPTARG ;; r) RD=$OPTARG ;; l) L=$OPTARG ;; s) SECS=$OPTARG ;; q) VERBOSE= ;; n) DEFAULTS= ;;
	*) sed -n 2,6p "$0"; exit 2 ;;
	esac
done
shift $((OPTIND - 1))
abs() { case "$1" in /*) echo "$1" ;; *) echo "$START/$1" ;; esac; }
OUT=$(abs "$OUT") K=$(abs "$K") RD=$(abs "$RD") L=$(abs "$L")
for f in "$L" "$K" "$RD"; do
	[ -f "$f" ] || { echo "mkimage.sh: $f is missing (make loader, make kernel, userland/build.sh)" >&2; exit 1; }
done
ARGS="$*"
if [ -n "$DEFAULTS" ]; then
	if grep -q '^CONFIG_DEVICE="dreamlte"' .config 2>/dev/null; then FROM=; else FROM="--defconfig dreamlte_defconfig"; fi
	ARGS=$(python3 tools/hakios-config.py args $FROM --with "$ARGS")
fi
ARGS="${VERBOSE:+$VERBOSE }loader_platform=dreamlte $ARGS"
LINE="loader_return_after=$SECS epoch=$(date +%s) $ARGS"
[ $(( ${#LINE} + 110 )) -le 607 ] || echo "mkimage.sh: WARNING: ${#LINE} characters of arguments and about 110 of the loader's: more than the 607 the kernel holds; the end will be cut" >&2
P=$(mktemp "${TMPDIR:-/tmp}/dreamlte-payload.XXXXXX")
trap 'rm -f "$P"' EXIT
python3 xnuloader/mkpayload.py -o "$P" loader.efi="$L" kernel="$K" ramdisk="$RD" \
	--cmdline "$LINE" >/dev/null
UEFI_TARGET=dreamlte python3 mkxnuimg.py -p "$P" -o "$OUT"
echo "mkimage.sh: $OUT: in TWRP, adb push it to /sdcard and Install Image to Boot (or heimdall flash --BOOT $OUT)"
if [ "$SECS" = 0 ]; then LIMIT="no time limit"; else LIMIT="the run returns after $SECS s"; fi
echo "mkimage.sh: boot-args: $ARGS; $LIMIT"
