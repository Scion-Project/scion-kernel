#!/bin/bash
# SPDX-License-Identifier: MIT-0
# warm-clean-test.sh : warm-clean.sh on a synthetic root (no Apple files). Logs, the switch that puts private data in them, the keychain, the MobileGestalt cache and the network
# interfaces go, from closed directories (mode 000) too; directories and their modes, `.migrated`, what a warm start is for, and a symbolic link's target stay; a second run removes nothing.
# Then warm-clean.sh is broken in twelve ways, and each has to fail. Linux or macOS. Exit 0 when all of that holds.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'chmod -R u+rwx "$T"; rm -rf "$T"' EXIT
mkdir -p "$T/tools/pixel" "$T/tools/fullroot/steps.d"; cp "$H/../fullroot/steps.d/99-var-temp.sh" "$T/tools/fullroot/steps.d/"

GO="db/diagnostics/Persist/1.tracev3 db/diagnostics/logd.0.log log/com.apple.xpc.launchd/launchd.log logs/AKSSetup.log
logs/CrashReporter/a.ips mobile/Library/Logs/CrashReporter/b.ips Keychains/keychain-2.db Keychains/keychain-2.db-wal
preferences/SystemConfiguration/NetworkInterfaces.plist preferences/Logging/com.apple.system.logging.plist tmp/x mobile/tmp/com.apple.a/y db/prng.seed db/analyticsd/state.sqlite db/scion-sapd/sapd.log
containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist"
STAY="preferences/Logging/.migrated db/diagnostics/.migrated db/uuidtext/.migrated db/uuidtext/AB/CDEF db/uuidtext/dsc/0123 db/analyticsd/config.sqlite db/analyticsd/config.sqlite-wal db/lsd/a.csstore db/scion-sapd/sapd-ios preferences/SystemConfiguration/preferences.plist
mobile/Containers/Data/InternalDaemon/1/com.apple.LaunchServices-1.csstore mobile/Library/Preferences/p.plist keybags/systembag.kb
containers/Shared/SystemGroup/systemgroup.com.apple.lsd.iconscache/Library/Caches/icon
containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/meta.plist"

SHUT=containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library

# holds SCRIPT : does it leave a root as it should? Says the first thing that is wrong
holds() {
	local V=$T/root/private/var f; chmod -R u+rwx "$T/root" 2>/dev/null || true; rm -rf "$T/root" "$T/outside"; mkdir -p "$V" "$T/outside"; echo keep > "$T/outside/precious"
	for f in $GO $STAY; do mkdir -p "$V/$(dirname "$f")"; echo x > "$V/$f"; done
	mkdir -p "$V/root/Library"; ln -s "$T/outside" "$V/root/Library/Logs"
	cp "$1" "$T/tools/pixel/warm-clean.sh"
	(cd "$V" && find . -type d ! -path './tmp/*' | sort) > "$T/dirs"
	chmod 000 "$V/$SHUT/Caches"; chmod 000 "$V/$SHUT"
	bash "$T/tools/pixel/warm-clean.sh" "$T/root" > "$T/o" 2>&1 || { echo "it failed: $(tail -1 "$T/o")"; return 1; }
	[[ $(find "$V" -type d -perm 0000 2>/dev/null) == "$V/$SHUT" ]] || { echo "a closed directory stays open"; return 1; }
	chmod 700 "$V/$SHUT"
	[[ $(find "$V/$SHUT" -type d -perm 0000 2>/dev/null) == "$V/$SHUT/Caches" ]] || { echo "a closed directory in one stays open"; return 1; }
	chmod 700 "$V/$SHUT/Caches"
	for f in $GO; do [[ ! -e $V/$f ]] || { echo "$f is still there"; return 1; }; done
	for f in $STAY; do [[ -e $V/$f ]] || { echo "$f is gone"; return 1; }; done
	[[ -e $T/outside/precious && -L $V/root/Library/Logs ]] || { echo "a link was followed"; return 1; }
	(cd "$V" && find . -type d | sort) | cmp -s - "$T/dirs" || { echo "a directory is gone"; return 1; }
	bash "$T/tools/pixel/warm-clean.sh" "$T/root" | tail -1 | grep -qx 'warm-clean: 0 files removed' || { echo "a second run removes more"; return 1; }
}
holds "$H/warm-clean.sh" || { cat "$T/o"; exit 1; }

n=0
# broken WHAT SED : warm-clean.sh changed by SED must not pass
broken() {
	sed "$2" "$H/warm-clean.sh" > "$T/broken.sh"; ! cmp -s "$T/broken.sh" "$H/warm-clean.sh" || { echo "FAIL  $1: nothing changed"; exit 1; }
	if why=$(holds "$T/broken.sh"); then echo "FAIL  $1: not noticed"; exit 1; fi
	n=$((n + 1)); echo "ok    $1: $why"
}
broken "the keychain stays" '/^drop machine Keychains/d'
broken "the hardware's answers stay" '/mobilegestaltcache/d'
broken ".migrated goes too" 's/ ! -name .migrated$//'
broken "directories go too" 's/^\tn=.*/&; [[ ! -d $p ]] || find "$p" -mindepth 1 -type d -empty -exec rmdir {} +/'
broken "a link is followed" '/symbolic link: left/d; s/find "$p"/find -H "$p"/'
broken "closed directories are left open" 's/^\tclose$//; /^trap close/d'
broken "the seed stays" '/prng.seed$/d'
broken "the temporary files stay" '/99-var-temp.sh" "$R"/d'
broken "the log's texts go" 's,^for d in db/diagnostics,& db/uuidtext,'
broken "analyticsd's list of events goes" "s/^\(drop logs db.analyticsd\).*/\1/"
broken "what analyticsd counted stays" '/^drop logs db.analyticsd/d'
broken "the log keeps private data" '/^drop private/d'
echo "warm-clean-test: OK, $n of 12 mistakes noticed"
