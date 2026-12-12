#!/bin/bash
# storage-step-test.sh : steps.d/47-storage.sh on a synthetic root (no phone, no Apple files): off by default (changes nothing);
# with ENABLE_STORAGE_JOBS=1 it takes filesystems:e-apfs off
# com.apple.spaceattributiond in launchd.plist and the job's own plist, leaves another job's limit alone, is idempotent,
# and undo puts the key back. Exit 0 when all checks pass.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); S=$H/steps.d/47-storage.sh
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
R=$T/root; mkdir -p "$R/System/Library/xpc" "$R/System/Library/LaunchDaemons"
/usr/bin/python3 -I - "$R" <<'PY'
import plistlib, sys
r = sys.argv[1]
sa = {'Label': 'com.apple.spaceattributiond', '_LimitLoadToDeviceTree': ['filesystems:e-apfs'],
      'MachServices': {'com.apple.spaceattributiond': True}, 'ProgramArguments': ['/System/Library/PrivateFrameworks/SpaceAttribution.framework/spaceattributiond']}
wl = {'Label': 'com.apple.wifid', '_LimitLoadToDeviceTree': ['wlan'], 'ProgramArguments': ['/usr/sbin/wifid']}
other = {'Label': 'com.apple.spaceattributiond', '_LimitLoadToDeviceTree': ['something-else']}
plistlib.dump({'LaunchDaemons': {'/System/Library/LaunchDaemons/com.apple.spaceattributiond.plist': sa,
                                 '/System/Library/LaunchDaemons/com.apple.wifid.plist': wl}}, open(r + '/System/Library/xpc/launchd.plist', 'wb'), fmt=plistlib.FMT_BINARY)
plistlib.dump({'/x/other.plist': other}, open(r + '/System/Library/xpc/launchd-disabled.plist', 'wb'), fmt=plistlib.FMT_BINARY)
plistlib.dump(sa, open(r + '/System/Library/LaunchDaemons/com.apple.spaceattributiond.plist', 'wb'), fmt=plistlib.FMT_BINARY)
PY
state() { /usr/bin/python3 -I - "$R" <<'PY'
import plistlib, sys
r = sys.argv[1]
d = plistlib.load(open(r + '/System/Library/xpc/launchd.plist', 'rb'))['LaunchDaemons']
j = plistlib.load(open(r + '/System/Library/LaunchDaemons/com.apple.spaceattributiond.plist', 'rb'))
o = plistlib.load(open(r + '/System/Library/xpc/launchd-disabled.plist', 'rb'))['/x/other.plist']
print(d['/System/Library/LaunchDaemons/com.apple.spaceattributiond.plist'].get('_LimitLoadToDeviceTree'),
      j.get('_LimitLoadToDeviceTree'), d['/System/Library/LaunchDaemons/com.apple.wifid.plist'].get('_LimitLoadToDeviceTree'),
      o.get('_LimitLoadToDeviceTree'))
PY
}
fail=0; chk() { if [[ $2 == "$3" ]]; then echo "ok    $1"; else echo "FAIL  $1: got [$2], want [$3]"; fail=1; fi; }
ORIG="['filesystems:e-apfs'] ['filesystems:e-apfs'] ['wlan'] ['something-else']"
chk "synthetic root" "$(state)" "$ORIG"
ENABLE_STORAGE_JOBS=0 bash "$S" "$R" >/dev/null; chk "ENABLE_STORAGE_JOBS=0 changes nothing" "$(state)" "$ORIG"
out=$(env -u ENABLE_STORAGE_JOBS bash "$S" "$R" | tail -1); chk "default: off, changes nothing" "$(state)" "$ORIG"
chk "default: says how to turn it on" "$out" "47-storage: off (default; ENABLE_STORAGE_JOBS=1 turns it on)"
export ENABLE_STORAGE_JOBS=1
out=$(bash "$S" "$R" | tail -1); chk "apply: 2 places" "$out" "47-storage: com.apple.spaceattributiond no longer limited to an APFS device tree (2 place(s) changed)"
chk "apply: e-apfs gone, wifid and other limits kept" "$(state)" "None None ['wlan'] ['something-else']"
out=$(bash "$S" "$R" | tail -1); chk "idempotent" "$out" "47-storage: com.apple.spaceattributiond no longer limited to an APFS device tree (0 place(s) changed)"
[[ -f $R/usr/local/share/scion/storage-limit.plist ]] && echo "ok    removed values kept" || { echo "FAIL  no storage-limit.plist"; fail=1; }
bash "$S" "$R" undo >/dev/null; chk "undo restores" "$(state)" "$ORIG"
[[ ! -e $R/usr/local/share/scion/storage-limit.plist ]] && echo "ok    undo deletes the record" || { echo "FAIL  record left"; fail=1; }
[[ $fail == 0 ]] && echo "STORAGE-STEP-TEST: PASS" || echo "STORAGE-STEP-TEST: FAIL"; exit $fail
