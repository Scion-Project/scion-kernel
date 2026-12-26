#!/bin/bash
# mtl2-native-test.sh: steps.d/82-mtl2-native.sh on made-up roots: native ON for backboardd by default, the marker directory,
# old markers removed, the shader cache installed only when made from the root's QuartzCore library, and every way it is off.
set -uo pipefail
H=$(cd "$(dirname "$0")" && pwd); S=$H/steps.d/82-mtl2-native.sh
T=$(mktemp -d); trap 'rm -rf "$T" "$H/steps.d/.wtwin1.sh" "$H/steps.d/.wtwin2.sh" "$H/steps.d/.wtwin3.sh"' EXIT
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
. "$H/../../lib/sh/sha256.sh"     # sha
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

# the Pixel 10's bundle: its own library, and never the cache made for the Galaxy S9's GPU
root; warm "$QSHA"; mv "$T/r/System/Library/Extensions/StarbiteMetal.bundle/"{libmali_metal,libpvr_metal}.dylib
out=$(WARM_MALI_METAL=$T/w bash "$S" "$T/r" 2>&1)
check "libpvr_metal.dylib in the bundle: native on, and named" '[[ "$(cat "$L/mtl2-native")" == backboardd ]] && echo "$out" | grep -q "| libpvr_metal "'
check "libpvr_metal.dylib in the bundle: not another GPU's cache" '[[ ! -e $L/m2v-cache/u501/mali-metal ]]'

# WEBKIT_GPU_NATIVE=1: WebKit's GPU process native and a Metal client; off by default
W=com.apple.WebKit.GPU
root; mkdir -p "$L"; echo backboardd > "$L/mtl2-clients"
out=$(WARM_MALI_METAL=none bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE unset: $W in neither list" '[[ "$(cat "$L/mtl2-native")" == backboardd && "$(cat "$L/mtl2-clients")" == backboardd ]]'
out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE=1: native and a client" '[[ "$(cat "$L/mtl2-native")" == "backboardd $W" && "$(cat "$L/mtl2-clients")" == "backboardd $W" ]]'
out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE=1: idempotent" '[[ "$(cat "$L/mtl2-native")" == "backboardd $W" && "$(cat "$L/mtl2-clients")" == "backboardd $W" ]]'
out=$(WARM_MALI_METAL=none bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE off again: native list back to backboardd" '[[ "$(cat "$L/mtl2-native")" == backboardd ]]'
root; mkdir -p "$L"; printf 'backboardd\nPosterBoard\n' > "$L/mtl2-clients"
out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 MTL2_NATIVE_PROCESSES="backboardd $W" bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE=1: other clients kept, names not doubled" '[[ "$(cat "$L/mtl2-clients")" == "backboardd PosterBoard $W" && "$(cat "$L/mtl2-native")" == "backboardd $W" ]]'
root; mkdir -p "$L"; echo "* -Camera" > "$L/mtl2-clients"
out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE=1: a '*' client list is left alone" '[[ "$(cat "$L/mtl2-clients")" == "* -Camera" ]]'
root; mkdir -p "$L"; echo "* -$W" > "$L/mtl2-clients"
out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE=1: a client list that denies it is left alone, said loudly" '[[ "$(cat "$L/mtl2-clients")" == "* -$W" ]] && echo "$out" | grep -q "denies"'
root; out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE=1 without mtl2-clients: said loudly" 'echo "$out" | grep -q "no mtl2-clients"'
root; out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 MTL2_NATIVE=0 bash "$S" "$T/r" 2>&1)
check "WEBKIT_GPU_NATIVE=1 with MTL2_NATIVE=0: nothing, said loudly" '[[ ! -e $L/mtl2-native ]] && echo "$out" | grep -q "needs the native driver"'
# twins: the step without the client line, and without the native line, are told apart from it
sed "s/^\( *\)printf '%s %s.*/\1:/" "$S" > "$H/steps.d/.wtwin1.sh"
root; mkdir -p "$L"; echo backboardd > "$L/mtl2-clients"; WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$H/steps.d/.wtwin1.sh" "$T/r" >/dev/null 2>&1
check "WEBKIT twin: without the client line it gets no device" '! cmp -s "$S" "$H/steps.d/.wtwin1.sh" && [[ "$(cat "$L/mtl2-clients")" == backboardd && "$(cat "$L/mtl2-native")" == "backboardd $W" ]]'
grep -v 'PROCS="$PROCS $WK"' "$S" > "$H/steps.d/.wtwin2.sh"
root; mkdir -p "$L"; echo backboardd > "$L/mtl2-clients"; WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$H/steps.d/.wtwin2.sh" "$T/r" >/dev/null 2>&1
check "WEBKIT twin: without the native line it stays on metal2vulkan" '! cmp -s "$S" "$H/steps.d/.wtwin2.sh" && [[ "$(cat "$L/mtl2-native")" == backboardd ]]'

# WEBKIT_GPU_NATIVE=1: its own launch proof in mtl2-native-proven (1 command buffer, 15 s); backboardd named nowhere in it
PV=$L/mtl2-native-proven
root; mkdir -p "$L"; echo backboardd > "$L/mtl2-clients"
out=$(WARM_MALI_METAL=none bash "$S" "$T/r" 2>&1)
check "proven: WEBKIT_GPU_NATIVE unset: no mtl2-native-proven (600 and 15 for every process)" '[[ ! -e $PV ]] && echo "$out" | grep -q "proven: 600 cbs/15 s for all"'
out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$S" "$T/r" 2>&1)
check "proven: WEBKIT_GPU_NATIVE=1 writes '$W 1 15', mode 0644, said" '[[ "$(cat "$PV")" == "$W 1 15" && $(mode "$PV") == 644 ]] && echo "$out" | grep -q "proven: $W 1 15;"'
check "proven: no line names backboardd" '! grep -qE "^(backboardd|\*)[[:space:]]" "$PV"'
out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$S" "$T/r" 2>&1)
check "proven: idempotent" '[[ "$(cat "$PV")" == "$W 1 15" ]]'
printf '# mine\nPosterBoard 5 20\n%s 9 9\n' "$W" > "$PV"
out=$(WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 WEBKIT_GPU_PROVEN="2 30" bash "$S" "$T/r" 2>&1)
check "proven: its line first, an older one of its replaced, other lines kept, WEBKIT_GPU_PROVEN used" '[[ "$(cat "$PV")" == "$W 2 30
# mine
PosterBoard 5 20" ]]'
out=$(WARM_MALI_METAL=none bash "$S" "$T/r" 2>&1)
check "proven: WEBKIT_GPU_NATIVE off again: its line removed, the others kept" '[[ "$(cat "$PV")" == "# mine
PosterBoard 5 20" ]]'
printf '%s 1 15\n' "$W" > "$PV"; out=$(WARM_MALI_METAL=none bash "$S" "$T/r" 2>&1)
check "proven: off again with nothing else in it: the file removed" '[[ ! -e $PV ]]'
# twin: the step without the proven line leaves WebKit.GPU on 600 and 15, so a closed Safari sends it back to metal2vulkan
sed 's/^if \[\[ \$WEBKIT == 1 \]\]; then want=.*/if false; then :/' "$S" > "$H/steps.d/.wtwin3.sh"
root; mkdir -p "$L"; echo backboardd > "$L/mtl2-clients"; WARM_MALI_METAL=none WEBKIT_GPU_NATIVE=1 bash "$H/steps.d/.wtwin3.sh" "$T/r" >/dev/null 2>&1
check "proven twin: without its line, no proof of its own" '! cmp -s "$S" "$H/steps.d/.wtwin3.sh" && [[ ! -e $PV && "$(cat "$L/mtl2-native")" == "backboardd $W" ]]'

# 80-metal-ca.sh installs the dylib with the bundle, or removes an older one
F=$T/f/StarbiteMetal.bundle; mkdir -p "$F/_CodeSignature"
for f in StarbiteMetal libvulkan_panfrost.dylib Info.plist _CodeSignature/CodeResources libmali_metal.dylib; do echo "$f" > "$F/$f"; done
(cd "$T/f" && find StarbiteMetal.bundle -type f | sort | while IFS= read -r f; do sha "$f"; done > MANIFEST.sha256)
root; METAL_CA_FILES=$T/f bash "$H/steps.d/metal-ca/80-metal-ca.sh" "$T/r" >/dev/null 2>&1
check "80-metal-ca: installs libmali_metal.dylib from the bundle" '[[ "$(cat "$T/r/System/Library/Extensions/StarbiteMetal.bundle/libmali_metal.dylib")" == libmali_metal.dylib ]]'
rm "$F/libmali_metal.dylib"; (cd "$T/f" && find StarbiteMetal.bundle -type f | sort | while IFS= read -r f; do sha "$f"; done > MANIFEST.sha256)
METAL_CA_FILES=$T/f bash "$H/steps.d/metal-ca/80-metal-ca.sh" "$T/r" >/dev/null 2>&1
check "80-metal-ca: a bundle without it removes the older one" '[[ ! -e $T/r/System/Library/Extensions/StarbiteMetal.bundle/libmali_metal.dylib ]]'
mv "$F/libvulkan_panfrost.dylib" "$F/libpvr_metal.dylib"; (cd "$T/f" && find StarbiteMetal.bundle -type f | sort | while IFS= read -r f; do sha "$f"; done > MANIFEST.sha256)
METAL_CA_FILES=$T/f bash "$H/steps.d/metal-ca/80-metal-ca.sh" "$T/r" >/dev/null 2>&1
check "80-metal-ca: the Pixel 10's bundle: libpvr_metal.dylib and no PanVK" '[[ -f $T/r/System/Library/Extensions/StarbiteMetal.bundle/libpvr_metal.dylib && ! -e $T/r/System/Library/Extensions/StarbiteMetal.bundle/libvulkan_panfrost.dylib ]]'

# 83-metal-everywhere.sh: on by default, every process on mali-metal and the bridge as every one's fallback; =0 off
E=$H/steps.d/83-metal-everywhere.sh
mkdir "$T/steps.d"; cp "$H/mtl2-env.required" "$T/"     # the broken copies below read it from beside their folder, as the step does
cat > "$T/listed.c" <<'EOC'
#include "mtl2_clients.h"
int main(int argc, char **argv) { (void)argc; return mtl2_clients_listed(argv[1], argv[2]) ? 0 : 1; }
EOC
if ${CC:-cc} -I"$H/../metal2" -o "$T/listed" "$T/listed.c" 2>/dev/null; then listed() { "$T/listed" "$L/$1" "$2"; }
else echo "     (no cc: the lists are compared as text only)"; listed() { case $1 in mtl2-bridge) [[ $2 == backboardd || $2 == SpringBoard && "$(cat "$L/$1")" == *SpringBoard* ]];; *) [[ " $(cat "$L/$1") " != *" -$2 "* ]];; esac; }; fi
root; WARM_MALI_METAL=none bash "$S" "$T/r" >/dev/null 2>&1; echo backboardd > "$L/mtl2-clients"; echo "SWEET_MTL2_DEXR=1" > "$L/mtl2-env"
out=$(METAL_EVERYWHERE=0 bash "$E" "$T/r" 2>&1)
check "83 =0: OFF, the lists untouched, no mtl2-bridge" '[[ "$(cat "$L/mtl2-clients")" == backboardd && "$(cat "$L/mtl2-native")" == backboardd && ! -e $L/mtl2-bridge && "$(cat "$L/mtl2-env")" == "SWEET_MTL2_DEXR=1" ]] && echo "$out" | grep -q OFF'
out=$(bash "$E" "$T/r" 2>&1); echo "$out" | sed 's/^/     /'
check "83 default: ON, every process gets a device, natively" 'listed mtl2-clients MobileSafari && listed mtl2-clients com.apple.WebKit.GPU && listed mtl2-clients backboardd && listed mtl2-native MobileSafari && listed mtl2-native backboardd'
check "83 on: the bridge is every process's fallback" 'listed mtl2-bridge backboardd && listed mtl2-bridge MobileSafari && listed mtl2-bridge SpringBoard'
check "83 on: the proof: backboardd 600 15, every other process 1 2" '[[ "$(cat "$L/mtl2-native-proven")" == "backboardd 600 15
* 1 2" ]]'
required=$(grep -v '^#\|^$' "$(dirname "$E")/../mtl2-env.required")     # what every root carries, after the step's own five
check "83 on: the heap and feature switches in mtl2-env and what every root carries, the other lines kept" '[[ -n "$required" ]] && [[ "$(cat "$L/mtl2-env")" == "SWEET_MTL2_DEXR=1
MM_LAZY_HEAP=1
MM_IDLE_HEAP=1
MM_MSAA=1
MM_DEPTH=1
MM_VISIBLE=1
$required" ]]'
check "83 on: cameracaptured stays on mali-metal (mtl2-native-stay), no other process does" 'listed mtl2-native-stay cameracaptured && ! listed mtl2-native-stay backboardd && ! listed mtl2-native-stay SpringBoard'
before=$(cat "$L/mtl2-clients" "$L/mtl2-native" "$L/mtl2-bridge" "$L/mtl2-env" "$L/mtl2-native-stay")
METAL_EVERYWHERE=1 bash "$E" "$T/r" >/dev/null 2>&1
check "83 on: idempotent" '[[ "$(cat "$L/mtl2-clients" "$L/mtl2-native" "$L/mtl2-bridge" "$L/mtl2-env" "$L/mtl2-native-stay")" == "$before" ]]'
METAL_NATIVE_STAY="cameracaptured MapKit*" bash "$E" "$T/r" >/dev/null 2>&1
check "83 on: METAL_NATIVE_STAY names the list" '[[ "$(cat "$L/mtl2-native-stay")" == "cameracaptured MapKit*" ]] && listed mtl2-native-stay cameracaptured'
METAL_NATIVE_STAY= bash "$E" "$T/r" >/dev/null 2>&1
check "83 on: METAL_NATIVE_STAY empty: no mtl2-native-stay" '[[ ! -e $L/mtl2-native-stay ]]'
bash "$E" "$T/r" >/dev/null 2>&1
check "83 on: backboardd's failed command buffers are recovered in place (mtl2-native-recover), no other process's" 'listed mtl2-native-recover backboardd && ! listed mtl2-native-recover SpringBoard && ! listed mtl2-native-recover cameracaptured'
METAL_NATIVE_RECOVER="backboardd WidgetRenderer*" bash "$E" "$T/r" >/dev/null 2>&1
check "83 on: METAL_NATIVE_RECOVER names the list" '[[ "$(cat "$L/mtl2-native-recover")" == "backboardd WidgetRenderer*" ]]'
METAL_NATIVE_RECOVER= bash "$E" "$T/r" >/dev/null 2>&1
check "83 on: METAL_NATIVE_RECOVER empty: no mtl2-native-recover" '[[ ! -e $L/mtl2-native-recover ]]'
grep -v '^if \[\[ -n \$RECOVER \]\]' "$E" > "$T/steps.d/twin7.sh"; bash "$T/steps.d/twin7.sh" "$T/r" >/dev/null 2>&1
check "83 twin: without the recover line backboardd's first GPU fault marks it (the 14 Dec bridge)" '! cmp -s "$E" "$T/steps.d/twin7.sh" && [[ ! -e $L/mtl2-native-recover ]]'
bash "$E" "$T/r" >/dev/null 2>&1
echo "MobileSafari 5 5" > "$L/mtl2-native-proven"
METAL_DENY="Camera *Poster*" METAL_NATIVE_DENY="SpringBoard" METAL_BRIDGE=backboardd METAL_BRIDGE_CLIENTS="SpringBoard" bash "$E" "$T/r" >/dev/null 2>&1
check "83 on: METAL_DENY names and patterns get no device" '! listed mtl2-clients Camera && ! listed mtl2-clients AegirPoster && ! listed mtl2-clients PosterBoard && listed mtl2-clients MobileSafari'
check "83 on: METAL_NATIVE_DENY and METAL_BRIDGE_CLIENTS put a process on the bridge" '[[ "$(cat "$L/mtl2-native-proven")" == "MobileSafari 5 5
backboardd 600 15
* 1 2" ]] && ! listed mtl2-native SpringBoard && listed mtl2-bridge SpringBoard && listed mtl2-native MobileSafari && ! listed mtl2-bridge MobileSafari'
out=$(METAL_EVERYWHERE=0 bash "$E" "$T/r" 2>&1)
check "83 off again: mtl2-bridge, mtl2-native-stay and mtl2-native-recover removed" '[[ ! -e $L/mtl2-bridge && ! -e $L/mtl2-native-stay && ! -e $L/mtl2-native-recover ]]'
# twins: the step without its mtl2-bridge line, and without its switch, are told apart from it
root; WARM_MALI_METAL=none bash "$S" "$T/r" >/dev/null 2>&1; echo backboardd > "$L/mtl2-clients"
grep -v '^same "\$BR" ' "$E" > "$T/steps.d/twin1.sh"; bash "$T/steps.d/twin1.sh" "$T/r" >/dev/null 2>&1
check "83 twin: without the mtl2-bridge line no process is held off the bridge" '! cmp -s "$E" "$T/steps.d/twin1.sh" && ! listed mtl2-bridge backboardd && [[ ! -e $L/mtl2-bridge ]]'
root; WARM_MALI_METAL=none bash "$S" "$T/r" >/dev/null 2>&1; echo backboardd > "$L/mtl2-clients"
grep -v '^if \[\[ -n \$STAY \]\]' "$E" > "$T/steps.d/twin6.sh"; bash "$T/steps.d/twin6.sh" "$T/r" >/dev/null 2>&1
check "83 twin: without the stay line cameracaptured is marked by its refusals (the N8 crash loop)" '! cmp -s "$E" "$T/steps.d/twin6.sh" && [[ ! -e $L/mtl2-native-stay ]]'
root; WARM_MALI_METAL=none bash "$S" "$T/r" >/dev/null 2>&1; echo backboardd > "$L/mtl2-clients"
grep -v "^touch \"\$L/mtl2-native-proven\"" "$E" > "$T/steps.d/twin3.sh"; bash "$T/steps.d/twin3.sh" "$T/r" >/dev/null 2>&1
check "83 twin: without the proof line an app closed from the switcher would go to the bridge" '! cmp -s "$E" "$T/steps.d/twin3.sh" && ! grep -qs "^\* " $L/mtl2-native-proven'
root; WARM_MALI_METAL=none bash "$S" "$T/r" >/dev/null 2>&1; echo backboardd > "$L/mtl2-clients"
sed 's/METAL_EVERYWHERE:-1/METAL_EVERYWHERE:-0/' "$E" > "$T/steps.d/twin4.sh"; bash "$T/steps.d/twin4.sh" "$T/r" >/dev/null 2>&1
check "83 twin: with the default off, the default run leaves backboardd alone" '! cmp -s "$E" "$T/steps.d/twin4.sh" && [[ "$(cat "$L/mtl2-clients")" == backboardd ]]'
root; WARM_MALI_METAL=none bash "$S" "$T/r" >/dev/null 2>&1; echo backboardd > "$L/mtl2-clients"
sed 's/^ON=.*/ON=1/' "$E" > "$T/steps.d/twin2.sh"; METAL_EVERYWHERE=0 bash "$T/steps.d/twin2.sh" "$T/r" >/dev/null 2>&1
check "83 twin: with the switch stuck on, =0 does change the lists" '! cmp -s "$E" "$T/steps.d/twin2.sh" && [[ "$(cat "$L/mtl2-clients")" != backboardd ]]'
root; WARM_MALI_METAL=none bash "$S" "$T/r" >/dev/null 2>&1; echo backboardd > "$L/mtl2-clients"
sed 's/MM_IDLE_HEAP=1\\nMM_MSAA=1\\nMM_DEPTH=1\\nMM_VISIBLE=1\\n/MM_IDLE_HEAP=1\\n/' "$E" > "$T/steps.d/twin5.sh"; bash "$T/steps.d/twin5.sh" "$T/r" >/dev/null 2>&1
check "83 twin: without the feature switches a pipeline with MSAA, depth or a written texture would be refused" '! cmp -s "$E" "$T/steps.d/twin5.sh" && ! grep -q "^MM_VISIBLE=1" "$L/mtl2-env" && grep -q "^MM_LAZY_HEAP=1" "$L/mtl2-env"'
root; mkdir -p "$L"; echo backboardd > "$L/mtl2-clients"
out=$(bash "$E" "$T/r" 2>&1)
check "83 on without the native driver: nothing changed, said loudly" '[[ "$(cat "$L/mtl2-clients")" == backboardd && ! -e $L/mtl2-bridge && ! -e $L/mtl2-native ]] && echo "$out" | grep -q "NOTHING CHANGED"'

# mk-bundle27.sh: native in by default, NATIVE_METAL=0 leaves it out
check "mk-bundle27.sh: native in unless NATIVE_METAL=0" 'grep -q "if \[ \"\${NATIVE_METAL:-1}\" != 0 \]; then" "$H/../metal/mk-bundle27.sh"'

[[ $fails == 0 ]] && echo "mtl2-native-test: all passed" || { echo "mtl2-native-test: $fails FAILED"; exit 1; }
