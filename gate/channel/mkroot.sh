#!/bin/bash
# gate channel/mkroot.sh BASE.img OUT.img BUNDLE_DIR [VARLOCAL_DIR [WARM_DIR]]: a channel root = an APFS clone of BASE
# (a root image pulled from a phone) with /System/Library/Extensions/StarbiteMetal.bundle's files replaced by BUNDLE_DIR's
# (already signed) and the files of VARLOCAL_DIR copied into /private/var/local (mtl2-env, mtl2-native-stay, ...).
# WARM_DIR (tools/ios27/metal2/mk-mali-metal-cache.sh's output from suite/walk.sh's journal, docs/ios27/NATIVE-METAL.md
# "The native shader cache") is added to backboardd's and SpringBoard's shader cache (/private/var/local/m2v-cache/u501/
# mali-metal, owner 501), only when its MANIFEST names this root's QuartzCore default.metallib and the bundle's
# libmali_metal.dylib (a cache from another compiler or library would be wrong, not just cold): without it the first
# Control Centre open compiles ~16 Liquid Glass pipelines, ~1 s each, on the render thread (ccfreeze-1217).
# First, BASE's leftover per-boot temp is emptied (tools/ios27/fullroot/steps.d/99-var-temp.sh: /private/var/dirs_cleaner,
# /private/var/folders/*/*/T, /private/var/tmp; each directory kept as it is): a base pulled from a phone carries what its
# boots left there, 7.3 GB in dirs_cleaner on the Dec 2026 base. The freed blocks are not rewritten: the push to a phone
# changes only the chunks that hold HFS's catalog, bitmap and journal.
# CLEAN_VAR_TEMP=0 keeps it all (a channel root that is BASE plus the files above, nothing less).
# A warm cache goes on only if its MANIFEST's "switches" (mk-mali-metal-cache.sh) are the root's own mtl2-env MM_* switches,
# as written here from VARLOCAL_DIR: the shader cache's entries are made under them (ch-27_3-b, 19 Dec 2026).
# The calendar's floor goes in (tools/ios27/fullroot/steps.d/42-clock.sh: scion-clockd and the time this root is built;
# ENABLE_CLOCK_FLOOR=0 leaves it out; docs/ios27/CLOCK.md).
# The time zone is set (tools/ios27/fullroot/steps.d/41-timezone.sh: SCION_TZ, default Europe/Dublin), and the root's
# /private/var/local/mtl2-env must hold every line of tools/ios27/fullroot/mtl2-env.required (after VARLOCAL_DIR's files):
# MTL2-ENV-MISSING otherwise, the root still written but the run failed.
# The cache fixes every root needs (Swift and audio timebase, CNTFRQ readers) are made sure of with channel/cachefix.sh:
# a base pulled from a phone may lack them, and a channel root must not inherit that.
# Each written file is read back. fsck_hfs -fn before and after. Run on the Mac mini (hdiutil); writes only OUT.img.
set -u; BASE=$1; OUT=$2; BD=$3; VL=${4:-}; WARM=${5:-}; MNT=$(mktemp -d)
[ -e "$OUT" ] && { echo "$OUT exists"; exit 1; }
fsck() { D=$(hdiutil attach -nomount -nobrowse -imagekey diskimage-class=CRawDiskImage "$1" | awk '{print $1}' | head -1); /sbin/fsck_hfs -fn $D > /dev/null 2>&1; r=$?; hdiutil detach $D >/dev/null 2>&1; echo $r; }
[ "$(fsck $BASE)" = 0 ] || { echo "BASE not clean (fsck_hfs -fn)"; exit 1; }
cp -c "$BASE" "$OUT"
hdiutil attach -owners off -nobrowse -imagekey diskimage-class=CRawDiskImage -mountpoint $MNT "$OUT" >/dev/null 2>&1 || { echo ATTACH-FAILED; exit 1; }
MB=$MNT/System/Library/Extensions/StarbiteMetal.bundle; rc=0
# a base that never booted makes every install of the channel root a first boot (about 20 minutes of all eight cores,
# docs/ios27/SPEED.md "The first boot of a root"): say so. A line only: the root is built and rc is unchanged.
bash "$(dirname "$0")/../../tools/ios27/fullroot/root-warmth.sh" $MNT | tail -1 | sed 's/^root-warmth: cold/COLD-BASE/'
CLEAN_VAR_TEMP=${CLEAN_VAR_TEMP:-1} bash "$(dirname "$0")/../../tools/ios27/fullroot/steps.d/99-var-temp.sh" $MNT || { echo "VAR-TEMP-FAILED"; rc=1; }
bash "$(dirname "$0")/cachefix.sh" $MNT || rc=1
# a base pulled from a phone (a warm base) carries that phone's native-Metal refusal markers and watchdog strikes: they
# were earned by the bundle it ran, and would send the same processes of every root cloned from it to metal2vulkan.
NR=$MNT/private/var/local/mtl2-native-refused
if [ -n "$(ls -A $NR 2>/dev/null)" ]; then echo "markers of the base cleared: $(ls -A $NR | tr '\n' ' ')"; rm -rf "$NR"/* "$NR"/.[!.]* 2>/dev/null; fi
for f in $(cd $BD && find . -type f | sed 's#^\./##'); do mkdir -p "$(dirname "$MB/$f")"; cat "$BD/$f" > "$MB/$f"; cmp -s "$BD/$f" "$MB/$f" || { echo "READBACK $f"; rc=1; }; done
chmod 755 $MB/StarbiteMetal $MB/*.dylib 2>/dev/null
if [ -n "$VL" ]; then for f in $(ls $VL); do cat "$VL/$f" > "$MNT/private/var/local/$f"; cmp -s "$VL/$f" "$MNT/private/var/local/$f" || { echo "READBACK $f"; rc=1; }; done; fi
FR="$(dirname "$0")/../../tools/ios27/fullroot"
bash "$FR/steps.d/41-timezone.sh" $MNT || { echo "TIMEZONE-FAILED"; rc=1; }      # the owner's zone (SCION_TZ, default Europe/Dublin)
OWN_755=(/private/var/db/timezone/localtime)
OWN_644=()
# the calendar's floor (42-clock.sh: scion-clockd and the time this root is built), so a boot does not start at the BOOT
# image's sweetepoch=. ENABLE_CLOCK_FLOOR=0 leaves it out. Its own failure does not fail the root: it undoes itself.
bash "$FR/steps.d/42-clock.sh" $MNT || { echo "CLOCK-FLOOR-FAILED"; rc=1; }
for p in /usr/libexec/scion-clockd /private/var/db/scion-clock; do [ -e "$MNT$p" ] && OWN_755+=("$p"); done
for p in /usr/local/share/scion/clock-build /System/Library/LaunchDaemons/org.scion.clockd.plist; do
 [ -e "$MNT$p" ] && OWN_644+=("$p")
done
[ "${ENABLE_APPLE_SERVICES:-1}" = 0 ] && [ "${ENABLE_CLOCK_FLOOR:-1}" != 0 ] && OWN_644+=(/System/Library/xpc/launchd.plist)   # else named below
if [ "${ENABLE_APPLE_SERVICES:-1}" != 0 ]; then
 for step in 75-corefp-helper.sh 76-apple-compat-suites.sh 87-apple-auth.sh 88-appstore.sh 89-appsync.sh; do
  bash "$FR/steps.d/$step" $MNT || { echo "APPLE-SERVICES-FAILED $step"; rc=1; }
 done
 for p in \
  /usr/libexec/unixnu-anisetted /usr/libexec/scion-fairplayd /usr/libexec/unixnu-corefp-helper \
  /usr/libexec/unixnu-appinst /usr/local/bin/scion-apple-check \
  /private/var/db/scion-sapd /private/var/db/scion-sapd/sapd-ios \
  /private/var/db/unixnu-auth /private/var/db/unixnu-auth/adi \
  /private/var/db/unixnu-corefp /private/var/db/unixnu-corefp/lib \
  /usr/lib/libunixnu_ios_auth_compat.dylib /usr/lib/libscion_mescal.dylib \
  /usr/lib/libscion_store.dylib /usr/lib/libscion_fairplay.dylib /usr/lib/libscion_mad.dylib \
  /usr/lib/UniXNUAppSync.dylib /usr/lib/libunixnu-ldid.dylib \
  /usr/lib/libunixnu_ids_compat.dylib /usr/lib/libunixnu_airdrop_compat.dylib \
  /usr/lib/libunixnu_music_bridge.dylib; do
  [ -e "$MNT$p" ] && OWN_755+=("$p")
 done
 for p in \
  /System/Library/LaunchDaemons/org.unixnu.anisetted.plist \
  /System/Library/LaunchDaemons/org.scion.fairplayd.plist \
  /System/Library/LaunchDaemons/org.scion.sapd.plist \
  /System/Library/LaunchDaemons/org.unixnu.corefp-helper.plist \
  /System/Library/xpc/launchd.plist; do
  [ -e "$MNT$p" ] && OWN_644+=("$p")
 done
fi
bash "$FR/mtl2-env-check.sh" $MNT/private/var/local/mtl2-env || { echo "MTL2-ENV-MISSING: put the lines in VARLOCAL_DIR's mtl2-env ($FR/mtl2-env.required)"; rc=1; }
if [ -n "$WARM" ]; then
 q=$(awk '/^quartzcore/{print $2}' "$WARM/MANIFEST"); mm=$(awk '/^mali_metal/{print $2}' "$WARM/MANIFEST")
 qr=$(shasum -a 256 "$MNT/System/Library/Frameworks/QuartzCore.framework/default.metallib" | cut -c1-64); mr=$(shasum -a 256 "$MB/libmali_metal.dylib" | cut -c1-64)
 sw=$(sed -n 's/^switches //p' "$WARM/MANIFEST"); swr=$(grep -E '^MM_[A-Z0-9_]+=[^ ]*$' "$MNT/private/var/local/mtl2-env" 2>/dev/null | grep -v '^MM_PIPELINES_' | sort | paste -sd' ' -)
 if [ "$q" != "$qr" ] || [ "$mm" != "$mr" ]; then echo "WARM-MISMATCH: MANIFEST quartzcore $q mali_metal $mm, root $qr bundle $mr"; rc=1
 elif [ "$sw" != "${swr:-none}" ]; then echo "WARM-SWITCHES: the cache was made with '${sw:-(no switches line: an older cache)}', the root's mtl2-env has '${swr:-none}' (make it with MM_CACHE_ROOT on this root)"; rc=1
 else WD=$MNT/private/var/local/m2v-cache/u501/mali-metal; mkdir -p "$WD"; n0=$(ls "$WD" | wc -l); w=0
  for f in $(cd "$WARM" && ls | grep '\.bin$'); do cat "$WARM/$f" > "$WD/$f"; cmp -s "$WARM/$f" "$WD/$f" || { echo "READBACK warm $f"; rc=1; }; w=$((w+1)); done
  FD=$MNT/private/var/local/m2v-cache/u501/mali-metal-fn; wf=0   # the specialized functions' store (the cache's fn/, if it has one)
  if [ -d "$WARM/fn" ]; then mkdir -p "$FD"; for f in $(cd "$WARM/fn" && ls | grep '\.fn$'); do cat "$WARM/fn/$f" > "$FD/$f"; wf=$((wf+1)); done
   chmod 755 "$FD"; find "$FD" -maxdepth 1 -name "*.fn" -type f -exec chmod 644 {} +; fi
  chown -R 501:501 "$MNT/private/var/local/m2v-cache/u501" 2>/dev/null; chmod 755 "$WD"; find "$WD" -maxdepth 1 -name "*.bin" -type f -exec chmod 644 {} +
  echo "warm: $w entries written into u501/mali-metal ($n0 there before, $(ls "$WD" | wc -l) now), $wf functions into u501/mali-metal-fn"; fi
fi
(cd $MB && shasum -a 256 StarbiteMetal libmali_metal.dylib _CodeSignature/CodeResources | cut -c1-16,64-)
echo "var/local: $(ls $MNT/private/var/local | tr '\n' ' ')"; echo "markers: $(ls -A $MNT/private/var/local/mtl2-native-refused 2>/dev/null | tr '\n' ' ')"
sync; hdiutil detach $MNT >/dev/null 2>&1 || hdiutil detach -force $MNT >/dev/null 2>&1; rmdir $MNT
# the attach is owners-off, so new files are the builder's (501:20 on the mini): root's, as iOS/launchd require
python3 "$(dirname "$0")/../../tools/ios27/s9/hfs-own.py" "$OUT" --set 0:0:755 "${OWN_755[@]}" || { echo "ROOT-OWNER-755-FAILED"; rc=1; }
if [ ${#OWN_644[@]} -gt 0 ]; then
 python3 "$(dirname "$0")/../../tools/ios27/s9/hfs-own.py" "$OUT" --set 0:0:644 "${OWN_644[@]}" || { echo "ROOT-OWNER-644-FAILED"; rc=1; }
fi
[ "$(fsck $OUT)" = 0 ] || { echo "OUT not clean"; rc=1; }
[ $rc = 0 ] && echo "MKROOT-OK $OUT" || { echo MKROOT-FAILED; exit 1; }
