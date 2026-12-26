#!/bin/bash
# SPDX-License-Identifier: MIT-0
# build-root.sh OUT.img : iOS 27's root for the Pixel 10, made on a Mac without root rights (docs/ios27/PIXEL10.md, "The iOS 27 root").
# fullroot/build-full-root.sh wants sudo; this makes the same root as an ordinary user: the volume is mounted with owners off, the steps
# run, and hfs-sync-owners.py then writes the owners and modes of Apple's images (and of our own files) into the volume's catalogue.
#   OS_DMG SYS_DMG APP_DMG   the three images of the iPhone 14 Pro's IPSW (raw APFS). Your own copy; nothing made from them is ever public
#   IOS27_BUILD              their build, e.g. 24C69
#   TUNE                     the private directory's tune script (setup marked done, containers' skeleton)
#   BASE_IMG=IMG             start from an image this script or its forerunner made (a clone: no copy, no 22 GB): only the steps run again,
#                            each of them changes only what is not as it wants. It may have run: what iOS made in it keeps its owner. Without it: staged new, needs 26 GB
#   KEEP=1                   leave the work directory. WORK=DIR (default OUT.work)
#   and the steps' own switches: ENABLE_BT, ENABLE_WIFI, ENABLE_CAMERA, ENABLE_THERMALD, ENABLE_PVR_METAL, ENABLE_PVR_ASK, ENABLE_SILEO, TIMEBASE_HZ
# Steps left out: fullroot/lists/skip-frankel.list; 30-overlay and 60/61 (package managers) only with their inputs (WITH_OVERLAY=1,
# ENABLE_SILEO=1). At the end: the offline checks on the finished image, owners on, fsck_hfs, and OUT.inject, the libraries for sweetinject=.
set -euo pipefail
OUT=${1:?usage: build-root.sh OUT.img}; H=$(cd "$(dirname "$0")" && pwd); FR=$H/../fullroot
: "${OS_DMG:?}" "${SYS_DMG:?}" "${APP_DMG:?}" "${IOS27_BUILD:?}"
[[ $(uname) == Darwin ]] || { echo "build-root.sh: a Mac only" >&2; exit 2; }
[[ ! -e $OUT ]] || { echo "build-root.sh: $OUT is there already" >&2; exit 1; }
W=${WORK:-$OUT.work}; mkdir -p "$W"/{bin,py} "$W"/mnt/{os,os2,sys,app,root}; W=$(cd "$W" && pwd -P); M=$W/mnt
export PY=${PY:-python3} DEVICE=frankel SCION_ARCH=arm64e SCION_PAGE_SIZE=16384 IOS27_BUILD
export IOS27_PRIVATE=${IOS27_PRIVATE:-$FR/private} FEATURE_BUILD_DIR=$W/features STRICT=${STRICT:-1}
log() { echo "== $* $(date -u +%T)"; }
# the steps' chown and install -o/-g: an ordinary user cannot, and the owners are written at the end
printf '#!/bin/sh\n/usr/sbin/chown "$@" 2>/dev/null || true\n' > "$W/bin/chown"
cat > "$W/bin/install" <<'S'
#!/bin/bash
a=(); while (($#)); do case $1 in -o|-g) shift;; *) a+=("$1");; esac; shift; done; exec /usr/bin/install "${a[@]}"
S
cat > "$W/py/sitecustomize.py" <<'S'
import os
_chown = os.chown
def chown(*a, **k):
    try: return _chown(*a, **k)
    except PermissionError: return None
os.chown = chown
S
chmod +x "$W"/bin/*; export PATH=$W/bin:$PATH PYTHONPATH=$W/py

att() { hdiutil attach -readonly -nobrowse -owners "$1" -imagekey diskimage-class=CRawDiskImage -mountpoint "$M/$3" "$2" >/dev/null; }
mounted() { local all; all=$(mount); [[ $all == *" on $M/$1 ("* ]]; }      # not "mount | grep -q": pipefail and grep's early end say no at random
det() { local m; for m in root os2 os sys app; do ! mounted $m || hdiutil detach "$M/$m" >/dev/null 2>&1 || hdiutil detach -force "$M/$m" >/dev/null 2>&1 || true; done; }
det; trap det EXIT
# clones of the three: an image somebody else has attached cannot be attached again. The OS image twice: with owners (to read them)
# and without (to read every file)
for i in "os:$OS_DMG" "os-noown:$OS_DMG" "sys:$SYS_DMG" "app:$APP_DMG"; do [[ -f $W/${i%%:*}.dmg ]] || cp -c "${i#*:}" "$W/${i%%:*}.dmg"; done
att off "$W/os-noown.dmg" os2
free() { df -g "$W" | awk 'NR==2 {print $4}'; }

if [[ -n ${BASE_IMG:-} ]]; then
	(( $(free) >= ${MIN_FREE_GB:-4} )) || { echo "build-root.sh: $(free) GB free, too little" >&2; exit 1; }
	log "a clone of $BASE_IMG"; cp -c "$BASE_IMG" "$OUT"
	hdiutil attach -nobrowse -owners off -imagekey diskimage-class=CRawDiskImage -mountpoint "$M/root" "$OUT" >/dev/null
else
	(( $(free) >= ${MIN_FREE_GB:-26} )) || { echo "build-root.sh: $(free) GB free, 26 needed (BASE_IMG=... needs none)" >&2; exit 1; }
	: "${TUNE:?}"; att off "$W/sys.dmg" sys; att off "$W/app.dmg" app
	bash "$H/stage-root.sh" "$OUT" "$M" "$TUNE" "$IOS27_BUILD"
fi
T=$M/root
for s in "$FR"/steps.d/[0-9][0-9]-*.sh; do
	n=$(basename "$s"); why=
	! grep -qx "$n" "$FR/lists/skip-frankel.list" || why="made for the S9's own hardware (skip-frankel.list)"
	case $n in
	30-overlay.sh) [[ ${WITH_OVERLAY:-0} == 1 ]] || why="no overlay for the Pixel (WITH_OVERLAY=1)" ;;
	60-sileo.sh|61-zebra.sh) [[ ${ENABLE_SILEO:-0} == 1 ]] || why="the package managers are off (ENABLE_SILEO=1)" ;;
	esac
	if [[ -n $why ]]; then echo "-- $n left out: $why"; continue; fi
	log "$n"; OS_MNT=$M/os2 bash "$s" "$T"
done
bash "$FR/inject-record.sh" "$T" "$OUT.inject"
sync; df -h "$T" | tail -1; hdiutil detach "$T" >/dev/null

log "owners"
det; att on "$W/os.dmg" os; att off "$W/os-noown.dmg" os2; att on "$W/sys.dmg" sys; att on "$W/app.dmg" app
BASE_IMG=${BASE_IMG:-} OS_SHADOW=$M/os2 "$PY" "$H/hfs-sync-owners.py" "$OUT" "$M/os" "$M/sys" "$M/app"
det
log "checks"
hdiutil attach -readonly -nobrowse -owners on -imagekey diskimage-class=CRawDiskImage -mountpoint "$M/root" "$OUT" >/dev/null
rc=0; bash "$FR/check-root.sh" "$T" | tee "$OUT.check" || rc=1; hdiutil detach "$T" >/dev/null
D=$(hdiutil attach -nomount -nobrowse -imagekey diskimage-class=CRawDiskImage "$OUT" | awk 'NR==1 {print $1}')
fsck_hfs -fn "/dev/r${D#/dev/}" 2>&1 | tail -3 | tee -a "$OUT.check"; hdiutil detach "$D" >/dev/null
grep -q 'appears to be OK' "$OUT.check" || rc=1
[[ -n ${KEEP:-} ]] || { det; rm -rf "$W"; }
echo "ROOT-DONE $OUT (offline checks $([[ $rc == 0 ]] && echo passed || echo FAILED))"; exit $rc
