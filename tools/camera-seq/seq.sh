#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/camera-seq/seq.sh TREE OUT "BOOT-ARGS" [SECONDS]: builds the Galaxy S9 camera driver of the scion-kernel checkout TREE
# (every drivers/camera/exynos/**/hakios.exynos_camera*.c but the S9+'s, and hakios.ak737x.c) against tools/camera-seq's stub
# of XNU and its model, runs the scenario, writes the trace to OUT. arm64 build machines only (macOS or Linux).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
TREE=$1 OUT=$2 ARGS=$3 SECS=${4:-30}
CC=${CC:-cc}
B=$(mktemp -d "${TMPDIR:-/tmp}/camera-seq.XXXXXX")
trap 'rm -rf "$B"' EXIT
D=$TREE/drivers/camera/exynos
SRCS=$(find "$D" -name 'hakios.exynos_camera*.c' ! -name '*star2*'; find "$D" -name 'hakios.ak737x.c')
INCS=$(find "$D" -type d | sed 's/^/-I/')
mkdir -p "$B/stub/sys"
cp "$TREE/socs/exynos9810/include/hakios.exynos9810_mem.h" "$TREE/socs/exynos9810/include/hakios.exynos9810_soc.h" \
    "$TREE/userland/src/hakios.camera.h" "$B/stub/sys/"
for f in $SRCS "$HERE/seq_fake.c" "$HERE/seq_model.c" "$HERE/seq_main.c"; do
	$CC -c -O1 -g -std=gnu11 -w -fno-stack-protector -D_FORTIFY_SOURCE=0 -I"$B/stub" -I"$HERE/stub" -I"$HERE" -I"$TREE/drivers/core" \
	    -I"$TREE/drivers/soc/exynos" $INCS "$f" -o "$B/$(basename "$f" .c).o"
done
$CC -o "$B/seq" "$B"/*.o
"$B/seq" "$ARGS" "$SECS" > "$OUT"
