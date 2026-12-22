#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The BCM4383, the Pixel 10's Wi-Fi chip, as brcmfmac is taught it: its RAM through a window of its PCI BAR
# (wifi/lx/brcmfmac/lx_tcm_window.h), its identity and the vendor's names for its files (drivers/wifi/brcmfmac/hakios.bcm4383.h), on
# this machine: tools/bcm4383_test.c built against them under the address and undefined-behaviour sanitizers. Then the same
# test against copies of the headers with one mistake in each: every one has to fail, or the test would not have caught it.
# usage: tools/bcm4383-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <-I of the headers> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $1 tools/bcm4383_test.c -o "$2"
}
HEADERS="wifi/lx/brcmfmac/lx_tcm_window.h drivers/wifi/brcmfmac/hakios.bcm4383.h"
include=
for h in $HEADERS; do include="$include -I $(dirname "$h")"; done
build "$include" "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp $HEADERS "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("bcm4383-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "-Wno-unused-parameter -Wno-unused-variable -I $tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "bcm4383-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "bcm4383-test: caught: $4"
}
W=lx_tcm_window.h
F=hakios.bcm4383.h
mistake $W '#define LX_TCM_WINDOW_REG	0x84' '#define LX_TCM_WINDOW_REG	0x80' "the other BAR's window register"
mistake $W '(size & (size - 1)) == 0' '(size & (size - 1)) != size' 'a BAR of any size taken'
mistake $W 'size >= 0x1000 &&' 'size >= 0x100 &&' 'a BAR smaller than a page taken'
mistake $W 'return (address & ~(unsigned)(size - 1));' 'return (address & ~(unsigned)(size - size));' 'the window started at the address itself'
mistake $W 'return (address & ~(unsigned)(size - 1));' 'return (address & ~(size != 0 ? 0x3fffffu : 0u));' 'every BAR taken to be 4 MB'
mistake $W 'size - (address & (size - 1))' 'size' 'a copy run past the edge of the window'
mistake $W 'length < left ? length : (unsigned)left' 'length' 'the edge of the window forgotten'
mistake $F '#define BCM4383_PCI_DEVICE      0x4449' '#define BCM4383_PCI_DEVICE      0x4433' "a sister chip's PCI ID"
mistake $F 'vendor == BCM4383_PCI_VENDOR && device' 'vendor != 0 && device' "another maker's chip taken"
mistake $F '"fw_bcmdhd.bin_4383_a3"' '"fw_bcmdhd.map_4383_a3"' "the firmware's symbol map given as the firmware"
mistake $F '"bcmdhd.cal_4383_a3"' '"bcmdhd.cal"' 'the NVRAM under a name that is not there'
mistake $F '#define BCM4383_NAME            "brcmfmac4383a3-pcie."' '#define BCM4383_NAME            "brcmfmac4383"' "another revision given a3's files"
mistake $F 'if (*a == 0 && *b == 0) {' 'if (*a == 0) {' 'a name that only begins like a known one'
mistake $F 'last = p + 1;' 'last = p;' 'the directory left on the name'
mistake $F 'size >= bcm4383_files[file].least && ' '' 'a file cut short taken'
mistake $F ' && size <= bcm4383_files[file].most' '' "a firmware larger than the chip's RAM taken"
mistake $F '512u << 10, true },        /* what the law' '512u << 10, false },        /* what the law' 'the chip started without the law of the land'
mistake $F 'file >= 0 && file < BCM4383_FILES &&' 'file < BCM4383_FILES &&' 'no file at all looked up'
echo "bcm4383-test: all $n mistakes caught"
