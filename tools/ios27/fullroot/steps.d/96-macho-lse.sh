#!/bin/bash
# 96-macho-lse.sh ROOT [undo] : the LSE atomics of every Mach-O outside the dyld caches (daemons, plug-ins, XPC services,
# apps, the cryptex's dylibs) rewritten for the S9's Mongoose M3 cores, which lack them (tools/ios27/lse/macho-lse.py: the
# thunks and shared bodies of the cache's LSE pass, placed in the zero padding of each file's own __TEXT; no segment, load
# command or signature is added; the pages change in place as with 10-macho-a64e.sh). After the steps that put files on the
# root (30 overlay, 92 audio-bt, 94 camera), so that it sees what boots; the overlay's own files (its MANIFEST.sha256, which
# check-root.sh compares) are left alone.
#   MACHO_LSE_HOT   "RELPATH VMADDR" list of the sites the phone traps on most (tools/ios27/lse/hot-sites.py from its console
#                   logs): rewritten first where a file's padding cannot take all of its sites. Default
#                   $IOS27_PRIVATE/macho-lse-hot.txt when it exists (it names offsets in vendor binaries: not in the repository).
#   ENABLE_MACHO_LSE=1 on; OFF by default until a phone has booted it (build-full-root.sh runs every step).   undo: every logged site gets its original word back (the thunks stay as unused bytes).
# The log is ROOT/private/var/local/macho-lse.log (check-root.sh verifies against it). Idempotent: a second run finds no site
# left that fits. docs/ios27/EIGHT-CORES.md, "Outside the cache". NOT run on a phone yet.
set -euo pipefail
R=${1:?usage: 96-macho-lse.sh ROOT [undo]}; H=$(cd "$(dirname "$0")" && pwd); PY=${PY:-python3}
T=${MACHO_LSE:-$H/../../lse/macho-lse.py}
LOG=$R/private/var/local/macho-lse.log
if [[ ${2:-} == undo ]]; then
    [[ -f $LOG ]] || { echo "96-macho-lse: no $LOG, nothing to undo"; exit 0; }
    "$PY" -I "$T" restore "$R" --log "$LOG"
    mv -f "$LOG" "$LOG.undone"
    exit 0
fi
[[ ${ENABLE_MACHO_LSE:-0} == 1 ]] || { echo "96-macho-lse: off (ENABLE_MACHO_LSE=1 turns it on; not yet booted on a phone)"; exit 0; }
mkdir -p "$(dirname "$LOG")"
ARGS=()
O=${OVERLAY:-${IOS27_PRIVATE:-$H/../private}/overlay}
[[ -f $O/MANIFEST.sha256 ]] && ARGS+=(--exclude "$O/MANIFEST.sha256")
HOT=${MACHO_LSE_HOT:-${IOS27_PRIVATE:-$H/../private}/macho-lse-hot.txt}
[[ -f $HOT ]] && ARGS+=(--hot "$HOT")
nice -n 10 "$PY" -I "$T" root "$R" --log "$LOG" ${ARGS[@]+"${ARGS[@]}"} | tail -1
"$PY" -I "$T" verify "$R" --log "$LOG"
