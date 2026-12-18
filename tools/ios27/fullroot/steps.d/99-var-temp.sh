#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 99-var-temp.sh ROOT [undo] : empty the per-boot temp of /private/var that a root image should not carry, keeping each
# directory itself (owner, group and mode untouched). Last step on purpose: nothing after it writes into /private/var.
#
#   /private/var/dirs_cleaner/*      iOS's queue of per-user temp/cache trees (the two-letter DARWIN_USER_TEMP_DIR /
#                                    DARWIN_USER_CACHE_DIR directories confstr(_CS_DARWIN_USER_*_DIR) hands out) that the
#                                    system has set aside to delete. Nothing reads them; a process that needs its temp or
#                                    cache directory gets a new one. Stock iOS has no such directory in the OS image
#                                    (24B156's has none: the system makes it), so a missing one is left missing.
#   /private/var/folders/*/*/T/*     those per-user temp directories (T) themselves; their caches (C) and the per-user
#                                    directory (0) are kept, as a warm cache can matter at the first boot.
#   /private/var/tmp/*               /tmp. 24B156's OS image ships it empty (drwxrwxrwt); what is in it on a root is test
#                                    and log output (docs/ios27/LOGS.md: "take it out again before a root is shipped").
#
# A root built from the IPSW images has none of this (nothing has booted it), so in build-full-root.sh the step changes
# nothing. It matters on a root that HAS been booted: gate/channel/mkroot.sh derives every channel root from a base image
# pulled from a phone, and runs this step on it. Phone 1's root (Dec 2026, a 32 GiB HFS+ volume with ~956 MB free) held
# 7.3 GB in /private/var/dirs_cleaner, 278 directories dated 10-13 Dec 2026, from the boots of the base image.
#
# Logs what it removed (entries and KiB, per directory). Never follows a symbolic link: a link where one of these
# directories should be is left alone with a line saying so. Idempotent: a second run removes nothing.
#   CLEAN_VAR_TEMP=0   skip the step (the root keeps everything).
# undo: nothing to put back (what was removed was temp); says so and changes nothing.
set -euo pipefail
R=${1:?usage: 99-var-temp.sh ROOT [undo]}
[[ ${2:-} != undo ]] || { echo "99-var-temp: nothing to undo (removed temp is not kept)"; exit 0; }
[[ ${CLEAN_VAR_TEMP:-1} != 0 ]] || { echo "99-var-temp: off (CLEAN_VAR_TEMP=0)"; exit 0; }
[[ -d $R/private/var && ! -L $R/private && ! -L $R/private/var ]] || { echo "99-var-temp: $R has no /private/var directory" >&2; exit 1; }
V=$R/private/var
tot_n=0; tot_k=0

# empty DIR (a path under ROOT, for the log): remove everything in DIR, keep DIR
empty() {
	local d=$1 rel=${1#"$R"} n k
	if [[ -L $d ]]; then echo "99-var-temp: $rel is a symbolic link: left alone"; return 0; fi
	[[ -d $d ]] || return 0
	n=$(find "$d" -mindepth 1 2>/dev/null | wc -l | tr -d ' ')
	if [[ $n == 0 ]]; then return 0; fi
	k=$(du -sk "$d" | awk '{print $1}')
	find "$d" -mindepth 1 -maxdepth 1 -exec rm -rf {} +
	echo "99-var-temp: $rel: removed $n entries, $k KiB"
	tot_n=$((tot_n + n)); tot_k=$((tot_k + k))
}

empty "$V/dirs_cleaner"
if [[ -d $V/folders && ! -L $V/folders ]]; then
	while IFS= read -r -d '' t; do empty "$t"; done < <(find "$V/folders" -mindepth 3 -maxdepth 3 -type d -name T -print0)
fi
empty "$V/tmp"
echo "99-var-temp: removed $tot_n entries, $tot_k KiB ($(awk -v k="$tot_k" 'BEGIN {printf "%.2f", k / 1048576}') GiB)"
