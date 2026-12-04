#!/usr/bin/env bash
# SPDX-License-Identifier: MIT-0
# Firmware-free QEMU smoke test for the Frankel UFSHCI path.
# Uses a synthetic 64 MiB UFS logical unit, read-only on the host and in XNU.
# No iOS system image, IPSW, physical phone, or storage write is involved.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
TOP=$(cd "$HERE/.." && pwd)
SECS=${1:-60}
OUT=${OUT:-$TOP/out-frankel-ufs-smoke}
DISK=$OUT/ufs-lun0.img

mkdir -p "$OUT"
truncate -s 64M "$DISK"

export KERNEL=${KERNEL:-$TOP/hakios-kernel}
export ROOT_IMG=${ROOT_IMG:-$TOP/userland/hello}
export QEMU_CPU=${QEMU_CPU:-max}
export QEMU_MEM=${QEMU_MEM:-4G}
export QEMU_SMP=${QEMU_SMP:-8}
export OUT
export QEMU_EXTRA="-drive file=$DISK,if=none,id=lu0,format=raw,readonly=on -device ufs,id=ufs0 -device ufs-lu,drive=lu0,bus=ufs0,lun=0"

exec "$TOP/socs/lga/shim/qemu-test.sh" "$SECS" \
    cpus=8 bootcpu=2 hello_wait=90 \
    ufs_native=4 ufs_native_soc=lga-qemu ufs_native_ro=1 ufs_native_step=4
