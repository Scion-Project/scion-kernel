#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The file side of the USB drop volume on this machine, under the address and undefined-behaviour sanitizers: a folder laid out on
# the volume and what a computer changes brought back (userland/src/usbdrop_share.h, fatdrop.h), and .ipa files taken apart
# (ipazip.h), whole, hostile and damaged; and bundles deleted (tree_at.h). The computer's part is played by mtools and dosfstools,
# with zlib's header; skips, saying so, where one of them is missing. (The kernel's half: tools/usb-msc-test.sh.)
# usage: tools/usbdrop-test.sh
set -e
cd "$(dirname "$0")/.."
PATH=$PATH:/usr/sbin:/sbin
for t in mtools fsck.fat python3; do
	command -v $t > /dev/null || { echo "usbdrop-test: SKIPPED: no $t (packages mtools, dosfstools)"; exit 0; }
done
echo '#include <zlib.h>' | cc -E - > /dev/null 2>&1 || { echo "usbdrop-test: SKIPPED: no zlib.h (package zlib1g-dev)"; exit 0; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for t in fatdrop_test usbdrop_share_test ipazip_test; do
	lib=; [ $t = ipazip_test ] && lib=-lz
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $CFLAGS tools/$t.c -o "$tmp/$t" $LDFLAGS $lib
done
cc -O1 -g -Wall -Wextra tools/usb_msc_test.c -o "$tmp/usb_msc_test"
python3 tools/usbdrop_test.py "$tmp"
