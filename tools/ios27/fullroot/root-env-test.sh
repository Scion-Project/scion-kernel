#!/bin/bash
# root-env-test.sh : on a synthetic root (no phone, no Apple files), the switches every root carries and its time zone:
#   mtl2-env-check.sh passes a file with every line of mtl2-env.required and names each one missing or set otherwise;
#   steps.d/83-metal-everywhere.sh writes them (a line of the same key replaced, other lines kept, idempotent);
#   steps.d/41-timezone.sh points localtime at Europe/Dublin (SCION_TZ), keeps the directory's 0555, is idempotent,
#   refuses a zone the root does not have or a name with "..", and undo goes back to US/Pacific. Linux or macOS.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); CHK=$H/mtl2-env-check.sh; Q=$H/mtl2-env.required
T=$(mktemp -d); trap 'chmod -R u+rwx "$T" 2>/dev/null; rm -rf "$T"' EXIT
fail=0; chk() { if [[ $2 == "$3" ]]; then echo "ok    $1"; else echo "FAIL  $1: got [$2], want [$3]"; fail=1; fi; }
req=$(grep -v '^#\|^$' "$Q")
[[ $(printf '%s\n' "$req" | grep -cx 'MM_AFBC=0') == 1 && $(printf '%s\n' "$req" | grep -cx 'HOT_MTL2_CONSOLE=1') == 1 ]] || { echo "FAIL  the list lost MM_AFBC=0 or HOT_MTL2_CONSOLE=1"; fail=1; }

# mtl2-env-check.sh
printf 'X=1\n%s\n' "$req" > "$T/env-all"; rc=0; bash "$CHK" "$T/env-all" > /dev/null || rc=$?; chk "check: every line present" $rc 0
grep -v '^MM_AFBC=' "$T/env-all" > "$T/env-miss"; rc=0; out=$(bash "$CHK" "$T/env-miss") || rc=$?
chk "check: MM_AFBC missing fails" $rc 1; chk "check: names it" "$(grep -c 'missing MM_AFBC=0' <<<"$out")" 1
sed 's/^MM_AFBC=0$/MM_AFBC=1/' "$T/env-all" > "$T/env-other"; rc=0; bash "$CHK" "$T/env-other" > /dev/null || rc=$?; chk "check: MM_AFBC=1 fails" $rc 1
rc=0; bash "$CHK" "$T/nothing" > /dev/null || rc=$?; chk "check: no file" $rc 2

# step 83 on a root with the native driver on
R=$T/root; L=$R/private/var/local; mkdir -p "$L"; echo backboardd > "$L/mtl2-clients"; echo backboardd > "$L/mtl2-native"
printf 'SWEET_MTL2_DEXR=1\nMM_AFBC=1\nHOT_MTL2_CONSOLE=0\n' > "$L/mtl2-env"
bash "$H/steps.d/83-metal-everywhere.sh" "$R" > /dev/null
rc=0; bash "$CHK" "$L/mtl2-env" > /dev/null || rc=$?; chk "83: every required line written" $rc 0
chk "83: MM_AFBC=1 replaced" "$(grep -c '^MM_AFBC=' "$L/mtl2-env")" 1
chk "83: HOT_MTL2_CONSOLE=0 replaced" "$(grep -c '^HOT_MTL2_CONSOLE=' "$L/mtl2-env")" 1
chk "83: other lines kept" "$(grep -cx 'SWEET_MTL2_DEXR=1' "$L/mtl2-env")" 1
chk "83: MM_VISIBLE still written" "$(grep -cx 'MM_VISIBLE=1' "$L/mtl2-env")" 1
cp "$L/mtl2-env" "$T/env1"; bash "$H/steps.d/83-metal-everywhere.sh" "$R" > /dev/null
chk "83: idempotent" "$(cmp -s "$T/env1" "$L/mtl2-env" && echo same || echo changed)" same

# 41-timezone.sh
Z=$T/tz; mkdir -p "$Z/usr/share/zoneinfo.default/Europe" "$Z/usr/share/zoneinfo.default/US" "$Z/private/var/db/timezone"
echo d > "$Z/usr/share/zoneinfo.default/Europe/Dublin"; echo p > "$Z/usr/share/zoneinfo.default/US/Pacific"
ln -s /var/db/timezone/zoneinfo/US/Pacific "$Z/private/var/db/timezone/localtime"; chmod 0555 "$Z/private/var/db/timezone"
md() { stat -c %a "$1" 2>/dev/null || stat -f %Lp "$1"; }
S=$H/steps.d/41-timezone.sh; lt() { readlink "$Z/private/var/db/timezone/localtime"; }
bash "$S" "$Z" > /dev/null; chk "tz: Europe/Dublin by default" "$(lt)" /var/db/timezone/zoneinfo/Europe/Dublin
chk "tz: directory mode kept" "$(md "$Z/private/var/db/timezone")" 555
chk "tz: idempotent" "$(bash "$S" "$Z")" "41-timezone: already Europe/Dublin"
rc=0; SCION_TZ=Mars/Base bash "$S" "$Z" 2> /dev/null || rc=$?; chk "tz: a zone the root lacks refused" $rc 1
chk "tz: unchanged after a refusal" "$(lt)" /var/db/timezone/zoneinfo/Europe/Dublin
rc=0; SCION_TZ=../../etc bash "$S" "$Z" 2> /dev/null || rc=$?; chk "tz: '..' refused" $rc 1
bash "$S" "$Z" undo > /dev/null; chk "tz: undo" "$(lt)" /var/db/timezone/zoneinfo/US/Pacific
[[ $fail == 0 ]] && echo "root-env-test: all passed" || { echo "root-env-test: FAILED"; exit 1; }
