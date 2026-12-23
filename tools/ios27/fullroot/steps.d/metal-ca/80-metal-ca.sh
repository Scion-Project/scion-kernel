#!/bin/bash
# 80-metal-ca.sh ROOT : CoreAnimation's Metal renderer in backboardd (real Liquid Glass) as the default compositor.
#   ENABLE_METAL_CA=1 (default):
#     - installs this build of StarbiteMetal.bundle (PanVK's kernel shim asks for asynchronous submits and answers timeline
#       queries truthfully; the frontend has the SWEET_MTL2_FLUSH cache-maintenance policy)
#     - /private/var/local/mtl2-env: SWEET_MTL2_DEXR=1, SWEET_MTL2_FLUSH=2, STARBITE_DRM_LEAKS=0 (other lines kept), and
#       STARBITE_PANVK_CPU_MINMAX=1, STARBITE_PANVK_CPU_DIRECT=1 (PanVK records an indexed draw as a direct draw, without the
#       helper compute job before it: vertex/tiler GPU time -55 %, home-screen swipes +15 %, a Settings list +37 % on phone 2,
#       docs/ios27/PERFORMANCE.md 9.1); METAL_CA_PANVK_DIRECT=0 leaves those two out (a PanVK built without
#       mesa26-panvk-cpu-minmax/-cpu-direct ignores them either way)
#     - mtl2-env: SWEET_M2V_CACHE_SPLIT=1, SWEET_MTL2_COMPILE_POLICY=1, SWEET_MTL2_CACHE_LINE_S=120 (the enable set's shader-cache
#       switches, #545; on since 18 Dec); METAL_CA_CACHE_SWITCHES=0 leaves them out
#     - /private/var/local/mtl2-clients = exactly $METAL_CA_CLIENTS (default "backboardd"): the list is the gate, a process
#       that is not on it gets no Metal device. Every Metal client wires >= 57 MiB of GPU memory when its device is made, so the
#       poster renderers are NOT on it by default; to give ONE of them Metal: METAL_CA_CLIENTS="backboardd CollectionsPoster".
#       Words are names or shell patterns, "-PATTERN" excludes (tools/ios27/metal2/mtl2_clients.h). The wallpaper path
#       (PosterBoard's previews, the poster snapshots): METAL_CA_CLIENTS="backboardd PosterBoard SBRendererService", and
#       "*Poster*" for every poster extension (each one that opens a device wires its own >= 57 MiB).
#     - the test jobs com.starbite.m2vtest / com.starbite.mtl27test out of /System/Library/xpc/launchd.plist (m2vtest started
#       a Vulkan client at every boot); the tools stay in /usr/local/bin for use by hand
#     - the pipeline cache directory /private/var/local/m2v-cache (0777) and /private/var/local/mtl2.log (0666)
#   ENABLE_METAL_CA=0: rollback to the OpenGL ES compositor: backboardd out of mtl2-clients (the bundle stays; without
#     backboardd listed and without sbgl=0 nothing in backboardd uses it).
# The renderer is chosen on the kernel command line: sbgl=0 (Metal) or no sbgl argument (OpenGL ES, sbca). BOTH must agree:
#   Metal-CA = this step with ENABLE_METAL_CA=1 + "sbgl=0 sbmtl=1" on the line; GL = ENABLE_METAL_CA=0 + no sbgl=0.
# Idempotent; works on a root mounted with owners (as root: files become root:wheel) or without (-owners off: in-place writes).
# ios27-fable-hard, 9 Nov 2026. Files: ./files/StarbiteMetal.bundle (MANIFEST.sha256). See README.md.
set -euo pipefail
R=$1; H=$(cd "$(dirname "$0")" && pwd); F=${METAL_CA_FILES:-$H/files}   # the bundle you built (never in git): tools/ios27/s9/prepare-root-inputs.sh
ON=${ENABLE_METAL_CA:-1}
CLIENTS=${METAL_CA_CLIENTS:-backboardd}
L=$R/private/var/local; B=$R/System/Library/Extensions/StarbiteMetal.bundle
if [[ $ON == 1 ]]; then
    [[ -f $F/MANIFEST.sha256 ]] || { echo "80-metal-ca: no StarbiteMetal.bundle in $F: build it (docs/ios27/METAL.md, docs/ios27/INSTALL-S9.md) or run with ENABLE_METAL_CA=0 (OpenGL ES compositor)" >&2; exit 1; }
    (cd "$F" && shasum -a 256 -c MANIFEST.sha256 >/dev/null) || { echo "80-metal-ca: $F/MANIFEST.sha256 mismatch" >&2; exit 1; }
fi
put() {  # put SRC DST MODE : in place when DST exists (owner, flags and xattrs stay), else a new root:wheel file
    if [[ -f $2 ]]; then cmp -s "$1" "$2" || cat "$1" > "$2"; else mkdir -p "$(dirname "$2")"; cat "$1" > "$2"; chown 0:0 "$2" 2>/dev/null || true; fi
    chmod "$3" "$2"
}
same() { [[ -f $2 ]] && [[ "$(cat "$2")" == "$1" ]] || printf '%s\n' "$1" > "$2"; }   # same TEXT FILE : write only on a change
mkdir -p "$L"
touch "$L/mtl2-clients" "$L/mtl2-env"
if [[ $ON == 1 ]]; then
    put "$F/StarbiteMetal.bundle/StarbiteMetal" "$B/StarbiteMetal" 755
    # the drivers: PanVK and mali-metal (mk-bundle27.sh builds it in by default; steps.d/82-mtl2-native.sh turns it on for
    # backboardd) of the Galaxy S9's bundle, pvr-metal of the Pixel 10's. Installed with the bundle they were built with, or
    # removed: never an older build's beside a newer plug-in
    for d in libvulkan_panfrost libmali_metal libpvr_metal; do
        if [[ -f $F/StarbiteMetal.bundle/$d.dylib ]]; then put "$F/StarbiteMetal.bundle/$d.dylib" "$B/$d.dylib" 755
        else rm -f "$B/$d.dylib"; fi
    done
    put "$F/StarbiteMetal.bundle/Info.plist" "$B/Info.plist" 644
    put "$F/StarbiteMetal.bundle/_CodeSignature/CodeResources" "$B/_CodeSignature/CodeResources" 644
    chown -R 0:0 "$B" 2>/dev/null || true
    # mtl2-env: these lines, once each, whatever else is there
    T=$(mktemp); grep -v '^SWEET_MTL2_DEXR=\|^SWEET_MTL2_FLUSH=\|^STARBITE_DRM_LEAKS=\|^STARBITE_PANVK_CPU_MINMAX=\|^STARBITE_PANVK_CPU_DIRECT=\|^SWEET_MTL2_KERNEL_LIBS=\|^SWEET_M2V_CACHE_SPLIT=\|^SWEET_MTL2_COMPILE_POLICY=\|^SWEET_MTL2_CACHE_LINE_S=' \
        "$L/mtl2-env" > "$T" || true
    printf 'SWEET_MTL2_DEXR=1\nSWEET_MTL2_FLUSH=%s\nSTARBITE_DRM_LEAKS=0\n' "${METAL_CA_FLUSH:-2}" >> "$T"
    # Core Image's kernels on our device (KernelLibraries.h) in every Metal client on metal2vulkan: without it a process that
    # uses Core Image traps in +[CIKernel kernelsWithString:] (SBRendererService once a boot: the wallpaper's colour job)
    printf 'SWEET_MTL2_KERNEL_LIBS=%s\n' "${METAL_CA_KERNEL_LIBS:-*}" >> "$T"
    [[ ${METAL_CA_PANVK_DIRECT:-1} == 1 ]] && printf 'STARBITE_PANVK_CPU_MINMAX=1\nSTARBITE_PANVK_CPU_DIRECT=1\n' >> "$T"
    # the shader-cache switches of the enable set (#545; on since 18 Dec): METAL_CA_CACHE_SWITCHES=0 leaves them out
    [[ ${METAL_CA_CACHE_SWITCHES:-1} == 1 ]] && printf 'SWEET_M2V_CACHE_SPLIT=1\nSWEET_MTL2_COMPILE_POLICY=1\nSWEET_MTL2_CACHE_LINE_S=120\n' >> "$T"
    cmp -s "$T" "$L/mtl2-env" || cat "$T" > "$L/mtl2-env"; rm -f "$T"
    case " $CLIENTS " in *" backboardd "*) ;; *) CLIENTS="backboardd $CLIENTS";; esac
    same "$CLIENTS" "$L/mtl2-clients"
    install -d -m 0777 "$L/m2v-cache" 2>/dev/null || mkdir -p "$L/m2v-cache"; chmod 0777 "$L/m2v-cache"
    [[ -f $L/mtl2.log ]] || : > "$L/mtl2.log"; chmod 0666 "$L/mtl2.log"
    rm -f "$L/mtl2-telemetry"                      # (the 10 s telemetry is a debugging aid: touch it to get it back)
    # the two test jobs out of launchd's cache (and their plists, if any)
    rm -f "$R/System/Library/LaunchDaemons/com.starbite.m2vtest.plist" "$R/System/Library/LaunchDaemons/com.starbite.mtl27test.plist"
    JOBS=$(/usr/bin/python3 - "$R/System/Library/xpc/launchd.plist" <<'PY'
import plistlib, sys, os
lp = sys.argv[1]; gone = 0
if os.path.exists(lp):
    raw = open(lp, 'rb').read(); d = plistlib.loads(raw)
    for n in ('com.starbite.m2vtest', 'com.starbite.mtl27test'):
        gone += d.get('LaunchDaemons', {}).pop('/System/Library/LaunchDaemons/%s.plist' % n, None) is not None
    if gone:
        new = plistlib.dumps(d, fmt=plistlib.FMT_BINARY if raw[:6] == b'bplist' else plistlib.FMT_XML)
        with open(lp, 'r+b') as f:        # in place: the file keeps its owner, mode and flags
            f.seek(0); f.write(new); f.truncate()
print(gone)
PY
)
    echo "80-metal-ca: ON  clients: $(cat "$L/mtl2-clients") | env: $(tr '\n' ' ' < "$L/mtl2-env")| bundle $(shasum -a 256 "$B/StarbiteMetal" | cut -c1-12) | test jobs removed now: $JOBS"
else
    N=$(tr -s ' \n' '\n' < "$L/mtl2-clients" | grep -vx backboardd | grep -v '^$' | tr '\n' ' ' | sed 's/ $//' || true)
    same "$N" "$L/mtl2-clients"
    echo "80-metal-ca: OFF (OpenGL ES compositor)  clients: $(cat "$L/mtl2-clients")"
fi
chown 0:0 "$L/mtl2-clients" "$L/mtl2-env" 2>/dev/null || true; chmod 644 "$L/mtl2-clients" "$L/mtl2-env"
