#!/bin/bash
# SPDX-License-Identifier: MIT-0
# flash.sh : write what you built to a Galaxy S9 (SM-G960F) or S9+ (SM-G965F) that is in TWRP, over adb. The phone's serial is REQUIRED and is given
# to every adb call, so another phone on the same Mac is never touched. Only two partitions are ever written: BOOT (the image
# make-boot-image.sh made) and USERDATA (the root image; THIS ERASES EVERYTHING ANDROID KEPT IN /data). RECOVERY (TWRP), EFS and the
# boot loader are never written: TWRP stays your way back. Each write goes to the device fullroot/s9guard.py resolves from the
# phone's whole partition table (refused when the by-name link is bent: another name on the same device, EFS/RADIO/RECOVERY
# missing, a size that is not the partition's), never to the link as it points; the protected partitions (EFS, RADIO,
# RECOVERY, PARAM, ...) are hashed before and after, and a change is the failure it is. tools/ios27/s9/flash-guard-test.py.
# A BOOT image that make-boot-image.sh made names its board (--board), and is refused on the other phone (image-board.py).
#   flash.sh SERIAL pull-template OUT.img     copy the phone's RECOVERY partition (TWRP) to OUT.img: the --template of make-boot-image.sh
#   flash.sh SERIAL backup-boot OUT.img       copy the phone's BOOT partition to OUT.img (keep it: it is how Android boots)
#   flash.sh SERIAL boot IMG [reboot]         write IMG to BOOT, read it back, compare SHA-256; `reboot` then starts it
#   flash.sh SERIAL root IMG                  write the raw root image to USERDATA in 64 MiB pieces, each read back and compared;
#                                             an interrupted run resumes (state file beside IMG). Asks for the word ERASE first
#                                             (ERASE=yes skips the question). Before the first piece, the image's volume is
#                                             grown in place to fill USERDATA but its last 64 MiB, where the kernel keeps its
#                                             console log (hfs-grow.py --fit: the root is built as 32 GiB, a 64 GB S9's USERDATA
#                                             is about 52 GiB); KEEP_SIZE=1 writes it as it is. The
#                                             image's SHA-256 changes with it. A resumed run never grows it.
#   flash.sh SERIAL info                      model, recovery state, sizes of BOOT and USERDATA; s9guard's checks and hashes (reads only)
# ADB=<adb> if it is not on PATH (Android platform-tools).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ADB=${ADB:-adb}
SERIAL=${1:?usage: flash.sh SERIAL pull-template|backup-boot|boot|root|info ...}; CMD=${2:?command}; shift 2
die() { echo "flash: $*" >&2; exit 1; }
command -v "$ADB" >/dev/null || die "no adb ($ADB): install Android platform-tools, or ADB=<path>"
A=("$ADB" -s "$SERIAL")
GUARD="$HERE/../fullroot/s9guard.py"
fsize() { python3 -c 'import os, sys; print(os.path.getsize(sys.argv[1]))' "$1"; }
pin=$(mktemp "${TMPDIR:-/tmp}/adbpin.XXXXXX"); trap 'rm -f "$pin"' EXIT
printf '#!/bin/sh\ncase "$1" in kill-server|start-server) exit 0;; esac\nexec "%s" -s "%s" "$@"\n' "$(command -v "$ADB")" "$SERIAL" > "$pin"; chmod +x "$pin"
[ "$("${A[@]}" get-state 2>/dev/null)" = recovery ] || die "$SERIAL is not in recovery (TWRP): boot it with Volume Up + Bixby + Power"
model=$("${A[@]}" shell getprop ro.product.device | tr -d '\r')
case "$model" in
starlte*) board=starlte ;;
star2lte*) board=star2lte ;;
*) die "this is '$model', not a Galaxy S9 (starlte) or S9+ (star2lte): refusing" ;;
esac
part() { "${A[@]}" shell "readlink -f /dev/block/by-name/$1" | tr -d '\r'; }
size() { "${A[@]}" shell "blockdev --getsize64 /dev/block/by-name/$1" | tr -d '\r'; }
pull() { # pull PARTITION OUT : copy a partition to the Mac and compare SHA-256
	local n; n=$(size "$1")
	"${A[@]}" exec-out "dd if=/dev/block/by-name/$1 bs=1048576 2>/dev/null" > "$2"
	[ "$(fsize "$2")" = "$n" ] || die "$1: got $(fsize "$2") bytes of $n"
	[ "$("${A[@]}" shell "sha256sum /dev/block/by-name/$1" | cut -c1-64)" = "$(shasum -a 256 "$2" | cut -c1-64)" ] || die "$1: the copy differs from the partition"
	echo "$1 ($n bytes) -> $2, SHA-256 checked"
}
case "$CMD" in
info)
	echo "device $model, serial $SERIAL, BOOT $(size BOOT) bytes at $(part BOOT), USERDATA $(size USERDATA) bytes at $(part USERDATA)"
	for n in BOOT USERDATA; do d=$(python3 "$GUARD" "$pin" resolve $n) && echo "s9guard: $n -> $d (checked)"; done
	python3 "$GUARD" "$pin" hashes | sed 's/^/s9guard: protected /' ;;
pull-template) pull RECOVERY "${1:?OUT.img}" ;;
backup-boot) pull BOOT "${1:?OUT.img}" ;;
boot)
	IMG=${1:?IMG}; [ -f "$IMG" ] || die "no $IMG"
	python3 "$HERE/image-board.py" --want "$board" "$IMG" || die "BOOT: refused (above); nothing was written"
	DEV=$(python3 "$GUARD" "$pin" resolve BOOT) || die "BOOT: refused (above); nothing was written"
	n=$(fsize "$IMG"); [ "$n" -le "$("${A[@]}" shell "blockdev --getsize64 $DEV" | tr -d '\r')" ] || die "$IMG ($n bytes) is larger than BOOT"
	sum=$(shasum -a 256 "$IMG" | cut -c1-64)
	before=$(python3 "$GUARD" "$pin" hashes) || die "cannot hash the protected partitions; nothing was written"
	"${A[@]}" push "$IMG" /tmp/boot.img >/dev/null
	[ "$("${A[@]}" shell sha256sum /tmp/boot.img | cut -c1-64)" = "$sum" ] || die "the pushed copy differs"
	"${A[@]}" shell "dd if=/tmp/boot.img of=$DEV bs=1048576 2>/dev/null; sync; rm -f /tmp/boot.img"
	after=$(python3 "$GUARD" "$pin" hashes) || die "cannot hash the protected partitions after writing BOOT: do not reboot, check them"
	[ "$after" = "$before" ] || die "A PROTECTED PARTITION CHANGED while BOOT was written: do not reboot; restore it from your TWRP backup"
	[ "$("${A[@]}" shell "head -c $n $DEV | sha256sum" | cut -c1-64)" = "$sum" ] || die "BOOT read back differs from $IMG"
	echo "BOOT ($DEV) written and read back: $sum; protected partitions unchanged"
	if [ "${2:-}" = reboot ]; then "${A[@]}" reboot; echo "rebooting"; else echo "not rebooted: $ADB -s $SERIAL reboot"; fi ;;
root)
	IMG=${1:?IMG}; [ -f "$IMG" ] || die "no $IMG"
	DEV=$(python3 "$GUARD" "$pin" resolve USERDATA) || die "USERDATA: refused (above); nothing was written"
	ud=$("${A[@]}" shell "blockdev --getsize64 $DEV" | tr -d '\r')
	n=$(fsize "$IMG"); [ "$n" -le "$ud" ] || die "$IMG ($n bytes) is larger than USERDATA ($ud)"
	if [ "${ERASE:-}" != yes ]; then
		printf 'This overwrites USERDATA of %s (%s): everything Android stored on the phone is lost. Type ERASE to go on: ' "$SERIAL" "$model"
		read -r answer; [ "$answer" = ERASE ] || die "not confirmed"
	fi
	state="$IMG.flash-$SERIAL.state"
	if [ "${KEEP_SIZE:-}" != 1 ] && [ ! -s "$state" ]; then
		python3 "$HERE/hfs-grow.py" --fit "$ud" "$IMG" || die "could not grow $IMG to fill USERDATA (KEEP_SIZE=1 writes it as it is)"
	fi
	python3 "$HERE/../fullroot/fastflash-root.py" "$pin" "$IMG" "$state"
	echo "USERDATA written (not rebooted)" ;;
*) die "unknown command $CMD (pull-template, backup-boot, boot, root, info)" ;;
esac
