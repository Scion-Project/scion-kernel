#!/bin/bash
# SPDX-License-Identifier: MIT-0
# frankel-steps-test.sh : the Pixel 10's own root steps (46-timebase, 78-pvr-ask, 79-pvr-metal, 84-ca-software, 91-wifid, 93-thermald) and macho-pages.py
# on a synthetic root: no phone, no Apple files, no Xcode (the program that thermald's build would make is a stand-in).
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
export PY=${PY:-python3}; R=$T/root; P=$R/System/Library/xpc/launchd.plist
n=0; ok() { n=$((n + 1)); echo "ok   $1"; }; die() { echo "FAIL $1"; exit 1; }
mkdir -p "$R/System/Library/xpc" "$R/private/var/local" "$R/usr/libexec"
"$PY" - "$P" <<'PY'
import plistlib, sys
plistlib.dump({'LaunchDaemons': {'/a': {'Label': 'com.apple.backboardd', 'EnvironmentVariables': {}}, '/w': {'Label': 'com.apple.wifid', 'Program': '/usr/sbin/wifid', '_LimitLoadToDeviceTree': ['wlan']}}}, open(sys.argv[1], 'wb'))
PY
cp "$P" "$T/stock.plist"
job() { "$PY" -c 'import plistlib,sys; print(next((j for j in plistlib.load(open(sys.argv[1],"rb"))["LaunchDaemons"].values() if j["Label"]==sys.argv[2]), None))' "$P" "$1"; }

# the S9's root is not touched by any of them
for s in 46-timebase 78-pvr-ask 79-pvr-metal 84-ca-software 91-wifid 93-thermald; do DEVICE=starlte bash "$H/steps.d/$s.sh" "$R" >/dev/null; done
cmp -s "$P" "$T/stock.plist" && [[ -z $(find "$R/private/var/local" "$R/usr/libexec" -type f) ]] && ok "the S9: nothing changed" || die "a Pixel step changed the S9's root"
export DEVICE=frankel

# 79: off by default and refuses what backboardd could not load; 84 follows it
echo backboardd > "$R/private/var/local/mtl2-native"
bash "$H/steps.d/79-pvr-metal.sh" "$R" >/dev/null; [[ ! -e $R/private/var/local/mtl2-native ]] && ok "Metal off: no process is left on it" || die "mtl2-native left"
bash "$H/steps.d/84-ca-software.sh" "$R" >/dev/null; [[ $(job com.apple.backboardd) == *CA_DISABLE_ASYNCHRONOUS* ]] && ok "software rendering is the default" || die "84 off"
ENABLE_PVR_METAL=1 bash "$H/steps.d/84-ca-software.sh" "$R" >/dev/null; [[ $(job com.apple.backboardd) != *CA_DISABLE_ASYNCHRONOUS* ]] && ok "84 follows ENABLE_PVR_METAL" || die "84 stays"
macho() { # macho SUBTYPE LOG2PAGE FILE : the smallest signed Mach-O macho-pages.py reads
	"$PY" -c '
import struct, sys
sub, page = int(sys.argv[1]), int(sys.argv[2])
cd = struct.pack(">2I", 0xfade0c02, 48) + bytes(31) + bytes([page]) + bytes(8)
cs = struct.pack(">3I2I", 0xfade0cc0, 20 + len(cd), 1, 0, 20) + cd
open(sys.argv[3], "wb").write(struct.pack("<8I", 0xfeedfacf, 0x0100000c, sub, 6, 1, 16, 0, 0) + struct.pack("<4I", 0x1d, 16, 48, len(cs)) + cs)' "$@"; }
mkdir -p "$T/f/StarbiteMetal.bundle"; B=$T/f/StarbiteMetal.bundle
try() { ENABLE_PVR_METAL=1 PVR_METAL_FILES=$T/f bash "$H/steps.d/79-pvr-metal.sh" "$R" 2>&1 || true; }
macho 0 14 "$B/StarbiteMetal"; macho 2 14 "$B/libpvr_metal.dylib"; [[ $(try) == *"'arm64 16384'"* ]] && ok "an arm64 bundle is refused" || die "arm64 taken"
macho 2 12 "$B/StarbiteMetal"; [[ $(try) == *"'arm64e 4096'"* ]] && ok "a signature for 4 KB pages is refused" || die "4 KB taken"
printf 'junk junk junk junk junk junk junk' > "$B/StarbiteMetal"; [[ $(try) == *"no good"* ]] && ok "a file that is no Mach-O is refused" || die "junk taken"

# 78-pvr-ask: off by default; one for 16 KB pages only, its job says what it is asked for, once, and nothing goes to a disk; and back
bash "$H/steps.d/78-pvr-ask.sh" "$R" >/dev/null; [[ ! -e $R/usr/libexec/scion-pvr-ask && $(job org.scion.pvr-ask) == None ]] && ok "no questions without being asked" || die "pvr-ask there"
ask() { ENABLE_PVR_ASK=1 STRICT=1 PVR_ASK_FILE=$T/pvr-ask bash "$H/steps.d/78-pvr-ask.sh" "$R" "$@" 2>&1; }
macho 2 12 "$T/pvr-ask"; if ask >"$T/said"; then die "4 KB taken"; elif grep -q "'arm64e 4096'" "$T/said"; then ok "questions signed for 4 KB pages are refused"; else die "$(cat "$T/said")"; fi
macho 2 14 "$T/pvr-ask"; PVR_ASK_OPTIONS="-f 29 -r" ask >/dev/null; j=$(job org.scion.pvr-ask)
[[ -x $R/usr/libexec/scion-pvr-ask && $j == *"'-w', '180', '-f', '29', '-r']"* && $j == *"'LaunchOnlyOnce': True"* && $j != *StandardOut* && $j != *KeepAlive* ]] && ok "pvr-ask installed: asked once, from the 29th on" || die "pvr-ask: $j"
ask undo >/dev/null; [[ ! -e $R/usr/libexec/scion-pvr-ask && $(job org.scion.pvr-ask) == None ]] && ok "pvr-ask undone" || die "pvr-ask not undone"

# 91-wifid: off by default, on only when asked, and back
bash "$H/steps.d/91-wifid.sh" "$R" >/dev/null; [[ $(job com.apple.wifid) == *wlan* ]] && ok "wifid is left limited" || die "wifid freed without being asked"
ENABLE_WIFI=1 STRICT=1 bash "$H/steps.d/91-wifid.sh" "$R" >/dev/null; [[ $(job com.apple.wifid) != *wlan* ]] && ok "ENABLE_WIFI=1: wifid may start" || die "wifid still limited"
bash "$H/steps.d/91-wifid.sh" "$R" undo >/dev/null; [[ $(job com.apple.wifid) == *wlan* ]] && ok "undone" || die "wifid's limit not back"

# 93-thermald: the job and the program together, its words to a file, and back
mkdir -p "$T/bin"; printf '#!/bin/sh\nexit 0\n' > "$T/bin/xcrun"; cat > "$T/bin/bash" <<'S'
#!/bin/sh
# the build is Xcode's: a stand-in makes its two files
case "$1" in */thermald/build.sh) mkdir -p "$2/bin" "$2/daemons"; echo stand-in > "$2/bin/scion-thermald"; cp "${1%/*}/org.scion.thermald.plist" "$2/daemons/";; *) exec /bin/bash "$@";; esac
S
chmod +x "$T/bin"/*
FEATURE_BUILD_DIR=$T/build STRICT=1 PATH=$T/bin:$PATH /bin/bash "$H/steps.d/93-thermald.sh" "$R" >/dev/null
[[ -x $R/usr/libexec/scion-thermald && $(job org.scion.thermald) == *scion-thermald.log* && $(job org.scion.thermald) != *console* ]] && ok "thermald installed, its job there, no word to the console" || die "thermald"
/bin/bash "$H/steps.d/93-thermald.sh" "$R" undo >/dev/null; [[ ! -e $R/usr/libexec/scion-thermald && $(job org.scion.thermald) == None ]] && ok "thermald undone" || die "thermald not undone"

# 46-timebase: the numbers it asks for, by a stand-in for the two tools
mkdir -p "$T/tools/speed"; for t in swift audio; do echo 'import sys; open(sys.argv[0] + ".args", "w").write(" ".join(sys.argv[2:])); print("done")' > "$T/tools/speed/$t-timebase.py"; done
IOS27_TOOLS=$T/tools bash "$H/steps.d/46-timebase.sh" "$R" >/dev/null
[[ $(cat "$T/tools/speed/swift-timebase.py.args") == "--numer 625 --denom 24" && $(cat "$T/tools/speed/audio-timebase.py.args") == "--numer 625 --denom 24" && $(cat "$R/private/var/local/timebase-hz") == 38400000 ]] && ok "38.4 MHz is 625/24" || die "timebase numbers"
IOS27_TOOLS=$T/tools TIMEBASE_HZ=62500000 bash "$H/steps.d/46-timebase.sh" "$R" >/dev/null; [[ $(cat "$T/tools/speed/swift-timebase.py.args") == "--numer 16 --denom 1" ]] && ok "62.5 MHz is 16/1" || die "QEMU's own number"
echo 'import sys; sys.exit("patched for another timebase")' > "$T/tools/speed/audio-timebase.py"
if IOS27_TOOLS=$T/tools bash "$H/steps.d/46-timebase.sh" "$R" >/dev/null 2>&1; then die "a refused cache is not noticed"; else ok "a refused cache stops the step"; fi
if TIMEBASE_HZ=38.4 bash "$H/steps.d/46-timebase.sh" "$R" >/dev/null 2>&1; then die "a bad number is taken"; else ok "a bad number is refused"; fi
echo "frankel-steps-test: $n passed"
