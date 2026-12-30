#!/bin/sh
# The framebuffer stand-in's swap record across iOS builds (drivers/display/sweetfb/hakios.sweetfb_rec.h, which the ios-27
# kernel's iokit/Kernel/arm/SweetFramebuffer.cpp takes through profiles/ios-27.copy) on this machine: tools/sweetfb_rec_test.c
# over synthetic records (sanitizers), then the same test with the records left unconverted, which must fail (a 24C69
# record read in 24B156's shape: swap 0, no layers, the black panel of phone 1's first 27.3 boot).
# usage: tools/sweetfb-rec-test.sh [seeds]
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweetfb_rec_test.c -o "$tmp/t"
"$tmp/t" "${1:-300}"
cc -O1 -g -Wall -Wextra -DSFR_TEST_SKIP tools/sweetfb_rec_test.c -o "$tmp/skip"
if timeout 60 "$tmp/skip" 20 > "$tmp/skip.out"; then echo "FAIL: unconverted 24C69 records passed"; exit 1; fi
grep -q 'build 3' "$tmp/skip.out" || { echo "FAIL: the unconverted run failed, but not on 24C69's records"; cat "$tmp/skip.out" | head; exit 1; }
! grep -qE 'build [012]:' "$tmp/skip.out" || { echo "FAIL: the unconverted run failed on a record the kernel already reads"; exit 1; }
echo "sweetfb-rec-test: unconverted, 24C69's records fail as on the phone (and only they)"
