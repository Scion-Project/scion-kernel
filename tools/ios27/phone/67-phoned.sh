#!/bin/bash
# 67-phoned.sh ROOT BIN [undo] : calls and texts from the phone's own modem. SPDX-License-Identifier: MIT-0
#
# Installs scion-phoned (BIN/scion-phoned, from build.sh) as /usr/local/bin/scion-phoned with its job com.scion.phoned in iOS's
# launchd cache, its library /usr/lib/ph.dylib (loaded only through the boot-arg sweetinject), and an example of its configuration.
# The daemon exits 0 at once, and launchd leaves it, without /private/var/local/scion-phone.conf or in a boot whose kernel has no
# /dev/scion-modem; without the daemon the library changes nothing.
#   undo  removes everything this step added, but not a configuration somebody wrote and not the texts that wait
set -euo pipefail
R=$1; B=${2:-}; how=${3:-add}
J=$R/System/Library/xpc/launchd.plist
[[ -f $J ]] || { echo "67-phoned: $R has no launchd.plist" >&2; exit 1; }
EX=$R/private/var/local/scion-phone.conf.example
case $how in
add)
	install -d "$R/usr/local/bin" "$R/private/var/local"
	install -m 0755 "$B/scion-phoned" "$R/usr/local/bin/scion-phoned"
	install -m 0755 "$B/ph.dylib" "$R/usr/lib/ph.dylib"
	cat > "$EX" <<'CONF'
# scion-phoned (docs/pixel10-cellular.md). Copy to scion-phone.conf to switch it on, and take the # away from the lines you want.
# EMERGENCY CALLS DO NOT WORK WITH THIS SOFTWARE. Keep another phone at hand.
#radio=1
#calls=1
#ims=1
# your operator's access point for data, and the one for calls over LTE (nearly always "ims")
#apn=internet
#ims_apn=ims
# data abroad costs money
#roaming=1
CONF
	chmod 0644 "$EX"
	[[ $EUID != 0 ]] || chown 0:0 "$R/usr/local/bin/scion-phoned" "$R/usr/lib/ph.dylib" "$EX"
	;;
undo)
	rm -f "$R/usr/local/bin/scion-phoned" "$R/usr/lib/ph.dylib" "$EX";;
*) echo "67-phoned: add or undo" >&2; exit 2;;
esac
/usr/bin/python3 - "$J" "$how" <<'PY'
import plistlib, sys
path, how = sys.argv[1:]
d = plistlib.load(open(path, 'rb')); jobs = d['LaunchDaemons']
K = '/System/Library/LaunchDaemons/com.scion.phoned.plist'
if how == 'add':
    jobs[K] = {'Label': 'com.scion.phoned', 'ProgramArguments': ['/usr/local/bin/scion-phoned'], 'RunAtLoad': True,
               'KeepAlive': {'SuccessfulExit': False}, 'ThrottleInterval': 10, 'UserName': 'root',
               'LimitLoadToSessionType': 'System', 'ProcessType': 'Interactive'}
else:
    jobs.pop(K, None)
data = plistlib.dumps(d, fmt=plistlib.FMT_BINARY); plistlib.loads(data)
with open(path, 'r+b') as f:
    f.truncate(0); f.write(data)
print('67-phoned: %s: phoned %s' % (how, 'in' if K in jobs else 'out'))
PY
