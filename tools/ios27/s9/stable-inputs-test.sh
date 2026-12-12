#!/bin/bash
# SPDX-License-Identifier: MIT-0
# stable-inputs-test.sh : stable-inputs.sh against a pretend build Mac in a scratch directory (removed at the end): a complete
# layout passes check and gives the paths; each input taken away in turn fails check, naming it; an empty donor ADT fails;
# a SCION_* override and a DEVELOPER_DIR already set win; sourcing exports and leaves the caller's shell options alone.
# CI runs it (Linux); macOS too.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); S=${STABLE_INPUTS:-$H/stable-inputs.sh}
T=$(mktemp -d "${TMPDIR:-/tmp}/stabletest.XXXXXX"); trap 'rm -rf "$T"' EXIT
fail=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fail=1; }
mklayout() {
	rm -rf "$1"; mkdir -p "$1"/xcode-16.4/Xcode.app/Contents/Developer "$1"/kdk/KDK_26.5_25F71.kdk "$1"/firmware/starlte \
		"$1"/ios27-24A446 "$1"/template "$1"/inject "$1"/loader
	echo adt > "$1"/ios27-24A446/n104ap.adt; echo img > "$1"/template/recovery-template.img
	: > "$1"/inject/root-p1.inject; echo image > "$1"/loader/xnu_boot.Image
}
run() { env -u DEVELOPER_DIR -u KDKROOT -u FIRMWARE_DIR SCION_STABLE="$T/st" "$@"; }
mklayout "$T/st"
run bash "$S" check > "$T/out" 2>&1 && ok "a complete layout passes check" || bad "a complete layout passes check: $(cat "$T/out")"
run bash "$S" env > "$T/env"
grep -qx "export DEVELOPER_DIR=$T/st/xcode-16.4/Xcode.app/Contents/Developer" "$T/env" && grep -qx "export KDKROOT=$T/st/kdk/KDK_26.5_25F71.kdk" "$T/env" \
	&& ok "env gives DEVELOPER_DIR and KDKROOT under SCION_STABLE" || bad "env: $(cat "$T/env")"
[ "$(run bash "$S" boot-args)" = "--donor-adt $T/st/ios27-24A446/n104ap.adt --template $T/st/template/recovery-template.img --inject-record $T/st/inject/root-p1.inject --loader $T/st/loader/xnu_boot.Image" ] \
	&& ok "boot-args gives make-boot-image.sh's four arguments" || bad "boot-args: $(run bash "$S" boot-args)"
for p in xcode-16.4/Xcode.app kdk/KDK_26.5_25F71.kdk ios27-24A446/n104ap.adt template/recovery-template.img inject/root-p1.inject firmware/starlte loader/xnu_boot.Image; do
	mklayout "$T/st"; rm -rf "${T:?}/st/$p"
	if run bash "$S" check > "$T/out" 2>&1; then bad "check fails without $p"; else
		grep -q "missing: $T/st/$p" "$T/out" && ok "check fails without $p, naming it" || bad "check names $p: $(cat "$T/out")"; fi
done
mklayout "$T/st"; : > "$T/st/ios27-24A446/n104ap.adt"
run bash "$S" check > /dev/null 2>&1 && bad "an empty donor ADT fails check" || ok "an empty donor ADT fails check"
mklayout "$T/st"; mkdir -p "$T/other"; echo x > "$T/other/my.adt"; rm "$T/st/ios27-24A446/n104ap.adt"
run env SCION_DONOR_ADT="$T/other/my.adt" bash "$S" check > /dev/null 2>&1 && ok "SCION_DONOR_ADT overrides the donor's path" || bad "SCION_DONOR_ADT overrides"
[ "$(SCION_STABLE="$T/st" DEVELOPER_DIR=/mine bash -c '. "$1"; echo "$DEVELOPER_DIR"' _ "$S")" = /mine ] \
	&& ok "a DEVELOPER_DIR already set is kept" || bad "a DEVELOPER_DIR already set is kept"
r=$(run bash -c 'set +e; . "$1"; echo "$KDKROOT|$-"' _ "$S")
[[ ${r%|*} == "$T/st/kdk/KDK_26.5_25F71.kdk" && ${r##*|} != *e* ]] && ok "sourcing exports KDKROOT and leaves set -e off" || bad "sourcing: $r"
[ $fail = 0 ] && echo "stable-inputs-test: all passed" || { echo "stable-inputs-test: FAILURES"; exit 1; }
