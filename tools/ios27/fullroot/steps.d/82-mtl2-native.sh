#!/bin/bash
# 82-mtl2-native.sh ROOT : the native Metal driver (mali-metal, docs/ios27/NATIVE-METAL.md) for backboardd, ON by default
#   (owner's decision, 10 Dec 2026: "enable it by default and fix issues"; the open issues are listed in NATIVE-METAL.md §0).
#   MTL2_NATIVE=1 (default):
#     - /private/var/local/mtl2-native = $MTL2_NATIVE_PROCESSES (default "backboardd", the only process run natively on a phone).
#       Same syntax as mtl2-clients: names, "*", "-name". To name more: MTL2_NATIVE_PROCESSES="backboardd SpringBoard" at build
#       time, or edit the file on the phone (read once per process, at its Metal device open).
#     - /private/var/local/mtl2-native-refused/ (0777, owner 501:501): the launch guard's markers. backboardd runs as uid 501 and
#       writes its marker there before mali-metal is loaded; a refusal or a GPU-failed command buffer leaves it, and so does a
#       crash, a kill, a hang the watchdog ends or a reboot before the launch is proven (600 command buffers and 15 s: then the
#       marker goes, so an ordinary reboot keeps backboardd native); the next launch of a marked process is metal2vulkan's.
#       Markers already on the root (an older driver's) are removed: a new build starts native.
#     - the native shader cache: $WARM_MALI_METAL (default tools/ios27/fullroot/warm-mali-metal when it exists; git-ignored, never
#       in git: it is compiled from Apple's shader library) holds *.bin entries as mm-pipelines writes them and a MANIFEST
#       ("quartzcore <sha256 of the default.metallib it was made from>", "entries <n>", optional "mali_metal <sha256 of the
#       libmali_metal.dylib>"). It is installed in /private/var/local/m2v-cache/u501/mali-metal/ (501:501, dir 0755, files 0644)
#       ONLY when its quartzcore hash is the root's System/Library/Frameworks/QuartzCore.framework/default.metallib: otherwise
#       this says so loudly and installs no cache (the driver compiles on first use: a slow, hot first launch, never a wrong
#       draw). How to make one: docs/ios27/NATIVE-METAL.md §0, "The native shader cache".
#     Needs the Metal compositor (80-metal-ca.sh, ENABLE_METAL_CA=1) and libmali_metal.dylib in the root's StarbiteMetal.bundle
#     (mk-bundle27.sh builds it in by default; NATIVE_METAL=0 there leaves it out): without either, this writes no mtl2-native
#     and says why (every process stays on metal2vulkan).
#   WEBKIT_GPU_NATIVE=1 (default 0, a test switch until phone 2's W1 test passes; docs/ios27/NATIVE-METAL.md, "WebKit's GPU process"):
#     also com.apple.WebKit.GPU, in mtl2-native AND in mtl2-clients (it needs a device to be native at all). On metal2vulkan that
#     process spends 4.7-6.5 s opening the device and then compiles a 24 522-instruction compute shader for ~25 s on the thread that
#     asked, so WebKit declares it Unresponsive after 15 s and kills it, for ever (12 Dec, con-tt-combo1-1212-1520.log). Its markers
#     go in mtl2-native-refused/ like backboardd's: a refusal sends its next launch back to metal2vulkan. It also gets a launch
#     proof of its own, a "com.apple.WebKit.GPU $WEBKIT_GPU_PROVEN" line (default "1 15": one command buffer completed 15 s
#     after the device opened) first in /private/var/local/mtl2-native-proven (other lines kept): it draws a few command
#     buffers a minute and is killed when Safari closes, so 600 would never prove it and every Safari launch after the first
#     would be metal2vulkan's. backboardd, which no line names, keeps 600 and 15. Off again, that line is removed (and the
#     file, when nothing else is in it).
#   MTL2_NATIVE=0: no /private/var/local/mtl2-native (every process on metal2vulkan; the dylib and the cache stay, unused).
#     On a phone: rm /private/var/local/mtl2-native (read at each process's device open: respring or reboot).
# Idempotent; as root on a root mounted with owners.
set -euo pipefail
R=$1
H=$(cd "$(dirname "$0")" && pwd)
L=$R/private/var/local
B=$R/System/Library/Extensions/StarbiteMetal.bundle
ON=${MTL2_NATIVE:-1}
PROCS=${MTL2_NATIVE_PROCESSES:-backboardd}
WEBKIT=${WEBKIT_GPU_NATIVE:-0}
WK=com.apple.WebKit.GPU
listed() { case " $(tr -s ' \n' '  ' < "$2" 2>/dev/null) " in *" $1 "*|*" * "*) return 0;; *) return 1;; esac; }   # NAME FILE
mkdir -p "$L"
. "$H/../../../lib/sh/sha256.sh"     # sha
loud() { echo "82-mtl2-native: ################################################################" >&2
         for l in "$@"; do echo "82-mtl2-native: $l" >&2; done
         echo "82-mtl2-native: ################################################################" >&2; }
if [[ $ON != 1 ]]; then
    rm -f "$L/mtl2-native"
    echo "82-mtl2-native: OFF (MTL2_NATIVE=$ON): no mtl2-native, every process on metal2vulkan"
    [[ $WEBKIT != 1 ]] || loud "WARNING: WEBKIT_GPU_NATIVE=1 with MTL2_NATIVE=$ON: nothing done for $WK (it needs the native driver)"
    exit 0
fi
if [[ ${ENABLE_METAL_CA:-1} != 1 ]]; then
    rm -f "$L/mtl2-native"
    echo "82-mtl2-native: OFF: ENABLE_METAL_CA=${ENABLE_METAL_CA} (OpenGL ES compositor): backboardd has no Metal device to make native"
    exit 0
fi
if [[ ! -f $B/libmali_metal.dylib ]]; then
    rm -f "$L/mtl2-native"
    loud "WARNING: MTL2_NATIVE=1 but the root's StarbiteMetal.bundle has no libmali_metal.dylib" \
         "(built with NATIVE_METAL=0, or an older bundle): NO native Metal on this root, every process on metal2vulkan." \
         "Rebuild the bundle with tools/ios27/metal/mk-bundle27.sh (native is in by default), or MTL2_NATIVE=0 to silence this."
    exit 0
fi
# WebKit's GPU process (WEBKIT_GPU_NATIVE=1): native, and a device at all
if [[ $WEBKIT == 1 ]]; then
    case " $PROCS " in *" $WK "*) ;; *) PROCS="$PROCS $WK";; esac
    if [[ ! -f $L/mtl2-clients ]]; then
        loud "WARNING: WEBKIT_GPU_NATIVE=1 but there is no mtl2-clients (80-metal-ca.sh did not run): $WK gets no device"
    elif grep -qw -- "-$WK" "$L/mtl2-clients"; then
        loud "WARNING: WEBKIT_GPU_NATIVE=1 but mtl2-clients denies -$WK: left as it is, so $WK gets no device"
    elif ! listed "$WK" "$L/mtl2-clients"; then
        printf '%s %s\n' "$(tr -s ' \n' '  ' < "$L/mtl2-clients" | sed 's/ *$//')" "$WK" > "$L/mtl2-clients"
    fi
fi
# the switch
[[ -f $L/mtl2-native && "$(cat "$L/mtl2-native")" == "$PROCS" ]] || printf '%s\n' "$PROCS" > "$L/mtl2-native"
chown 0:0 "$L/mtl2-native" 2>/dev/null || true; chmod 0644 "$L/mtl2-native"
# WebKit's GPU process: its own launch proof (mtl2-native-proven, NATIVE-METAL.md §0), first so that it wins over any pattern
P=$L/mtl2-native-proven
others=$(grep -v "^$WK[[:space:]]" "$P" 2>/dev/null || true)
if [[ $WEBKIT == 1 ]]; then want=$(printf '%s %s\n%s\n' "$WK" "${WEBKIT_GPU_PROVEN:-1 15}" "$others" | sed '/^$/d')
else want=$others; fi
if [[ -z $want ]]; then rm -f "$P"
elif [[ ! -f $P || "$(cat "$P")" != "$want" ]]; then printf '%s\n' "$want" > "$P"; fi
[[ ! -f $P ]] || { chown 0:0 "$P" 2>/dev/null || true; chmod 0644 "$P"; }
# the launch guard's marker directory: written by the native processes themselves (uid 501)
G=$L/mtl2-native-refused
[[ -d $G ]] || { rm -f "$G"; mkdir -p "$G"; }
old=$(find "$G" -mindepth 1 -maxdepth 1 | wc -l | tr -d ' ')
[[ $old == 0 ]] || { find "$G" -mindepth 1 -maxdepth 1 -exec rm -rf {} +; echo "82-mtl2-native: removed $old marker(s) an earlier driver left"; }
chown 501:501 "$G" 2>/dev/null || echo "82-mtl2-native: chown 501:501 $G failed (not root?): the directory stays with the building user (mode 0777 still lets backboardd write)"
chmod 0777 "$G"
# the native shader cache
C=$L/m2v-cache
WARM=${WARM_MALI_METAL:-$H/../warm-mali-metal}
cache="none"
if [[ $WARM == none || ! -d $WARM ]]; then
    cache="no warm cache (WARM_MALI_METAL unset and $H/../warm-mali-metal absent): backboardd's first native launch compiles its pipelines"
else
    QC=$R/System/Library/Frameworks/QuartzCore.framework/default.metallib
    want=$(awk '$1 == "quartzcore" {print $2}' "$WARM/MANIFEST" 2>/dev/null || true)
    if [[ -f $QC ]]; then have=$(sha "$QC" | cut -d' ' -f1); else have="absent"; fi
    if [[ -z $want || $want != "$have" ]]; then
        loud "WARNING: THE NATIVE SHADER CACHE IN $WARM WAS NOT MADE FROM THIS ROOT'S QuartzCore default.metallib" \
             "(MANIFEST quartzcore ${want:-missing}, root ${have}): NO CACHE INSTALLED." \
             "backboardd's first native launch will compile its pipelines (slow and hot, then cached on the phone)." \
             "Make the cache again from this root's library (docs/ios27/NATIVE-METAL.md §0), or WARM_MALI_METAL=none."
        [[ ${WARM_MALI_METAL_STRICT:-0} == 1 ]] && { echo "82-mtl2-native: WARM_MALI_METAL_STRICT=1: stopping" >&2; exit 1; }
        cache="none (library mismatch)"
    else
        wantlib=$(awk '$1 == "mali_metal" {print $2}' "$WARM/MANIFEST")
        if [[ -n $wantlib ]]; then
            havelib=$(sha "$B/libmali_metal.dylib" | cut -d' ' -f1)
            [[ $wantlib == "$havelib" ]] || echo "82-mtl2-native: note: the cache was made with libmali_metal ${wantlib:0:12}, the root has ${havelib:0:12}: entries are keyed by content, so any the new driver would build differently are simply compiled again" >&2
        fi
        U=$C/u501
        install -d -m 0777 "$C" 2>/dev/null || mkdir -p "$C"
        [[ -d $U ]] || { mkdir -p "$U"; chmod 0700 "$U"; chown 501:501 "$U" 2>/dev/null || true; }
        rm -rf "$U/mali-metal"; mkdir -p "$U/mali-metal"
        n=0
        for f in "$WARM"/*.bin; do [[ -f $f ]] || continue; cp "$f" "$U/mali-metal/"; n=$((n + 1)); done
        entries=$(awk '$1 == "entries" {print $2}' "$WARM/MANIFEST")
        [[ -z $entries || $entries == "$n" ]] || echo "82-mtl2-native: note: MANIFEST says $entries entries, $WARM has $n .bin files" >&2
        chmod 0755 "$U/mali-metal"; find "$U/mali-metal" -type f -exec chmod 0644 {} +
        chown -R 501:501 "$U/mali-metal" 2>/dev/null || echo "82-mtl2-native: chown 501:501 failed (not root?): the cache stays with the building user"
        # the specialized functions' store beside it (mk-mali-metal-cache.sh's OUT/fn; an older cache has none)
        nf=0; rm -rf "$U/mali-metal-fn"
        if [[ -d $WARM/fn ]]; then
            mkdir -p "$U/mali-metal-fn"
            for f in "$WARM"/fn/*.fn; do [[ -f $f ]] || continue; cp "$f" "$U/mali-metal-fn/"; nf=$((nf + 1)); done
            chmod 0755 "$U/mali-metal-fn"; find "$U/mali-metal-fn" -type f -exec chmod 0644 {} +
            chown -R 501:501 "$U/mali-metal-fn" 2>/dev/null || true
        fi
        cache="$n entries and $nf functions from $WARM (QuartzCore ${have:0:12})"
    fi
fi
echo "82-mtl2-native: ON  mtl2-native: $(cat "$L/mtl2-native") | libmali_metal $(sha "$B/libmali_metal.dylib" | cut -c1-12) | markers: $G (0777) | proven: $(if [[ -f $P ]]; then tr '\n' ';' < "$P"; else echo "600 cbs/15 s for all"; fi) | cache: $cache"
