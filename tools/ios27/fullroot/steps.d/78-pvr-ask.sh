#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 78-pvr-ask.sh ROOT [undo] : the questions for the first day with the Pixel 10's GPU (pvr-metal/ask), asked once at each start, the
# answers line by line in the log (DEVICE=frankel only). For a root of its own to try the GPU with, not for one to live with.
#   ENABLE_PVR_ASK=1    on. OFF by default.   undo: the program and its job taken off
#   PVR_ASK_FILE=FILE   the program: pvr-ask made by TARGETS=ask SCION_ARCH=arm64e SCION_PAGE_SIZE=16384 tools/ios27/metal2/mk-pvr-metal.sh
#   PVR_ASK_OPTIONS=... more words for it, e.g. "-f 29" to go on behind the 28th, which took the phone with it
# The kernel's side: lga_gpu=13 (docs/pixel10-gpu.md). It writes to no disk. NOT run on a phone.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
[[ ${DEVICE:-starlte} == frankel ]] || { echo "78-pvr-ask: not for ${DEVICE:-starlte}"; exit 0; }
export ENABLE_PVR_ASK=${ENABLE_PVR_ASK:-0}
feature_setup 78-pvr-ask PVR_ASK
BIN=/usr/libexec/scion-pvr-ask
LABEL=org.scion.pvr-ask
JOBS=$FEATURE_SK/tools/ios27/apple-services/launchd-daemon.py

feature_inputs() {
	local f=${PVR_ASK_FILE:?78-pvr-ask: PVR_ASK_FILE=the program} is
	is=$("${PY:-python3}" -I "$FEATURE_SK/tools/ios27/fullroot/macho-pages.py" "$f") || feature_die "$f: no good"
	[[ $is == *" 16384" ]] || feature_die "$f is '$is': the phone's pages are 16384 bytes"
}

feature_apply() {
	local job
	job=$(mktemp)
	"${PY:-python3}" - "$FEATURE_SK/pvr-metal/ask/$LABEL.plist" "$job" "${PVR_ASK_OPTIONS:-}" <<'PY'
import plistlib, sys
job = plistlib.load(open(sys.argv[1], 'rb'))
job['ProgramArguments'] += sys.argv[3].split()
plistlib.dump(job, open(sys.argv[2], 'wb'))
PY
	feature_put "$PVR_ASK_FILE" "$R$BIN" 0755
	"${PY:-python3}" "$JOBS" "$R" "$job" | sed "s/^/$FEATURE: /"
	rm -f "$job"
	feature_say "$BIN is run once at each start; the boot arguments want lga_gpu=13"
}

feature_undo() {
	"${PY:-python3}" "$JOBS" "$R" "$LABEL" --undo | sed "s/^/$FEATURE: /"
	rm -f "$R$BIN"
	feature_say "undone"
}

feature_main "$@"
