#!/bin/bash
# gate channel/fitroot.sh ROOT.img [PHONES_DIR]: grow a channel root in place to fill the phones' USERDATA (stage.sh runs it
# on the candidate's root.img before hashing it, so the MANIFEST's root_chunks_sha256 is that of the image the phones get).
# The size is the smallest USERDATA_BYTES recorded in PHONES_DIR/*.conf (default gate/phones; the S9 flasher's `SERIAL info` (tools/ios27/s9) or the
# "USERDATA ... bytes" line lib/phonehashes.py prints at every install gives it). hfs-grow.py --fit makes the volume that
# size less 64 MiB, rounded down to whole 64 MiB chunks: USERDATA's end, where the kernel keeps its console log ("herolog"),
# is never part of the image. The new space is sparse (an APFS clone grown costs nothing on the Mac's disk).
# Idempotent: an image that is that size already is left as it is. KEEP_SIZE=1, or no phone with USERDATA_BYTES, leaves
# it as it is. A volume hfs-grow.py refuses (not cleanly unmounted, journal not empty, ...) stops here: nothing written.
set -u; IMG=$1; PD=${2:-$(cd "$(dirname "$0")/.." && pwd)/phones}
GROW=$(cd "$(dirname "$0")/../.." && pwd)/tools/ios27/s9/hfs-grow.py
[ "${KEEP_SIZE:-}" = 1 ] && { echo "FIT-KEPT: KEEP_SIZE=1, $IMG left at $(wc -c < "$IMG" | tr -d ' ') bytes"; exit 0; }
UD=$(grep -h '^USERDATA_BYTES=[0-9]' "$PD"/*.conf 2>/dev/null | cut -d= -f2 | cut -d' ' -f1 | sort -n | head -1)
[ -n "$UD" ] || { echo "FIT-KEPT: no USERDATA_BYTES in $PD/*.conf, $IMG left as it is"; exit 0; }
python3 "$GROW" --fit "$UD" "$IMG" || { echo "FIT-FAILED: $IMG could not be grown for USERDATA $UD (KEEP_SIZE=1 stages it as it is)"; exit 1; }
echo "FIT-OK $IMG $(wc -c < "$IMG" | tr -d ' ') bytes (smallest USERDATA $UD)"
