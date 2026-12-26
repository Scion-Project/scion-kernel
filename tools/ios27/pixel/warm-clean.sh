#!/bin/bash
# SPDX-License-Identifier: MIT-0
# warm-clean.sh ROOT : take out of a mounted root what a run in QEMU left in it and a phone must not start with (docs/ios27/PIXEL10.md,
# "A root that was already started"). It only removes files: an ordinary user's mount without owners cannot write one with the right owner,
# and everything removed here is made again by the program it belongs to. Directories stay, with their owners.
#
#   logs     the unified log, crash reports, the programs' own text logs. `.migrated` stays: build-root.sh puts it there so that logd
#            does not look for an older layout
#   private  the test root's Enable-Private-Data (docs/ios27/LOGS.md): with it the log has names, addresses and identifiers in plain text
#   machine  what holds for the machine it was made on and for no other:
#              Keychains         securityd's items are wrapped with a key from the storage chip's serial number (docs/ios27/KEYSTORE.md).
#                                QEMU's disk has another one, so the phone could open none of them
#              MobileGestalt     the cache of answers about the hardware
#              SystemConfiguration/NetworkInterfaces.plist   the network interfaces found, with their addresses
#              db/prng.seed      the random numbers' seed: two phones must not start from one
#   temp     what 99-var-temp.sh empties, and the files of /private/var/mobile/tmp
# Kept, because it is what the run was for: data containers, LaunchServices' database, icons, posters, caches, and two that look like logs
# but say nothing about a run. Without them a root whose writes stay in memory (ufs_root=ram:ios) gives 250 MB for them at every start:
#   db/uuidtext                       the texts of the programs' log calls: logd copies them out of the shared cache and the programs once
#   db/analyticsd/config.sqlite*      the system's own list of the events analyticsd may count. What it counted (state.sqlite) goes
# Safe to run again: a second run removes nothing.
# Containers of system services have mode 000 and an ACL for iOS's own group: they are opened for the search and closed again.
set -euo pipefail
R=${1:?usage: warm-clean.sh ROOT}; H=$(cd "$(dirname "$0")" && pwd); V=$R/private/var
[[ -d $V && ! -L $R/private && ! -L $V ]] || { echo "warm-clean: $R has no /private/var directory" >&2; exit 1; }
total=0

# reopen PATH : give an ordinary user the closed directories at or under PATH; their names go to CLOSED. A closed one can hide another
CLOSED=()
reopen() {
	local d more=1
	while [[ $more == 1 ]]; do
		more=0
		while IFS= read -r -d '' d; do chmod 700 "$d"; CLOSED+=("$d"); more=1; done < <(find "$1" -type d -perm 0000 -print0 2>/dev/null)
	done
}
close() { local i; for ((i = ${#CLOSED[@]} - 1; i >= 0; i--)); do chmod 000 "${CLOSED[i]}"; done; CLOSED=(); }
trap close EXIT

# drop KIND PATH [find's conditions] : the files (not the directories) at or under PATH, a symbolic link's target never
drop() {
	local kind=$1 p=$V/$2 n; shift 2
	[[ -e $p ]] || return 0
	[[ ! -L $p ]] || { echo "warm-clean: ${p#"$R"} is a symbolic link: left alone"; return 0; }
	reopen "$p"
	n=$(find "$p" ! -type d "$@" -print -exec rm -f {} + | wc -l | tr -d ' ')
	close
	[[ $n == 0 ]] || echo "warm-clean: $kind: ${p#"$R"}: $n files"
	total=$((total + n))
}

for d in db/diagnostics log logs mobile/Library/Logs root/Library/Logs db/systemstats db/DumpPanic db/scion-sapd/sapd.log dextcores audit msgs; do
	drop logs "$d" ! -name .migrated
done
drop logs db/analyticsd ! -name 'config.sqlite*'
drop private preferences/Logging/com.apple.system.logging.plist
drop machine Keychains
drop machine preferences/SystemConfiguration/NetworkInterfaces.plist
drop machine containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache -name 'com.apple.MobileGestalt.plist'
drop machine db/prng.seed
drop temp mobile/tmp
bash "$H/../fullroot/steps.d/99-var-temp.sh" "$R"
echo "warm-clean: $total files removed"
