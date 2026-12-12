#!/bin/bash
# SPDX-License-Identifier: MIT-0
# stable-inputs.sh : where the build Mac keeps the S9 build's inputs that are not in this repository (Apple's Xcode and Kernel
# Debug Kit, the donor device tree, the TWRP template, the root's inject record, the vendor firmware, the loader), in one
# directory that is not an agent's scratch space. Nothing in it goes into git.
#   . tools/ios27/s9/stable-inputs.sh   (sourced) exports DEVELOPER_DIR, KDKROOT and FIRMWARE_DIR (each only when not set
#                                       already) and the SCION_* paths below
#   stable-inputs.sh check              each input is there (exit 1, naming every one that is missing)
#   stable-inputs.sh env                the exports, one per line
#   stable-inputs.sh boot-args          make-boot-image.sh's --donor-adt --template --inject-record --loader arguments
# The directory is SCION_STABLE (default ~/s9/stable, with a README saying "DO NOT DELETE: build inputs"), laid out as
#   xcode-16.4/Xcode.app              Xcode 16.4 (Xcode_16.4.xip, xip --expand)               SCION_DEVELOPER_DIR (its Contents/Developer)
#   kdk/KDK_26.5_25F71.kdk            Kernel Debug Kit 26.5 25F71 (pkgutil --expand-full)       SCION_KDKROOT
#   ios27-24A446/n104ap.adt           the donor ADT (fetch-apple-inputs.sh, or ipsw img4 im4p)  SCION_DONOR_ADT
#   template/recovery-template.img    the TWRP image (make-boot-image.sh --template)            SCION_TEMPLATE
#   inject/root-p1.inject             the root build's record (fullroot/inject-record.sh)       SCION_INJECT_RECORD
#   firmware/starlte                  fullroot/firmware.sh prepare's directory                  SCION_FIRMWARE_DIR
#   loader/xnu_boot.Image             tools/ios27/s9/build-loader.sh's Image                    SCION_LOADER
# Each SCION_* variable overrides its one path.
SCION_STABLE=${SCION_STABLE:-$HOME/s9/stable}
SCION_DEVELOPER_DIR=${SCION_DEVELOPER_DIR:-$SCION_STABLE/xcode-16.4/Xcode.app/Contents/Developer}
SCION_KDKROOT=${SCION_KDKROOT:-$SCION_STABLE/kdk/KDK_26.5_25F71.kdk}
SCION_DONOR_ADT=${SCION_DONOR_ADT:-$SCION_STABLE/ios27-24A446/n104ap.adt}
SCION_TEMPLATE=${SCION_TEMPLATE:-$SCION_STABLE/template/recovery-template.img}
SCION_INJECT_RECORD=${SCION_INJECT_RECORD:-$SCION_STABLE/inject/root-p1.inject}
SCION_FIRMWARE_DIR=${SCION_FIRMWARE_DIR:-$SCION_STABLE/firmware/starlte}
SCION_LOADER=${SCION_LOADER:-$SCION_STABLE/loader/xnu_boot.Image}
export SCION_STABLE SCION_DEVELOPER_DIR SCION_KDKROOT SCION_DONOR_ADT SCION_TEMPLATE SCION_INJECT_RECORD SCION_FIRMWARE_DIR SCION_LOADER
export DEVELOPER_DIR=${DEVELOPER_DIR:-$SCION_DEVELOPER_DIR} KDKROOT=${KDKROOT:-$SCION_KDKROOT} FIRMWARE_DIR=${FIRMWARE_DIR:-$SCION_FIRMWARE_DIR}

stable_inputs_check() {
	local bad=0 what path test
	while read -r what test path; do
		[ "$test" "$path" ] || { echo "stable-inputs: $what missing: $path" >&2; bad=1; }
	done <<L
Xcode -d $SCION_DEVELOPER_DIR
KDK -d $SCION_KDKROOT
donor-ADT -s $SCION_DONOR_ADT
template -s $SCION_TEMPLATE
inject-record -f $SCION_INJECT_RECORD
firmware -d $SCION_FIRMWARE_DIR
loader -s $SCION_LOADER
L
	[ $bad = 0 ] && echo "stable-inputs: all seven inputs in place under $SCION_STABLE"
	return $bad
}

# sourced: the exports are all it does
(return 0 2>/dev/null) && return 0
set -euo pipefail
case ${1:-} in
check) stable_inputs_check ;;
env) for v in DEVELOPER_DIR KDKROOT FIRMWARE_DIR SCION_STABLE SCION_DONOR_ADT SCION_TEMPLATE SCION_INJECT_RECORD SCION_LOADER; do
	printf 'export %s=%q\n' "$v" "${!v}"; done ;;
boot-args) printf -- '--donor-adt %q --template %q --inject-record %q --loader %q\n' \
	"$SCION_DONOR_ADT" "$SCION_TEMPLATE" "$SCION_INJECT_RECORD" "$SCION_LOADER" ;;
*) sed -n '3,22p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2 ;;
esac
