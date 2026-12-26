#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's Bluetooth (drivers/bluetooth/lga: hakios.lga_bt.c, hakios.lga_bt_hw.c, hakios.lga_bt_phone.c, hakios.lga_bt_plan.h),
# with the half it shares with every phone (drivers/bluetooth/bcm), on this machine: the files as they stand, built with
# tools/lga_bt_test.c under the address and undefined-behaviour sanitizers and run on a made-up phone, from lga_bt=N to a chip
# iOS may have, and through every failure on the way. Then the same with one mistake in each copy: every one has to fail, or the
# test would not have caught that mistake.
# usage: tools/lga-bt-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
FILES="hakios.lga_bt.c hakios.lga_bt_hw.c hakios.lga_bt_phone.c hakios.bcm_bt.c hakios.bcm_bt_scan.c"
SEARCH="-I drivers/bluetooth/bcm -I drivers/soc/uart -I drivers/soc/lga/cpm -I drivers/soc/lga/gpio -I drivers/soc/lga/board -I drivers/storage/super"
# the kernel's headers those files name, and the one that asks which machine this is: all of them tools/lga_bt_kernel.h
for h in kern/clock.h kern/startup.h kern/thread.h kern/thread_call.h libkern/libkern.h libkern/OSAtomic.h mach/mach_time.h \
    mach/mach_types.h machine/machine_routines.h pexpert/pexpert.h sys/errno.h sys/hakios.input.h sys/hakios.log.h sys/hakios.sta.h \
    sys/hakios.xnu.h sys/systm.h sys/kernel_types.h hakios.lga_board.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "lga_bt_kernel.h"' > "$tmp/kernel/$h"
done
# (macOS's <errno.h> is its <sys/errno.h>, which the line above hid)
printf '#include_next <sys/errno.h>\n#include "lga_bt_kernel.h"\n' > "$tmp/kernel/sys/errno.h"
cp drivers/bluetooth/lga/*.h drivers/bluetooth/lga/*.c drivers/bluetooth/bcm/hakios.bcm_bt.c drivers/bluetooth/bcm/hakios.bcm_bt_scan.c "$tmp/"
mkdir "$tmp/right"
mv "$tmp"/hakios.* "$tmp/right/"
build() {       # build <directory of the files> <output> <more>
	list=
	for f in $FILES; do list="$list $1/$f"; done
	cc -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers $3 -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -I "$tmp/kernel" -I "$1" $SEARCH -I tools tools/lga_bt_test.c $list -o "$2"
}
build "$tmp/right" "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/right" "$tmp/m$n"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-bt-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" -w
	if timeout 120 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-bt-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-bt-test: caught: $4"
	rm -rf "$tmp/m$n"
}
D=hakios.lga_bt.c
W=hakios.lga_bt_hw.c
F=hakios.lga_bt_phone.c
P=hakios.lga_bt_plan.h
mistake $P '.power = step >= 4' '.power = step >= 3' 'the chip switched on a step early'
mistake $P '.address = step >= 7' '.address = step >= 8' 'the chip switched on without an address for it'
mistake $P '.patch = step >= 6' '.patch = step >= 7' 'the patch looked for with the chip already on'
mistake $P '{ LGA_BT_LINE_LE, true, 0 },' '{ LGA_BT_LINE_LE, false, 0 },' 'the low-energy half held off'
mistake $P '{ LGA_BT_LINE_POWER, false, 30 },' '{ LGA_BT_LINE_POWER, false, 3 },' 'a reset too short'
mistake $P '{ LGA_BT_LINE_POWER, true, 100 },' '{ LGA_BT_LINE_POWER, true, 20 },' 'a chip talked to while it starts'
mistake $P 'hci[i] = written[5 - i];' 'hci[i] = written[i];' 'the address the wrong way round'
mistake $D 'if (!lga_board_is_phone()) {' 'if (0) {' "QEMU taken for the phone"
mistake $D '.say_no_address = true' '.say_no_address = false' 'the address in the log'
mistake $D '.address_required = true' '.address_required = false' "a chip used with another address"
mistake $D '.chip = "BCM4383"' '.chip = NULL' "another chip's patch sent"
mistake $D '.whole_layer = true' '.whole_layer = false' "iOS's Bluetooth given Broadcom's answers"
mistake $D '|| allowed != 1) {' '|| allowed == 7) {
		return true;' 'the power line set without leave'
mistake $D ' &&
	       wifi_is_up();' ';' 'Wi-Fi not waited for'
mistake $D 'if (wifi != WIFI_STEP) {' 'if (0) {' 'Wi-Fi waited for that nobody starts'
mistake $D 'if (alone == 1) {' 'if (0) {' 'lga_bt_alone= not read'
mistake $D 'if (waited == WIFI_WAIT_S) {' 'if (waited == WIFI_WAIT_S) {
			return true;' 'going on without Wi-Fi'
mistake $D '			lga_bt_chip_off("the steps are over");' '' 'the chip left on'
mistake $D '	if (!kept) {
		lga_bt_port_off();' '	if (0) {
		lga_bt_port_off();' "the port's clocks left on"
mistake $D '(!plan.loop || lga_bt_port_loop())' '(!plan.loop || lga_bt_port_loop() || true)' 'a port that is deaf used'
mistake $W 'baud > LGA_BT_FIRST_BAUD) :' 'false) :' 'no flow control at 4 Mbaud'
mistake $W '#define CLOCK_PORT              0x1e' '#define CLOCK_PORT              0x1d' 'another clock'
mistake $W '#define RESET_PORT              0x16' '#define RESET_PORT              0x15' 'another reset'
mistake $W '#define PAD_FIRST               24' '#define PAD_FIRST               20' "another set's pads"
mistake $W 'set_uart[SET_WORDS] = { 2, 0, 0 }' 'set_uart[SET_WORDS] = { 1, 3, 3 }' 'the set made an I2C bus'
mistake $W 'why = "the set'"'"'s words do not take a serial port";' ';' 'a set that stays something else'
mistake $W '			pads_back(i);' '' 'pads left behind when one is refused'
mistake $W 'if (pad_was[i] < LGA_PAD_FUNCTIONS) {' 'if (0) {' 'the pads not given back'
mistake $W 'line(LGA_BT_LINE_LE, le_was)' 'line(LGA_BT_LINE_LE, false)' "a line found high left low"
mistake $W '	le_was = powered ? le_was : le.high;' '' 'the line not looked at first'
mistake $W '			lga_bt_chip_off("its lines cannot be set");' '' 'a half-switched chip left so'
mistake $W 'hakios_lga_cpm_clock(LPCM, CLOCK_SET, false)' '0' "the set's clock left on"
mistake $W 'hakios_lga_cpm_domain(CPM_PD_LSIO_E, CPM_PD_LSIO_CLI, true)' 'NULL' "the serial blocks' domain forgotten"
mistake $F 'hakios_lga_abl_address("bt_addr", written)' 'hakios_lga_abl_address("wlan_mac1", written)' "Wi-Fi's address looked for"
mistake $F 'hakios_vendor_open(hakios_lga_abl_slot(), &vendor)' "hakios_vendor_open('a', &vendor)" "the other half's patch"
mistake $F '== ENXIO && waited < STORAGE_WAIT_S' '== ENXIO && waited < 2' 'the storage not waited for'
mistake $F '			hakios_vendor_close(vendor);' '' 'the partition left open'
mistake $F '#define PATCH_MOST      (1u << 20)' '#define PATCH_MOST      (1u << 19)' "no room for the phone's file"
echo "lga-bt-test: all $n mistakes caught"
