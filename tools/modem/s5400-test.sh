#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's modem driver, whole, on this machine (drivers/modem/s5400: its seven files as they stand): built with a made-up
# phone (tools/modem/s5400/phone.c: pads, power, the PCIe port, storage with real file systems) and a made-up modem
# (tools/modem/s5400/modem.c: its ROM, boot loader and main image as docs/pixel10-modem.md describes them) under the address and
# undefined-behaviour sanitizers, and run from every s5400=N to a modem that is served, through every refusal and a crash
# (tools/modem/s5400/driver.c). Then the same with one mistake in each copy: every one has to fail, or the test would not have
# caught that mistake. Every byte of the "phone's own" is made up. It proves the driver's order, bounds and refusals; whether a
# real modem answers like this one, only a phone can say.
# usage: tools/modem/s5400-test.sh [right]
set -e
cd "$(dirname "$0")/../.."
top=$(pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
command -v mkfs.ext4 >/dev/null || PATH=$PATH:/sbin:/usr/sbin
(cd "$tmp" && python3 "$top/tools/modem/s5400/phone.py" "$top/tools/modem/f2fsro.xz.b64" && mkfs.ext4 -q -F -b 4096 -O ^has_journal -d tree modem.img 4M)
for h in kern/clock.h kern/kalloc.h kern/startup.h kern/thread.h kern/thread_call.h libkern/zlib.h mach/vm_param.h machine/machine_routines.h \
    net/kpi_interface.h pexpert/pexpert.h sys/errno.h sys/hakios.log.h sys/hakios.physmap.h sys/hakios.xnu.h sys/systm.h hakios.lga_board.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "kernel.h"' > "$tmp/kernel/$h"
done
mkdir "$tmp/right"
cp drivers/modem/s5400/* drivers/modem/sipc/*.h drivers/modem/hakios.ext4ro.h drivers/modem/hakios.f2fsro.h "$tmp/right/"
SEARCH="-I drivers/soc/lga/cpm -I drivers/soc/lga/gpio -I drivers/soc/lga/board -I drivers/soc/lga/pcie -I drivers/soc/pci -I drivers/storage/super"
export ASAN_OPTIONS=detect_leaks=0
build() {       # build <directory of the files> <output> <more>
	cc -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers -Wno-format -Wno-unused-function $3 -D_GNU_SOURCE -fsanitize=address,undefined \
	    -fno-sanitize-recover=all -I "$tmp/kernel" -I "$1" $SEARCH -I tools/modem/s5400 "$1"/*.c tools/modem/s5400/driver.c \
	    tools/modem/s5400/phone.c tools/modem/s5400/modem.c -lz -o "$2"
}
build "$tmp/right" "$tmp/test"
(cd "$tmp" && ./test)
[ "$1" = right ] && exit 0
