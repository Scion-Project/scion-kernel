#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 41-timezone.sh ROOT [undo] : the root's time zone, /private/var/db/timezone/localtime -> /var/db/timezone/zoneinfo/$SCION_TZ
#   (default Europe/Dublin, the owner's zone; iOS's root comes with US/Pacific). The zone must be a file of the root's own
#   zoneinfo (/usr/share/zoneinfo.default, which /private/var/db/timezone/zoneinfo points to). The directory is read-only
#   (0555) on iOS: it is opened for the change and its mode put back. undo: back to US/Pacific. Idempotent.
#   Used by the full root build and by gate/channel/mkroot.sh (a channel root: the same zone on 27.2 and 27.3 roots).
set -euo pipefail
R=$1; Z=${SCION_TZ:-Europe/Dublin}; [[ ${2:-} == undo ]] && Z=US/Pacific
D=$R/private/var/db/timezone; WANT=/var/db/timezone/zoneinfo/$Z
[[ $Z =~ ^[A-Za-z_+-]+(/[A-Za-z0-9_+-]+)*$ ]] || { echo "41-timezone: not a zone name: $Z" >&2; exit 1; }
[[ -f $R/usr/share/zoneinfo.default/$Z ]] || { echo "41-timezone: $Z is not in the root's /usr/share/zoneinfo.default" >&2; exit 1; }
[[ -d $D ]] || { echo "41-timezone: no $D" >&2; exit 1; }
if [[ $(readlink "$D/localtime" 2>/dev/null) == "$WANT" ]]; then echo "41-timezone: already $Z"; exit 0; fi
m=$(stat -c %a "$D" 2>/dev/null || stat -f %Lp "$D")
chmod u+w "$D"; ln -sfn "$WANT" "$D/localtime"; chmod "$m" "$D"
chown -h 0:0 "$D/localtime" 2>/dev/null || true
[[ $(readlink "$D/localtime") == "$WANT" ]] || { echo "41-timezone: localtime is $(readlink "$D/localtime")" >&2; exit 1; }
echo "41-timezone: localtime -> $WANT"
