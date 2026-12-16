#!/bin/bash
# gate channel/mkroot.sh BASE.img OUT.img BUNDLE_DIR [VARLOCAL_DIR]: a channel root = an APFS clone of BASE (a root image
# pulled from a phone) with /System/Library/Extensions/StarbiteMetal.bundle's files replaced by BUNDLE_DIR's (already
# signed) and the files of VARLOCAL_DIR copied into /private/var/local (mtl2-env, mtl2-native-stay, ...). Each written
# file is read back. fsck_hfs -fn before and after. Run on the Mac mini (hdiutil); writes only OUT.img.
set -u; BASE=$1; OUT=$2; BD=$3; VL=${4:-}; MNT=$(mktemp -d)
[ -e "$OUT" ] && { echo "$OUT exists"; exit 1; }
fsck() { D=$(hdiutil attach -nomount -nobrowse -imagekey diskimage-class=CRawDiskImage "$1" | awk '{print $1}' | head -1); /sbin/fsck_hfs -fn $D > /dev/null 2>&1; r=$?; hdiutil detach $D >/dev/null 2>&1; echo $r; }
[ "$(fsck $BASE)" = 0 ] || { echo "BASE not clean (fsck_hfs -fn)"; exit 1; }
cp -c "$BASE" "$OUT"
hdiutil attach -owners off -nobrowse -imagekey diskimage-class=CRawDiskImage -mountpoint $MNT "$OUT" >/dev/null 2>&1 || { echo ATTACH-FAILED; exit 1; }
MB=$MNT/System/Library/Extensions/StarbiteMetal.bundle; rc=0
for f in $(cd $BD && find . -type f | sed 's#^\./##'); do mkdir -p "$(dirname "$MB/$f")"; cat "$BD/$f" > "$MB/$f"; cmp -s "$BD/$f" "$MB/$f" || { echo "READBACK $f"; rc=1; }; done
chmod 755 $MB/StarbiteMetal $MB/*.dylib 2>/dev/null
if [ -n "$VL" ]; then for f in $(ls $VL); do cat "$VL/$f" > "$MNT/private/var/local/$f"; cmp -s "$VL/$f" "$MNT/private/var/local/$f" || { echo "READBACK $f"; rc=1; }; done; fi
(cd $MB && shasum -a 256 StarbiteMetal libmali_metal.dylib _CodeSignature/CodeResources | cut -c1-16,64-)
echo "var/local: $(ls $MNT/private/var/local | tr '\n' ' ')"; echo "markers: $(ls -A $MNT/private/var/local/mtl2-native-refused 2>/dev/null | tr '\n' ' ')"
sync; hdiutil detach $MNT >/dev/null 2>&1 || hdiutil detach -force $MNT >/dev/null 2>&1; rmdir $MNT
[ "$(fsck $OUT)" = 0 ] || { echo "OUT not clean"; rc=1; }
[ $rc = 0 ] && echo "MKROOT-OK $OUT" || { echo MKROOT-FAILED; exit 1; }
