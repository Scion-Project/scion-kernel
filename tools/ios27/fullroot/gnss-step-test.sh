#!/bin/bash
# SPDX-License-Identifier: MIT-0
# gnss-step-test.sh : root step 98-gnss on scratch roots, with made-up ESW pieces and a made-up gnssrun (GNSS_BIN_DIR):
# the files land in /private/var/hakios/gnss with their modes, twice changes nothing, the firmware summary counts them,
# ENABLE_GNSS=0 adds nothing, a wrong ESW stops the build with nothing on the root, a device repository without the ESW's
# sums skips the step, undo leaves nothing; gnssrun's default ESW directory is the step's. Then faults put into a copy of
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
cp -R "$T/fw" "$T/fw-wrong"; echo changed >> "$T/fw-wrong/gnss/gnss-esw-1-78000.bin"
mkdir -p "$T/fw-old/sensorhub"; cp "$T/fw/sensorhub/"* "$T/fw-old/sensorhub/"

newroot() { rm -rf "$1"; mkdir -p "$1/System/Library/xpc" "$1/private/var"; : > "$1/System/Library/xpc/launchd.plist"; }
mode() { stat -c %a "$1" 2>/dev/null || stat -f %Lp "$1"; }

# checks TREE : the checks against the step in TREE (a checkout's copy); prints them, returns the number failed
checks() {
	local tree=$1 step="$1/tools/ios27/fullroot/steps.d/98-gnss.sh" R=$T/root fails=0 out
	ok() { echo "ok   $1"; }
	bad() { echo "FAIL $1"; fails=$((fails + 1)); }
	newroot "$R"
	out=$(FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" 2>&1)
	local n=0 f
	for f in gnss-esw-0-5fdf0.bin gnss-esw-1-78000.bin gnss-esw-2-5fff0.bin; do
		cmp -s "$T/fw/gnss/$f" "$R/$D/$f" && [[ $(mode "$R/$D/$f") == 644 ]] && n=$((n + 1))
	done
	[[ $n == 3 ]] && ok "the 3 ESW pieces in /$D, 0644" || bad "ESW on the root: $n of 3 ($out)"
	cmp -s "$T/bin/gnssrun" "$R/$D/gnssrun" && [[ $(mode "$R/$D/gnssrun") == 755 ]] && ok "gnssrun in /$D, 0755" || bad "gnssrun: $out"
	[[ $(ls "$R/$D" | wc -l | tr -d ' ') == 4 ]] && ok "nothing else in /$D" || bad "in /$D: $(ls "$R/$D" | tr '\n' ' ')"
	local before; before=$(cd "$R" && find . -type f -exec cksum {} + | sort)
	FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" >/dev/null 2>&1
	[[ $(cd "$R" && find . -type f -exec cksum {} + | sort) == "$before" ]] && ok "twice changes nothing" || bad "a second run changed the root"
	out=$( (. "$tree/tools/ios27/fullroot/firmware.sh"; FIRMWARE_DIR=$T/fw FIRMWARE_READY=1 fw_summary "$R"; echo "status=$?") 2>&1)
	[[ $out == *"gnss: present and checked, 3 of 3 in /$D"* && $out == *"status=0"* ]] && ok "summary: gnss present, 3 of 3" || bad "summary: $out"
	FIRMWARE_DIR=$T/fw GNSS_BIN_DIR=$T/bin bash "$step" "$R" undo >/dev/null 2>&1
	[[ ! -e $R/private/var/hakios ]] && ok "undo leaves nothing" || bad "undo left $(cd "$R" && find private/var)"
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
	else [[ $out == *"has no gnssrun"* ]] && ok "GNSS_BIN_DIR without gnssrun stops it" || bad "no gnssrun: $out"; fi
	grep -q "const char \*dir = \"/$D\";" "$tree/tools/ios27/gnss/gnssrun.c" && grep -q "^DIR=/$D\$" "$step" &&
		ok "gnssrun's default ESW directory is the step's" || bad "gnssrun's default directory is not /$D"
	return $fails
}

copy() { rm -rf "$T/c"; mkdir -p "$T/c/tools/ios27/fullroot/steps.d" "$T/c/tools/ios27/gnss";
	cp "$SK/tools/ios27/fullroot/"{feature.sh,firmware.sh} "$T/c/tools/ios27/fullroot/"
	cp "$SK/tools/ios27/fullroot/steps.d/98-gnss.sh" "$T/c/tools/ios27/fullroot/steps.d/"
	cp "$SK/tools/ios27/gnss/gnssrun.c" "$T/c/tools/ios27/gnss/"; }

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
tools/ios27/fullroot/steps.d/98-gnss.sh|s/^DIR=\/private\/var\/hakios\/gnss$/DIR=\/private\/var\/hakios\/gps/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/for f in \$(fw_files gnss); do/for f in $(fw_files gnss | head -2); do/
tools/ios27/fullroot/steps.d/98-gnss.sh|s/\[\[ -f \$GNSS_BIN_DIR\/gnssrun \]\] || feature_die/true || feature_die/
tools/ios27/fullroot/firmware.sh|s/\*) on=\${ENABLE_GNSS:-1} why=ENABLE_GNSS dir=\$FW_ROOT_DIR_gnss ;;/*) on=${ENABLE_GNSS:-1} why=ENABLE_GNSS dir=$FW_ROOT_DIR_bt ;;/
FAULTS
[[ $miss == 0 ]] && echo "gnss-step-test: all passed ($i faults caught)" || { echo "gnss-step-test: $miss FAILED"; exit 1; }
