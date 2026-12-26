#!/bin/bash
# SPDX-License-Identifier: MIT-0
# warm-root.sh COLD.img OUT.img KERNEL [boot-args...] : the Pixel's iOS 27 root, already started once (docs/ios27/PIXEL10.md, "A root that
# was already started"). COLD.img is build-root.sh's; OUT.img is a clone of it that ran in QEMU until iOS had made its databases, icons and
# posters, then cleaned (warm-clean.sh) and checked. A Mac, an ordinary user, about an hour on an M4. COLD.img is only read.
#   SCION=DIR        the checkout with the loader and the shim built (socs/lga, xnuloader). Default: this one
#   ROOT_IMG=IMG     the small first root (userland/root.apfs) the kernel starts from. INJECT=FILE: COLD.img.inject, if it is not beside it
#   WARM_EVERY=300 WARM_MAX=5400   the disk is looked at every so many seconds; a run longer than MAX has failed
#   WARM_LABELS=20   names under the Home Screen's icons that SpringBoard must have drawn into its cache: it draws them last
#   WARM_CPUS=8      processors iOS gets. On a Mac that has other work, 3 are faster: they wait for one another less
#   WARM_GROW=50     MB more in /private/var since the look before: above that iOS is still at work it does once. Untouched it writes about 45
# It is over when a copy of the disk has those and the posters (the wallpapers of the Lock and Home Screens, 1100 to 1400 files), and hardly
# more posters and data than at the look before.
# The kernel needs ufs_native=4 (writing) and the tablet. A run that did not get there leaves OUT.img.run (log, pictures) and no OUT.img.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); TOP=$(cd "$H/../../.." && pwd); FR=$TOP/tools/ios27/fullroot
COLD=${1:?usage: warm-root.sh COLD.img OUT.img KERNEL [boot-args...]}; OUT=${2:?no OUT.img}; KERNEL=${3:?no KERNEL}; shift 3
SCION=${SCION:-$TOP}; ROOT_IMG=${ROOT_IMG:-$SCION/userland/root.apfs}; INJECT=${INJECT:-$COLD.inject}
EVERY=${WARM_EVERY:-300} MAX=${WARM_MAX:-5400} LABELS=${WARM_LABELS:-20} GROW=${WARM_GROW:-50}
[[ $(uname) == Darwin ]] || { echo "warm-root: a Mac only" >&2; exit 2; }
[[ ! -e $OUT ]] || { echo "warm-root: $OUT is there already" >&2; exit 1; }
for f in "$COLD" "$KERNEL" "$ROOT_IMG" "$SCION/socs/lga/shim/qemu-test.sh"; do [[ -f $f ]] || { echo "warm-root: no $f" >&2; exit 1; }; done
W=$OUT.run; rm -rf "$W"; mkdir -p "$W/mnt"; W=$(cd "$W" && pwd -P); IMG=$W/root.img; M=$W/mnt
KERNEL=$(cd "$(dirname "$KERNEL")" && pwd)/$(basename "$KERNEL"); ROOT_IMG=$(cd "$(dirname "$ROOT_IMG")" && pwd)/$(basename "$ROOT_IMG")
log() { echo "== $* $(date -u +%T)"; }
att() { hdiutil attach -nobrowse -imagekey diskimage-class=CRawDiskImage "$@"; }
# fsck IMG OPTION : fsck_hfs's last lines. An image that was not detached cleanly is not attached again before -fy
fsck() { local d; d=$(att -nomount "$1" | awk 'NR == 1 {print $1}'); fsck_hfs "$2" "/dev/r${d#/dev/}" 2>&1 | tail -3; hdiutil detach "$d" >/dev/null; }
# made ROOT : how many icon names and poster files iOS has made in it, and the MB of its data without the log
made() {
	local l=$1/private/var/mobile/Library
	echo "$(find "$l"/Caches/MappedImageCache/com.apple.springboard-* -type f 2>/dev/null | wc -l | tr -d ' ')" \
		"$(find "$l/Application Support/PRBPosterExtensionDataStore" -type f 2>/dev/null | wc -l | tr -d ' ')" \
		"$(du -sk -I diagnostics "$1/private/var" 2>/dev/null | awk '{print int($1 / 1024)}')"
}
# look : the same of the disk that is in use, read from a copy. Mounted for writing: a journal iOS had open keeps macOS from a read-only mount
look() {
	local n=1; rm -f "$W/look.img"
	if cp -c "$IMG" "$W/look.img" && fsck "$W/look.img" -fy >/dev/null && att -owners off -mountpoint "$M" "$W/look.img" >/dev/null; then
		made "$M"; n=0; hdiutil detach "$M" >/dev/null
	fi
	rm -f "$W/look.img"; return $n
}
stop() { [[ ! -S $W/mon ]] || echo quit | nc -U -w 2 "$W/mon" >/dev/null 2>&1 || true; }
trap 'stop; hdiutil detach "$M" >/dev/null 2>&1 || true' EXIT

log "the disk: a partition table around a clone of $COLD"
cp -c "$COLD" "$IMG"; mib=$(($(stat -f %z "$IMG") >> 20))
python3 "$TOP/tools/mkgpt.py" "$W/gpt" super:16 metadata:4 userdata:16 "ios:$mib" >/dev/null
dd if="$W/gpt" of="$W/head" bs=1m count=37 2>/dev/null; dd if="$W/gpt" of="$W/tail" bs=1m skip=$((37 + mib)) 2>/dev/null; rm "$W/gpt"
cat > "$W/disk.vmdk" <<S
# Disk DescriptorFile
version=1
CID=fffffffe
parentCID=ffffffff
createType="twoGbMaxExtentFlat"
RW $((37 * 2048)) FLAT "head" 0
RW $((mib * 2048)) FLAT "root.img" 0
RW $(($(stat -f %z "$W/tail") / 512)) FLAT "tail" 0
ddb.virtualHWVersion = "4"
ddb.geometry.cylinders = "16383"
ddb.geometry.heads = "16"
ddb.geometry.sectors = "63"
ddb.adapterType = "ide"
S

log "the first start in QEMU, at most $MAX seconds"
# RAM where the display controller would be, with one layer on (qemu/run-lga-ufs.sh says which registers)
FB=0x80000000 DPU=0x90000000; extra="-drive file=$W/disk.vmdk,if=none,id=lu0,format=vmdk,cache=unsafe"
extra+=" -device ufs,id=ufs0 -device ufs-lu,drive=lu0,bus=ufs0,lun=0 -global virtio-mmio.force-legacy=false"
extra+=" -device virtio-tablet-device -device virtio-keyboard-device -qmp unix:$W/qmp,server=on,wait=off"
for r in 0x20:0x9400 0xb6008:2 0x1802c:$FB 0x18044:4320 0x1805c:$((1080 | 2424 << 16)) 0x18088:1; do
	extra+=$(printf -- ' -device loader,addr=%#x,data=%#x,data-len=4' $((DPU + ${r%:*})) "${r#*:}")
done
inject=; [[ ! -f $INJECT ]] || inject=$(awk '!/^#/ && NF > 1 {l = $1; for (i = 2; i <= NF; i++) l = l "," $i; s = s (s ? ";" : "") l} END {print s}' "$INJECT")
(cd "$SCION" && KERNEL=$KERNEL ROOT_IMG=$ROOT_IMG OUT=$W QEMU_CPU=${QEMU_CPU:-cortex-a710,cntfrq=38400000} QEMU_SMP=8 QEMU_MEM=8G \
	QEMU_MONITOR=$W/mon QEMU_EXTRA=$extra SHIM_ARGS="scion.fb=$FB,1080,2424,4320" exec nice -n 5 bash socs/lga/shim/qemu-test.sh "$MAX" \
	adt_layer=s9 wdt=-1 debug=0x8 ufs_native=4 ufs_native_soc=lga-qemu ufs_native_step=5 rd=ufsroot0 virtio_input=1 lga_dpu=$DPU \
	"cpus=${WARM_CPUS:-8}" ufs_root=ios ufs_native_allow=ios rootrw=1 "sweetepoch=$(date +%s)" ${inject:+"sweetinject=$inject"} "$@") > "$W/log" 2>&1 &
run=$!
t0=$(date +%s) next=$EVERY names=0 posters=0 mb=0 ready=
while [[ -z $ready ]] && kill -0 $run 2>/dev/null; do
	sleep 30
	# up from the bottom edge opens the Lock Screen. On the Home Screen it opens the app switcher: there a tap on the status bar, which does
	# nothing but keep the display on
	if (( names > 0 )); then touch="tap 0.5 0.02"; else touch="swipe 0.5 0.995 0.5 0.4"; fi
	QEMU_QMP=$W/qmp python3 "$TOP/qemu/touch.py" $touch >/dev/null 2>&1 || true
	at=$(($(date +%s) - t0)); (( at >= next )) || continue
	next=$((at + EVERY)); lastposters=$posters lastmb=$mb
	now=$(look) || { echo "   after $at s: a copy that could not be read"; continue; }
	read -r names posters mb <<< "$now"; echo "   after $at s: $names icon names, $posters poster files, $mb MB"
	if (( names >= LABELS && posters > 0 && (posters - lastposters) * 50 <= posters && mb - lastmb <= GROW )); then ready=1; fi
done
python3 "$TOP/qemu/fbshot.py" "$W/mon" "$W/last.png" $FB 1080 2424 4320 || true
[[ -n $ready ]] || { echo "warm-root: not ready after $(($(date +%s) - t0)) seconds: $W/log, $W/last.png" >&2; exit 1; }
log "ready after $(($(date +%s) - t0)) seconds"
sleep 60      # the file system writes back what it holds every 30 seconds
stop; wait $run || true

log "the file system"      # its journal is played back by the mount below: until then -fn reads the old state. The last check is at the end
fsck "$IMG" -fy
log "cleaning"
att -owners off -mountpoint "$M" "$IMG" >/dev/null
bash "$H/warm-clean.sh" "$M"
bash "$FR/root-warmth.sh" "$M"
echo "icon names, poster files, MB: $(made "$M")"
hdiutil detach "$M" >/dev/null
log "checks"
att -readonly -owners on -mountpoint "$M" "$IMG" >/dev/null
rc=0; DEVICE=frankel SCION_ARCH=arm64e bash "$FR/check-root.sh" "$M" > "$OUT.check" || rc=1; hdiutil detach "$M" >/dev/null
grep '^FAIL' "$OUT.check" || true
fsck "$IMG" -fn | tee -a "$OUT.check"; grep -q 'appears to be OK' "$OUT.check" || rc=1
mv "$IMG" "$OUT"; [[ ! -f $INJECT ]] || cp "$INJECT" "$OUT.inject"
[[ $rc != 0 || -n ${KEEP:-} ]] || rm -rf "$W"
echo "WARM-ROOT-DONE $OUT (offline checks $([[ $rc == 0 ]] && echo passed || echo FAILED))"; exit $rc
