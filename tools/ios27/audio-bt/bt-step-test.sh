#!/bin/bash
# SPDX-License-Identifier: MIT-0
# bt-step-test.sh : what 60-audio-bt.sh and steps.d/92-bt.sh do to a root made up here (no phone, no Apple file, no compiler: the
# built pieces are empty files). The Galaxy S9's way has everything it had; the Pixel 10's has Bluetooth and nothing of the S9's sound;
# undo gives back the root as it was.
# usage: tools/ios27/audio-bt/bt-step-test.sh
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
die() { echo "bt-step-test: FAILED: $*" >&2; exit 1; }
L=System/Library/xpc/launchd.plist
D=/System/Library/LaunchDaemons
make_root() {
	rm -rf "$T/root"; mkdir -p "$T/root/System/Library/xpc" "$T/root/System/Library/Audio/Plug-Ins/HAL/BTAudioHALPlugin.driver" \
		"$T/root/usr/lib" "$T/root/usr/libexec" "$T/root/private/etc" "$T/root/private/var/mobile/Library/Preferences" "$T/root/Library/Preferences"
	python3 - "$T/root/$L" <<'PY'
import plistlib, sys
D = '/System/Library/LaunchDaemons/com.apple.'
def job(n): return {'Label': 'com.apple.' + n, 'ProgramArguments': ['/usr/sbin/' + n]}
plistlib.dump({'LaunchDaemons': {D + 'other.plist': job('other')}}, open(sys.argv[1], 'wb'))
plistlib.dump({D + n + '.plist': job(n) for n in ('audiomxd', 'bluetoothd', 'BlueTool')},
              open(sys.argv[1].replace('launchd.plist', 'launchd-disabled.plist'), 'wb'))
PY
}
jobs() { python3 -c 'import plistlib,sys; print(*sorted(j["Label"][10:]+":"+j["ProgramArguments"][0].split("/")[-1] for j in plistlib.load(open(sys.argv[1],"rb"))["LaunchDaemons"].values()))' "$T/root/$L"; }
transport() { python3 -c 'import plistlib,sys; print(plistlib.load(open(sys.argv[1],"rb"))["LaunchDaemons"]["'$D'/com.apple.bluetoothd.plist"]["EnvironmentVariables"]["BT_HCI_TRANSPORT"])' "$T/root/$L"; }
sums() { (cd "$T/root" && find . -type f ! -path "./System/Library/xpc/*" | sort | xargs shasum); jobs; }
pieces() {	# pieces <scripts' names>
	rm -rf "$T/f"; mkdir -p "$T/f/bluetool"
	touch "$T/f/hakios-inject" "$T/f/hakios.bluetool.dylib" "$T/f/hakios.bluetoothd.dylib"
	for m in "$@"; do cp "$H/bluetool/$m".*.script "$T/f/bluetool/"; done
}
run() { env AUDIO_BT=1 FILES="$T/f" "$@" bash "$H/60-audio-bt.sh" "$T/root" ${UNDO:+undo} >/dev/null; }

# the S9
make_root; before=$(sums); pieces N104AP D22AP; mkdir "$T/f/HakiosAudio.driver"; touch "$T/f/HakiosAudio.driver/HakiosAudio"
run X=1
[[ $(jobs) == "BlueTool:hakios-inject audiomxd:audiomxd bluetoothd:hakios-inject other:other" ]] || die "the S9's jobs: $(jobs)"
[[ -f $T/root/System/Library/Audio/Plug-Ins/HAL/HakiosAudio.driver/HakiosAudio ]] || die "the S9 has lost its sound"
[[ $(ls "$T/root/private/etc/bluetool" | wc -l) -eq 4 ]] || die "the S9's scripts"
[[ $(transport) == H4:POSIX:com.apple.uart.bluetooth,4000000 ]] || die "the transport"
UNDO=1 run X=1; [[ $(sums) == "$before" ]] || die "the S9's undo leaves something"
echo "ok   the S9: sound and Bluetooth as before, and undone"

# the Pixel 10
make_root; before=$(sums); pieces D73AP
if run X=1 2>/dev/null; then die "no HakiosAudio.driver, and the S9's way did not say so"; fi
run BT_ONLY=1
[[ $(jobs) == "BlueTool:hakios-inject bluetoothd:hakios-inject other:other" ]] || die "the Pixel's jobs: $(jobs)"
[[ ! -e $T/root/System/Library/Audio/Plug-Ins/HAL/HakiosAudio.driver && ! -e $T/root/private/var/hakios ]] || die "something of the S9's on the Pixel"
[[ -f $T/root/private/etc/bluetool/D73AP.boot.script && $(transport) == H4:POSIX:com.apple.uart.bluetooth,4000000 ]] || die "BlueTool's script"
once=$(sums); run BT_ONLY=1; [[ $(sums) == "$once" ]] || die "a second run changes something"
run BT_ONLY=1 BT_SOUND=1; [[ $(jobs) == *" audiomxd:audiomxd "* ]] || die "BT_SOUND=1 without audiomxd"
UNDO=1 run BT_ONLY=1; [[ $(sums) == "$before" ]] || die "the Pixel's undo leaves something"
echo "ok   the Pixel 10: Bluetooth alone, twice the same, with BT_SOUND=1 audiomxd, and undone"

# the step: for the Pixel, and only when asked
S=$H/../fullroot/steps.d/92-bt.sh
ENABLE_BT=1 bash "$S" "$T/root" | grep -q "not for starlte" || die "the step on an S9"
DEVICE=frankel bash "$S" "$T/root" | grep -q "off (ENABLE_BT=0)" || die "the step on without being asked"
[[ $(sums) == "$before" ]] || die "a step that is off changed the root"
echo "ok   92-bt.sh: the Pixel's, and off until asked"
echo "bt-step-test: all passed"
