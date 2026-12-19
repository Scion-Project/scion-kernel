#!/bin/bash
# SPDX-License-Identifier: MIT-0
# gnss-step-test.sh : root step 98-gnss on scratch roots, with made-up ESW pieces and a made-up gnssrun (GNSS_BIN_DIR):
# the files land in /private/var/hakios/gnss with their modes, twice changes nothing, the firmware summary counts them,
# ENABLE_GNSS=0 adds nothing, a wrong ESW stops the build with nothing on the root, a device repository without the ESW's
# sums skips the step, undo leaves nothing; gnssrun's default ESW directory is the step's. The provider
# (ENABLE_GNSS_PROVIDER=1): launchd's com.apple.gpsd job starts scion-gnssd, keeps its service, its disabled override is
# out, locationd's UseLegacyLibXpc and Location Services' switch are set beside the keys already there (the switch's
# value before, off, comes back on undo); without the switch, and on undo, the job, the
# override and the preferences are as they were. Then faults put into a copy of
# the step one at a time, each of which the checks must catch. CI runs it (Linux); it runs on macOS too.
set -u
H=$(cd "$(dirname "$0")" && pwd); SK=$(cd "$H/../../.." && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/gnssstep.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
T=$(cd "$T" && pwd)
if command -v shasum >/dev/null 2>&1; then sha() { shasum -a 256 "$1" | cut -c1-64; }; else sha() { sha256sum "$1" | cut -c1-64; }; fi
D=private/var/hakios/gnss

# made-up firmware: the gnss kind (three pieces) and one other kind; a made-up gnssrun
mkdir -p "$T/fw/gnss" "$T/fw/sensorhub" "$T/bin"
for f in gnss-esw-0-5fdf0.bin gnss-esw-1-78000.bin gnss-esw-2-5fff0.bin; do echo "made-up $f" > "$T/fw/gnss/$f"; echo "$(sha "$T/fw/gnss/$f")  $f" >> "$T/fw/gnss/SHA256SUMS"; done
echo "made-up hub" > "$T/fw/sensorhub/hub.bin"; echo "$(sha "$T/fw/sensorhub/hub.bin")  hub.bin" > "$T/fw/sensorhub/SHA256SUMS"
printf '#!/bin/sh\necho made-up gnssrun\n' > "$T/bin/gnssrun"
printf '#!/bin/sh\necho made-up scion-gnssd\n' > "$T/bin/scion-gnssd"
cp -R "$T/fw" "$T/fw-wrong"; echo changed >> "$T/fw-wrong/gnss/gnss-esw-1-78000.bin"
mkdir -p "$T/fw-old/sensorhub"; cp "$T/fw/sensorhub/"* "$T/fw-old/sensorhub/"

# a scratch root: launchd.plist with Apple's gpsd job and one other, gpsd disabled in the overrides, a mobile locationd
# preference file with a key of its own and Location Services off
newroot() {
	rm -rf "$1"; mkdir -p "$1/System/Library/xpc" "$1/private/var/db/com.apple.xpc.launchd" "$1/private/var/mobile/Library/Preferences"
	python3 - "$1" <<'PY'
import plistlib, sys
r = sys.argv[1]
jobs = {'/System/Library/LaunchDaemons/com.apple.gpsd.plist': {'Label': 'com.apple.gpsd', 'Program': '/usr/sbin/gpsd',
        'ProgramArguments': ['/usr/sbin/gpsd'], 'UserName': '_gpsd', 'GroupName': '_gpsd', 'MachServices': {'com.apple.gpsd': True}},
        '/System/Library/LaunchDaemons/com.apple.other.plist': {'Label': 'com.apple.other', 'ProgramArguments': ['/usr/libexec/other']}}
open(r + '/System/Library/xpc/launchd.plist', 'wb').write(plistlib.dumps({'LaunchDaemons': jobs}, fmt=plistlib.FMT_BINARY))
open(r + '/private/var/db/com.apple.xpc.launchd/disabled.plist', 'wb').write(plistlib.dumps({'com.apple.gpsd': True, 'com.apple.x': True}, fmt=plistlib.FMT_BINARY))
open(r + '/private/var/mobile/Library/Preferences/com.apple.locationd.plist', 'wb').write(plistlib.dumps({'Mine': 1, 'LocationServicesEnabledIn8.0': False}, fmt=plistlib.FMT_BINARY))
PY
}
# the state of the provider's pieces on a root, one line each
provider_state() {
	python3 - "$1" <<'PY'
import plistlib, sys, os
r = sys.argv[1]
def ld(p):
    try: return plistlib.load(open(r + p, 'rb'))
    except FileNotFoundError: return None
j = ld('/System/Library/xpc/launchd.plist')['LaunchDaemons']
g = [v for v in j.values() if v.get('Label') == 'com.apple.gpsd']
print('job', len(g), g[0].get('ProgramArguments') if g else '-', g[0].get('Program', '-') if g else '-', g[0].get('UserName') if g else '-', g[0].get('ExitTimeOut', '-') if g else '-',
      sorted((g[0].get('MachServices') or {})) if g else '-', len(j))
print('override', (ld('/private/var/db/com.apple.xpc.launchd/disabled.plist') or {}).get('com.apple.gpsd', '-'))
print('anyuser', ld('/private/var/preferences/com.apple.locationd.plist'))
print('mobile', ld('/private/var/mobile/Library/Preferences/com.apple.locationd.plist'))
PY
}
mode() { stat -c %a "$1" 2>/dev/null || stat -f %Lp "$1"; }

# checks TREE : the checks against the step in TREE (a checkout's copy); prints them, returns the number failed
checks() {
	local tree=$1 step="$1/tools/ios27/fullroot/steps.d/98-gnss.sh" R=$T/root fails=0 out
	ok() { echo "ok   $1"; }
	bad() { echo "FAIL $1"; fails=$((fails + 1)); }
	newroot "$R"
	if [[ $EUID != 0 ]]; then
		out=$(GNSS_OWNERS_LATER=0 FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" 2>&1)
		[[ $out == *"NOT root's (6)"*"scion-gnssd"*"hfs-own.py IMG --set 0:0:755"*"FAILED: undoing it"* && ! -e $R/private/var/hakios ]] &&
			ok "not root's (a build without sudo): fails, names them and the fix, undone" || bad "owners: $out"
		if out=$(STRICT=1 GNSS_OWNERS_LATER=0 FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" 2>&1); then bad "STRICT=1 went on with files not root's"
		else ok "not root's with STRICT=1: the build stops"; fi
		newroot "$R"
	fi
	out=$(FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" 2>&1)
	local n=0 f
	for f in gnss-esw-0-5fdf0.bin gnss-esw-1-78000.bin gnss-esw-2-5fff0.bin; do
		cmp -s "$T/fw/gnss/$f" "$R/$D/$f" && [[ $(mode "$R/$D/$f") == 644 ]] && n=$((n + 1))
	done
	[[ $n == 3 ]] && ok "the 3 ESW pieces in /$D, 0644" || bad "ESW on the root: $n of 3 ($out)"
	cmp -s "$T/bin/gnssrun" "$R/$D/gnssrun" && [[ $(mode "$R/$D/gnssrun") == 755 ]] && ok "gnssrun in /$D, 0755" || bad "gnssrun: $out"
	cmp -s "$T/bin/scion-gnssd" "$R/$D/scion-gnssd" && [[ $(mode "$R/$D/scion-gnssd") == 755 ]] && ok "scion-gnssd in /$D, 0755" || bad "scion-gnssd: $out"
	[[ $(ls "$R/$D" | wc -l | tr -d ' ') == 5 ]] && ok "nothing else in /$D" || bad "in /$D: $(ls "$R/$D" | tr '\n' ' ')"
	local stock; newroot "$T/stock"; stock=$(provider_state "$T/stock")
	[[ $(provider_state "$R") == "$stock" && $out == *"provider off (ENABLE_GNSS_PROVIDER=1"* ]] && ok "provider off by default: job, override, preferences untouched" || bad "provider off: $(provider_state "$R")"
	local before; before=$(cd "$R" && find . -type f -exec cksum {} + | sort)
	FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" >/dev/null 2>&1
	[[ $(cd "$R" && find . -type f -exec cksum {} + | sort) == "$before" ]] && ok "twice changes nothing" || bad "a second run changed the root"
	out=$(ENABLE_GNSS_PROVIDER=1 FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" 2>&1)
	local want="job 1 ['/$D/scion-gnssd'] - root 90 ['com.apple.gpsd'] 2
override -
anyuser {'UseLegacyLibXpc': True}
mobile {'LocationServicesEnabledIn8.0': True, 'Mine': 1, 'UseLegacyLibXpc': True}"
	[[ $(provider_state "$R") == "$want" ]] && ok "provider on: gpsd's job starts scion-gnssd as root, keeps its service; override out; UseLegacyLibXpc and Location Services on beside the keys there" || bad "provider on: $(provider_state "$R") ($out)"
	before=$(cd "$R" && find . -type f -exec cksum {} + | sort)
	ENABLE_GNSS_PROVIDER=1 FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" >/dev/null 2>&1
	[[ $(cd "$R" && find . -type f -exec cksum {} + | sort) == "$before" ]] && ok "provider on twice changes nothing" || bad "a second provider run changed the root"
	FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" >/dev/null 2>&1
	[[ $(provider_state "$R") == "$stock" && ! -e $R/usr/local/share/scion ]] && ok "provider switched off again: all as it was, no record left" || bad "provider off again: $(provider_state "$R")"
	ENABLE_GNSS_PROVIDER=1 FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" >/dev/null 2>&1
	FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" undo >/dev/null 2>&1
	[[ $(provider_state "$R") == "$stock" && ! -e $R/usr/local/share/scion ]] && ok "undo with the provider on: all as it was" || bad "undo provider: $(provider_state "$R")"
	ENABLE_GNSS_PROVIDER=1 FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" >/dev/null 2>&1
	out=$( (. "$tree/tools/ios27/fullroot/firmware.sh"; FIRMWARE_DIR=$T/fw FIRMWARE_READY=1 fw_summary "$R"; echo "status=$?") 2>&1)
	[[ $out == *"gnss: present and checked, 3 of 3 in /$D"* && $out == *"status=0"* ]] && ok "summary: gnss present, 3 of 3" || bad "summary: $out"
	FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" undo >/dev/null 2>&1
	[[ ! -e $R/private/var/hakios && $(provider_state "$R") == "$stock" ]] && ok "undo leaves nothing" || bad "undo left $(cd "$R" && find private/var/hakios) $(provider_state "$R")"
	out=$( (. "$tree/tools/ios27/fullroot/firmware.sh"; FIRMWARE_DIR=$T/fw FIRMWARE_READY=1 fw_summary "$R"; echo "status=$?") 2>&1)
	[[ $out == *"gnss: ABSENT, 0 of 3"* && $out == *"status=1"* ]] && ok "summary of a root without it: ABSENT, status 1" || bad "summary absent: $out"
	newroot "$R"
	out=$(ENABLE_GNSS=0 FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" 2>&1)
	[[ ! -e $R/private/var/hakios && $out == *"off (ENABLE_GNSS=0)"* ]] && ok "ENABLE_GNSS=0 adds nothing" || bad "ENABLE_GNSS=0: $out"
	newroot "$R"
	if out=$(FIRMWARE_DIR=$T/fw-wrong GNSS_BIN_DIR=$T/bin bash "$step" "$R" 2>&1); then bad "a wrong ESW was taken: $out"
	else [[ $out == *"WRONG SUM"*"gnss-esw-1-78000.bin"* && ! -e $R/private/var/hakios ]] && ok "a wrong ESW stops it, named, nothing on the root" || bad "wrong ESW: $out"; fi
	newroot "$R"
	out=$(FIRMWARE_DIR=$T/fw-old GNSS_BIN_DIR=$T/bin bash "$step" "$R" 2>&1); local st=$?
	[[ $st == 0 && $out == *"skipped"*"gnss/SHA256SUMS"* && ! -e $R/private/var/hakios ]] && ok "no ESW sums in the device repository: skipped, nothing added" || bad "no sums ($st): $out"
	newroot "$R"
	if out=$(FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/fw bash "$step" "$R" 2>&1); then bad "a GNSS_BIN_DIR without gnssrun was taken"
	else [[ $out == *"lacks gnssrun or scion-gnssd"* ]] && ok "GNSS_BIN_DIR without the programs stops it" || bad "no gnssrun: $out"; fi
	grep -q "#define GB_DEFAULT_DIR \"/$D\"" "$tree/tools/ios27/gnss/gnss_bringup.h" && grep -q "^DIR=/$D\$" "$step" &&
		grep -q "^PROG = '/$D/scion-gnssd'\$" "$tree/tools/ios27/gnss/provider-root.py" &&
		ok "gnssrun's default ESW directory is the step's" || bad "gnssrun's default directory is not /$D"
	return $fails
}

copy() { rm -rf "$T/c"; mkdir -p "$T/c/tools/ios27/fullroot/steps.d" "$T/c/tools/ios27/gnss";
	cp "$SK/tools/ios27/fullroot/"{feature.sh,firmware.sh} "$T/c/tools/ios27/fullroot/"
	cp "$SK/tools/ios27/fullroot/steps.d/98-gnss.sh" "$T/c/tools/ios27/fullroot/steps.d/"
	cp "$SK/tools/ios27/gnss/"{gnss_bringup.h,provider-root.py} "$T/c/tools/ios27/gnss/"; }

export GNSS_OWNERS_LATER=1   # a scratch root made without root: only the one check above asks for root's files
checks "$SK"; f=$?
[[ $f == 0 ]] || { echo "gnss-step-test: $f FAILED"; exit 1; }
i=0 miss=0
while IFS='|' read -r file fault; do
	[[ -n $fault ]] || continue
	i=$((i + 1)); copy
	sed -i.bak "$fault" "$T/c/$file" && rm -f "$T/c/$file.bak"
	if cmp -s "$T/c/$file" "$SK/$file"; then echo "FAIL fault $i did not apply: $fault"; miss=$((miss + 1)); continue; fi
	if checks "$T/c" >/dev/null 2>&1; then echo "FAIL fault $i NOT caught: $fault"; miss=$((miss + 1)); else echo "ok   fault $i caught: $fault"; fi
done <<'FAULTS'
tools/ios27/fullroot/steps.d/98-gnss.sh|s/"\$R\$DIR\/\$f" 0644/"$R$DIR\/$f" 0755/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/^	fw_prepare || feature_die/	true || feature_die/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/feature_skip "\$FIRMWARE_DIR has no/feature_die "$FIRMWARE_DIR has no/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/^	rm -rf "\$R\$DIR"$/	rm -f "$R$DIR\/gnssrun"/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/^	gnss_owners$/	true/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/^DIR=\/private\/var\/hakios\/gnss$/DIR=\/private\/var\/hakios\/gps/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/for f in \$(fw_files gnss); do/for f in $(fw_files gnss | head -2); do/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/\[\[ -f \$GNSS_BIN_DIR\/gnssrun \&\& -f \$GNSS_BIN_DIR\/scion-gnssd \]\] || feature_die/true || feature_die/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/ENABLE_GNSS_PROVIDER:-0} == 1/ENABLE_GNSS_PROVIDER:-1} == 1/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/provider-root.py" "\$R" --undo > \/dev\/null/provider-root.py" "$R" > \/dev\/null/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/^	\/usr\/bin\/python3 "\$FEATURE_SK\/tools\/ios27\/gnss\/provider-root.py" "\$R" --undo | sed/	true | sed/
tools/ios27/gnss/provider-root.py|s/^    o.pop(LABEL, None)$/    pass/
tools/ios27/gnss/provider-root.py|s/^job.pop('Program', None)$/pass/
tools/ios27/gnss/provider-root.py|s/^job\['UserName'\] = 'root'$/pass/
tools/ios27/gnss/provider-root.py|s/^job\['ExitTimeOut'\] = 90 /pass #/
tools/ios27/gnss/provider-root.py|s/kv = load(pref_file(dname)) or {}/kv = {}/
tools/ios27/gnss/provider-root.py|s/if 'override' in st: o\[LABEL\] = st\['override'\]/if 0: pass/
tools/ios27/gnss/provider-root.py|s/if was.get('file') is False and/if False and/
tools/ios27/gnss/provider-root.py|s/^if not os.path.exists(STATE):$/if True:/
tools/ios27/gnss/provider-root.py|s/{\*\*LEGACY, 'LocationServicesEnabledIn8.0': True}/LEGACY/
tools/ios27/gnss/provider-root.py|s/kv.update(was.get('values', {}))/pass/
tools/ios27/gnss/provider-root.py|s/for k in ours: kv.pop(k, None)/pass/
tools/ios27/fullroot/firmware.sh|s/\*) on=\${ENABLE_GNSS:-1} why=ENABLE_GNSS dir=\$FW_ROOT_DIR_gnss ;;/*) on=${ENABLE_GNSS:-1} why=ENABLE_GNSS dir=$FW_ROOT_DIR_bt ;;/
FAULTS
[[ $miss == 0 ]] && echo "gnss-step-test: all passed ($i faults caught)" || { echo "gnss-step-test: $miss FAILED"; exit 1; }
