#!/bin/bash
# 83-metal-everywhere.sh ROOT : a Metal device for every process, on mali-metal first (docs/ios27/METAL-MEMORY.md), ON by default
#   (13 Dec 2026: every process starts on the native driver; metal2vulkan is only the fallback after a refusal or a crash).
#   METAL_EVERYWHERE=0: nothing changes: mtl2-clients and mtl2-native stay as steps 80 and 82 wrote them (backboardd
#     alone by default) and /private/var/local/mtl2-bridge is removed (absent: any listed process may have metal2vulkan's device).
#   METAL_EVERYWHERE=1 (default): needs the native driver on (step 82 wrote mtl2-native); without it this says so loudly and changes
#     nothing, because metal2vulkan's device wires 57 MiB a process. With it:
#     - /private/var/local/mtl2-clients = "* -NAME ..."  every process gets a device, but the names or patterns of $METAL_DENY
#       (default: none; the list of processes found bad on a phone, e.g. METAL_DENY="Camera *Poster*")
#     - /private/var/local/mtl2-native  = "* -NAME ..."  every one of them on mali-metal, but $METAL_NATIVE_DENY (default: none)
#     - /private/var/local/mtl2-bridge  = "${METAL_BRIDGE:-*} $METAL_BRIDGE_CLIENTS": the processes that may fall back to
#       metal2vulkan (after a refusal or a crash on mali-metal, or when named in METAL_NATIVE_DENY): every one by default, so
#       a fallback still draws; METAL_BRIDGE=backboardd leaves any other process that falls back with no Metal device.
#       A fallback is a mali-metal bug: the marker's line in the console names it (docs/ios27/METAL-MEMORY.md).
#     - /private/var/local/mtl2-native-stay = "${METAL_NATIVE_STAY-cameracaptured}" (empty: the file removed): processes that stay
#       on mali-metal whatever happens, never marked (gen-native-dispatch.py): cameracaptured, whose graph mali-metal refuses
#       in part at launch while the Camera is closed; marked for that, its next launch on metal2vulkan compiled for 90 s a
#       shader and passed its 256 MB limit, killed and started again 8-9 times an hour, both sensors powered up each time
#       (phone 2, N8, 14 Dec 2026).
#     - /private/var/local/mtl2-native-recover = "${METAL_NATIVE_RECOVER-backboardd}" (empty: the file removed): processes
#       whose failed command buffers (a GPU fault, a hang the kernel ended) are dropped in place, never marked, never an
#       exit, while frames complete between them; 30 in a row (MTL2_NATIVE_RECOVER_RUN) restart the process unmarked, on
#       mali-metal (gen-native-dispatch.py). backboardd: one fault at 14:50Z on 14 Dec (phone 2: AFBC headers of a recycled
#       buffer, fixed by MM_AFBC_ZERO) ended it, marked, and sent the compositor to metal2vulkan for good.
#     - /private/var/local/mtl2-native-proven = "backboardd 600 15" and "* $METAL_PROVEN" (default "1 2") added after
#       the lines step 82 wrote, unless a "* " line is there (the first line that matches wins): an app is proven once
#       one command buffer completed 2 s after its device opened, so closing it from the switcher (a kill) does not send
#       its next launch to the bridge; a crash before that still does. 15 s was too long: Notes, Settings and PosterBoard
#       opened and closed within it were marked "did not end cleanly" (phone 2, 13 Dec). backboardd keeps 600 and 15.
#     - /private/var/local/mtl2-env (once each, other lines kept; a driver from before a switch ignores its line):
#       MM_LAZY_HEAP=1 and MM_IDLE_HEAP=1: a process that opens a device and never draws wires nothing, and one that is idle
#       or in the background gives its 16 MiB tiler heap back;
#       MM_MSAA=1, MM_DEPTH=1 and MM_VISIBLE=1: multisampled targets, depth and stencil attachments (Depth32Float_Stencil8
#       included), visible functions and kernels that write textures, all on mali-metal (14 Dec 2026, the owner's rule that
#       merged features are on by default: without them the pipelines that ask for them are refused and those processes go
#       to metal2vulkan; phone 2's combined images N6 to N8 ran with all three; SWEET_MTL2_KERNEL_LIBS, which MM_VISIBLE
#       serves on mali-metal, is 80-metal-ca.sh's). A line set to 0 on the phone turns one off at the next device open.
#       Then every line of ../mtl2-env.required (HOT_MTL2_CONSOLE=1, STARBITE_DRM_FENCES=1, MM_AFBC=0, ...), a line of the same
#       key replaced: the switches the stable roots run with, which check-root.sh and gate/channel/mkroot.sh require.
#   The memory budget is the kernel's: boot-args sbm_cap_mb= / sbm_client_cap_mb= (or sweetspeed&134217728: 35 % of memory
#   for all clients, half of that for one). On a phone, edit the three files and respring; they are read at each device open.
# Runs after 80 and 82 (they write the first two files "exactly" at every build; this rewrites them when it is on). Idempotent.
set -euo pipefail
R=$1
L=$R/private/var/local
ON=${METAL_EVERYWHERE:-1}
same() { [[ -f $2 ]] && [[ "$(cat "$2")" == "$1" ]] || printf '%s\n' "$1" > "$2"; }   # same TEXT FILE : write only on a change
minus() { local o="" w; for w in $1; do o="$o -${w#-}"; done; printf '%s' "$o"; }     # minus "A B" : " -A -B"
if [[ $ON != 1 ]]; then
    rm -f "$L/mtl2-bridge" "$L/mtl2-native-stay" "$L/mtl2-native-recover"
    echo "83-metal-everywhere: OFF (METAL_EVERYWHERE=$ON): the lists stay as steps 80 and 82 wrote them, no mtl2-bridge"
    exit 0
fi
if [[ ! -s $L/mtl2-native || ! -f $L/mtl2-clients ]]; then
    rm -f "$L/mtl2-bridge"
    echo "83-metal-everywhere: ################################################################" >&2
    echo "83-metal-everywhere: WARNING: METAL_EVERYWHERE=1 but the native driver is off on this root (no mtl2-native:" >&2
    echo "83-metal-everywhere: MTL2_NATIVE=0, no libmali_metal.dylib, or the OpenGL ES compositor). NOTHING CHANGED:" >&2
    echo "83-metal-everywhere: metal2vulkan's device wires 57 MiB a process, so it is not given to every process." >&2
    echo "83-metal-everywhere: ################################################################" >&2
    exit 0
fi
same "*$(minus "${METAL_DENY:-}")" "$L/mtl2-clients"
same "*$(minus "${METAL_NATIVE_DENY:-}")" "$L/mtl2-native"
BR="${METAL_BRIDGE:-*}"; [[ -z ${METAL_BRIDGE_CLIENTS:-} ]] || BR="$BR $METAL_BRIDGE_CLIENTS"
same "$BR" "$L/mtl2-bridge"
STAY="${METAL_NATIVE_STAY-cameracaptured}"
if [[ -n $STAY ]]; then same "$STAY" "$L/mtl2-native-stay"; else rm -f "$L/mtl2-native-stay"; fi
RECOVER="${METAL_NATIVE_RECOVER-backboardd}"
if [[ -n $RECOVER ]]; then same "$RECOVER" "$L/mtl2-native-recover"; else rm -f "$L/mtl2-native-recover"; fi
touch "$L/mtl2-native-proven"; grep -q '^\* ' "$L/mtl2-native-proven" || printf 'backboardd 600 15\n* %s\n' "${METAL_PROVEN:-1 2}" >> "$L/mtl2-native-proven"
touch "$L/mtl2-env"
Q=$(cd "$(dirname "$0")/.." && pwd)/mtl2-env.required; RQ=$(grep -v '^#\|^$' "$Q")   # the switches every root carries
T=$(mktemp); grep -v '^MM_LAZY_HEAP=\|^MM_IDLE_HEAP=\|^MM_MSAA=\|^MM_DEPTH=\|^MM_VISIBLE=' "$L/mtl2-env" > "$T" || true
for k in $(printf '%s\n' "$RQ" | cut -d= -f1); do grep -v "^$k=" "$T" > "$T.k" || true; mv "$T.k" "$T"; done
printf 'MM_LAZY_HEAP=1\nMM_IDLE_HEAP=1\nMM_MSAA=1\nMM_DEPTH=1\nMM_VISIBLE=1\n%s\n' "$RQ" >> "$T"
cmp -s "$T" "$L/mtl2-env" || cat "$T" > "$L/mtl2-env"; rm -f "$T"
chown 0:0 "$L/mtl2-clients" "$L/mtl2-native" "$L/mtl2-bridge" "$L/mtl2-env" "$L/mtl2-native-proven" 2>/dev/null || true
[[ ! -f $L/mtl2-native-stay ]] || chown 0:0 "$L/mtl2-native-stay" 2>/dev/null || true
[[ ! -f $L/mtl2-native-recover ]] || { chown 0:0 "$L/mtl2-native-recover" 2>/dev/null || true; chmod 0644 "$L/mtl2-native-recover"; }
chmod 0644 "$L/mtl2-clients" "$L/mtl2-native" "$L/mtl2-bridge" "$L/mtl2-env" "$L/mtl2-native-proven"
echo "83-metal-everywhere: ON  mtl2-clients: $(cat "$L/mtl2-clients") | mtl2-native: $(cat "$L/mtl2-native") | mtl2-bridge: $(cat "$L/mtl2-bridge") | env: $(tr '\n' ' ' < "$L/mtl2-env")"
