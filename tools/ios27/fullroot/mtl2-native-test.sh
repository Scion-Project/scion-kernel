#!/bin/bash
# mtl2-native-test.sh: steps.d/82-mtl2-native.sh on made-up roots: native ON for backboardd by default, the marker directory,
# old markers removed, the shader cache installed only when made from the root's QuartzCore library, and every way it is off.
set -uo pipefail
H=$(cd "$(dirname "$0")" && pwd); S=$H/steps.d/82-mtl2-native.sh
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
sha() { if command -v shasum >/dev/null; then shasum -a 256 "$@"; else sha256sum "$@"; fi; }
mode() { stat -c %a "$1" 2>/dev/null || stat -f %Lp "$1"; }
root() { rm -rf "$T/r"; mkdir -p "$T/r/System/Library/Extensions/StarbiteMetal.bundle" "$T/r/System/Library/Frameworks/QuartzCore.framework"
         echo dylib > "$T/r/System/Library/Extensions/StarbiteMetal.bundle/libmali_metal.dylib"
         echo library > "$T/r/System/Library/Frameworks/QuartzCore.framework/default.metallib"; }
warm() { rm -rf "$T/w"; mkdir -p "$T/w"; echo a > "$T/w/k1.bin"; echo b > "$T/w/k2.bin"
         { echo "quartzcore $1"; echo "entries 2"; } > "$T/w/MANIFEST"; }
L=$T/r/private/var/local
QSHA=$(echo library | sha | cut -d' ' -f1)

root; warm "$QSHA"; mkdir -p "$L/mtl2-native-refused"; echo "armed" > "$L/mtl2-native-refused/backboardd"
out=$(WARM_MALI_METAL=$T/w bash "$S" "$T/r" 2>&1); echo "$out" | sed 's/^/     /'
check "default: mtl2-native names backboardd" '[[ "$(cat "$L/mtl2-native")" == backboardd ]]'
check "default: the marker directory is 0777" '[[ $(mode "$L/mtl2-native-refused") == 777 ]]'
check "default: an earlier driver's marker is removed" '[[ ! -e $L/mtl2-native-refused/backboardd ]]'
check "default: the cache is installed (2 entries, dir 0755, files 0644)" '[[ -f $L/m2v-cache/u501/mali-metal/k1.bin && -f $L/m2v-cache/u501/mali-metal/k2.bin && $(mode "$L/m2v-cache/u501/mali-metal") == 755 && $(mode "$L/m2v-cache/u501/mali-metal/k1.bin") == 644 ]]'
check "default: the MANIFEST is not installed" '[[ ! -e $L/m2v-cache/u501/mali-metal/MANIFEST ]]'
check "default: says ON" 'echo "$out" | grep -q "82-mtl2-native: ON  mtl2-native: backboardd"'
out=$(WARM_MALI_METAL=$T/w bash "$S" "$T/r" 2>&1)
check "idempotent: a second run gives the same files" '[[ "$(cat "$L/mtl2-native")" == backboardd && $(ls "$L/m2v-cache/u501/mali-metal" | wc -l | tr -d " ") == 2 ]]'

root; warm "0000"
out=$(WARM_MALI_METAL=$T/w bash "$S" "$T/r" 2>&1)
check "another library: no cache installed" '[[ ! -e $L/m2v-cache/u501/mali-metal ]]'
check "another library: said loudly" 'echo "$out" | grep -q "NOT MADE FROM THIS ROOT"'
check "another library: native still on" '[[ "$(cat "$L/mtl2-native")" == backboardd ]]'
out=$(WARM_MALI_METAL=$T/w WARM_MALI_METAL_STRICT=1 bash "$S" "$T/r" 2>&1); rc=$?
check "another library, WARM_MALI_METAL_STRICT=1: stops" '[[ $rc != 0 ]]'

root; out=$(WARM_MALI_METAL=none bash "$S" "$T/r" 2>&1)
check "no warm cache: native on, no cache" '[[ "$(cat "$L/mtl2-native")" == backboardd && ! -e $L/m2v-cache/u501/mali-metal ]]'

root; out=$(WARM_MALI_METAL=none MTL2_NATIVE_PROCESSES="backboardd SpringBoard" bash "$S" "$T/r" 2>&1)
check "MTL2_NATIVE_PROCESSES names more" '[[ "$(cat "$L/mtl2-native")" == "backboardd SpringBoard" ]]'

out=$(WARM_MALI_METAL=none MTL2_NATIVE=0 bash "$S" "$T/r" 2>&1)
check "MTL2_NATIVE=0: no mtl2-native" '[[ ! -e $L/mtl2-native ]] && echo "$out" | grep -q OFF'

root; out=$(WARM_MALI_METAL=none ENABLE_METAL_CA=0 bash "$S" "$T/r" 2>&1)
check "ENABLE_METAL_CA=0: no mtl2-native" '[[ ! -e $L/mtl2-native ]]'

root; rm "$T/r/System/Library/Extensions/StarbiteMetal.bundle/libmali_metal.dylib"
out=$(WARM_MALI_METAL=none bash "$S" "$T/r" 2>&1)
check "no libmali_metal.dylib in the bundle: no mtl2-native, said loudly" '[[ ! -e $L/mtl2-native ]] && echo "$out" | grep -q "has no libmali_metal.dylib"'

# 80-metal-ca.sh installs the dylib with the bundle, or removes an older one
F=$T/f/StarbiteMetal.bundle; mkdir -p "$F/_CodeSignature"
for f in StarbiteMetal libvulkan_panfrost.dylib Info.plist _CodeSignature/CodeResources libmali_metal.dylib; do echo "$f" > "$F/$f"; done
(cd "$T/f" && find StarbiteMetal.bundle -type f | sort | while IFS= read -r f; do sha "$f"; done > MANIFEST.sha256)
root; METAL_CA_FILES=$T/f bash "$H/steps.d/metal-ca/80-metal-ca.sh" "$T/r" >/dev/null 2>&1
check "80-metal-ca: installs libmali_metal.dylib from the bundle" '[[ "$(cat "$T/r/System/Library/Extensions/StarbiteMetal.bundle/libmali_metal.dylib")" == libmali_metal.dylib ]]'
rm "$F/libmali_metal.dylib"; (cd "$T/f" && find StarbiteMetal.bundle -type f | sort | while IFS= read -r f; do sha "$f"; done > MANIFEST.sha256)
METAL_CA_FILES=$T/f bash "$H/steps.d/metal-ca/80-metal-ca.sh" "$T/r" >/dev/null 2>&1
check "80-metal-ca: a bundle without it removes the older one" '[[ ! -e $T/r/System/Library/Extensions/StarbiteMetal.bundle/libmali_metal.dylib ]]'

# mk-bundle27.sh: native in by default, NATIVE_METAL=0 leaves it out
check "mk-bundle27.sh: native in unless NATIVE_METAL=0" 'grep -q "if \[ \"\${NATIVE_METAL:-1}\" != 0 \]; then" "$H/../metal/mk-bundle27.sh"'

[[ $fails == 0 ]] && echo "mtl2-native-test: all passed" || { echo "mtl2-native-test: $fails FAILED"; exit 1; }
