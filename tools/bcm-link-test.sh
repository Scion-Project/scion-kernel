#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Broadcom's Bluetooth on a serial port, the half every phone shares (drivers/bluetooth/bcm: hakios.bcm_link.h, hakios.bcm_bt.c,
# hakios.bcm_bt_scan.c), on this machine: tools/bcm_link_test.c built with those files as they stand and a simulated controller
# (tools/bcm_chip_model.h) under the address and undefined-behaviour sanitizers. Then the same test against copies with one
# mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/bcm-link-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
D=drivers/bluetooth/bcm
FILES="$D/hakios.bcm_link.h $D/hakios.bcm_sco.h $D/hakios.bcm_hci.h $D/hakios.bcm_bt.h $D/hakios.bcm_bt_internal.h $D/hakios.bcm_bt.c $D/hakios.bcm_bt_scan.c"
# the kernel's headers those files name: empty, for the test has the few functions itself
for h in kern/thread.h libkern/libkern.h libkern/OSAtomic.h mach/mach_types.h pexpert/pexpert.h sys/hakios.input.h sys/hakios.log.h \
    sys/hakios.xnu.h sys/systm.h sys/kernel_types.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	: > "$tmp/kernel/$h"
done
build() {       # build <directory of the files> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers $3 -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -I "$1" -I "$tmp/kernel" -I tools tools/bcm_link_test.c -o "$2"
}
build $D "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp $FILES "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("bcm-link-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "bcm-link-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "bcm-link-test: caught: $4"
}
L=hakios.bcm_link.h
B=hakios.bcm_bt.c
S=hakios.bcm_bt_scan.c
mistake $L 'if (status != 0) {' 'if (status == 0xff) {' 'a refused command taken for done'
mistake $L '&& op == opcode) {
			if (l->rx' '&& op != 0) {
			if (l->rx' "another command's answer taken"
mistake $L 'if (r != BCM_HCD_OK) {' 'if (r == 99) {' 'a file that is no patch begun with'
mistake $L 'strncmp(info.name, l->chip, strlen(l->chip)) != 0' 'strncmp(info.name, l->chip, 3) != 0' "another chip's patch sent"
mistake $L '	o->sleep_ms(BCM_LINK_MINIDRV_MS);
' '' 'no wait after Download Minidriver'
mistake $L '	o->sleep_ms(BCM_LINK_LAUNCH_MS);
' '' 'no wait after Launch_RAM'
mistake $L '			if (!last) {' '			if (true) {' 'an unanswered Launch_RAM taken for a failure'
mistake $L '				return false;
			}
			o->log("bt: 6: Launch_RAM' '			}
			o->log("bt: 6: Launch_RAM' 'a refused record passed over'
mistake $L 'l->clock48_above != 0 && baud > l->clock48_above' 'baud > l->clock48_above' '0xFC45 sent to a chip that is not to have it'
mistake $L 'l->clock48_above != 0 && baud > l->clock48_above' 'false' '0xFC45 never sent'
mistake $L '(uint8_t)(baud >> 8), (uint8_t)(baud >> 16)' '(uint8_t)(baud >> 16), (uint8_t)(baud >> 8)' 'the rate in the wrong order'
mistake $L '	if (!o->set_baud(baud)) {
		return false;
	}
' '' 'the UART left at the old rate'
mistake $L '	l->baud = baud;
' '' 'the new rate not kept'
mistake $L 'if (l->say_no_address) {' 'if (false) {' 'an address said where none may be'
mistake $L 'digits[a[1] >> 4]' 'digits[a[5] >> 4]' "the maker's end of an address said"
mistake $L '(want == NULL || !heard || memcmp(now, want, 6) != 0)' '(want != NULL && (!heard || memcmp(now, want, 6) != 0))' 'no address of the phone taken for good'
mistake $L 'want == NULL || !heard || ' 'want == NULL || ' 'an address nobody read back taken for good'
mistake $L ' || memcmp(now, want, 6) != 0)) {' ')) {' 'an address that was not kept taken for good'
mistake $L 'if (l->address_required && ' 'if (' 'the S9 refused for want of an address'
mistake $B 'step < HAKIOS_BCM_BT_PATCH' 'step < HAKIOS_BCM_BT_VERSION' 'step 5 patches'
mistake $B 'return step >= HAKIOS_BCM_BT_KEEP && keep();' 'return keep();' 'step 6 goes on to 7'
mistake $B '		bt_port->power_off("the rate did not take");
' '' 'the chip not restarted after a rate that did not take'
mistake $B '		(void)l->ops->set_baud(first);
' '' 'the UART left at the rate that did not take'
mistake $B '	if (!bcm_link_address(l, own ? want : NULL, from, own_addr)) {
		return false;
	}
' '	(void)bcm_link_address(l, own ? want : NULL, from, own_addr);
' 'a chip without the address of the phone kept'
mistake $B '!l->say_no_address);' 'true);' "the registry entry's line with an address"
mistake $B 'bcm_link_addr_text(l, own_addr, a));' '"9c:af");' 'the address in the last line'
mistake $B '	bt_resident = true;
' '' 'the console never has the chip'
mistake $B '	if (!bt_resident) {' '	if (false) {' 'the console given a chip that is not up'
mistake $S 'if (bt_port->link.say_no_address) {' 'if (false) {' "a neighbour's name in a log that has none"
mistake $S '	bt_port->link.event = NULL;
' '' 'the scan still listening after its end'
echo "bcm-link-test: all $n mistakes caught"
