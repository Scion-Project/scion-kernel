#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's battery as its MAX77779 says it (drivers/power/max77779/hakios.max77779_fg.h; what the driver beside
# it, hakios.max77779.c, hands to the power source iOS reads) on this machine: tools/max77779_test.c built against it
# under the address and undefined-behaviour sanitizers. The header is plain C.
# Then the same test against copies of the header with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/max77779-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/max77779_test.c -o "$2"
}
build drivers/power/max77779 "$tmp/max77779_test"
"$tmp/max77779_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/power/max77779/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("max77779-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "max77779-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "max77779-test: caught: $4"
}
mistake hakios.max77779_fg.h '#define MAX77779_FG_REPCAP      0x06' '#define MAX77779_FG_REPCAP      0x10' 'the full capacity shown as the charge'
mistake hakios.max77779_fg.h '#define MAX77779_FG_REPSOC      0x07' '#define MAX77779_FG_REPSOC      0x06' 'the charge in counts shown as the percentage'
mistake hakios.max77779_fg.h '#define MAX77779_FG_VCELL       0x1a' '#define MAX77779_FG_VCELL       0x19' 'the average voltage for the voltage'
mistake hakios.max77779_fg.h '#define MAX77779_FG_CURRENT     0x1c' '#define MAX77779_FG_CURRENT     0x1d' 'the average current for the current'
mistake hakios.max77779_fg.h '#define MAX77779_FG_DESIGNCAP   0x18' '#define MAX77779_FG_DESIGNCAP   0x10' 'the learnt capacity shown as the design'\''s'
mistake hakios.max77779_fg.h '#define   MAX77779_FG_BST       (1u << 3)' '#define   MAX77779_FG_BST       (1u << 1)' 'the power-on bit taken for no battery'
mistake hakios.max77779_fg.h '#define   MAX77779_CHG_WCIN_OK  (1u << 5)' '#define   MAX77779_CHG_WCIN_OK  (1u << 4)' 'the charger'\''s own bit taken for a wireless pad'
mistake hakios.max77779_fg.h '#define   MAX77779_CHG_CHGIN_OK (1u << 6)' '#define   MAX77779_CHG_CHGIN_OK (1u << 7)' 'the input limit'\''s bit taken for a cable'
mistake hakios.max77779_fg.h '#define   MAX77779_CHG_DTLS     0x0fu' '#define   MAX77779_CHG_DTLS     0xffu' 'the battery'\''s details read as the charger'\''s state'
mistake hakios.max77779_fg.h 'return kind == 0x62 || kind == 0x63 || kind == 0x51;' 'return kind == 0x62 || kind == 0x63 || kind == 0x51 || kind == 0;' 'a chip that answers zero taken for the gauge'
mistake hakios.max77779_fg.h 'uint8_t kind = (uint8_t)(devname >> 8);' 'uint8_t kind = (uint8_t)devname;' 'the gauge'\''s name looked for in the wrong byte'
mistake hakios.max77779_fg.h '(uint64_t)vcell * 78125 / 1000' '(uint64_t)vcell * 78125 / 1024' 'the voltage 2 % low'
mistake hakios.max77779_fg.h '(int64_t)(int16_t)current * 156250 / rsense' '(int64_t)current * 156250 / rsense' 'a current out of the battery shown as a huge one in'
mistake hakios.max77779_fg.h '(int64_t)(int16_t)current * 156250 / rsense' '(int64_t)(int16_t)current * 15625 / rsense' 'the current a tenth of what it is'
mistake hakios.max77779_fg.h '(uint64_t)cap * 500000 / rsense' '(uint32_t)cap * 500000 / rsense' 'a large capacity wrapped'
mistake hakios.max77779_fg.h 'is_signed ? (int32_t)(int16_t)v * 100 / 256 :' 'is_signed ? (int32_t)v * 100 / 256 :' 'a temperature under zero shown as 250 degrees'
mistake hakios.max77779_fg.h 'n.temperature_hundredths = max77779_hundredths(temp, true);' 'n.temperature_hundredths = max77779_hundredths(temp, false);' 'the temperature read as unsigned'
mistake hakios.max77779_fg.h '	case 0: case 1: case 2: case 3:  ' '	case 0: case 1: case 2:  ' 'top-off not counted as charging'
mistake hakios.max77779_fg.h '	case 4:                                 /* done */
		return external ? MAX77779_FULL : MAX77779_DISCHARGING;' '	case 4:                                 /* done */
		return MAX77779_FULL;' 'full with no cable'
mistake hakios.max77779_fg.h '		return external ? MAX77779_NOT_CHARGING : MAX77779_DISCHARGING;' '		return MAX77779_NOT_CHARGING;' 'not charging with no cable'
mistake hakios.max77779_fg.h '	if (!max77779_fg_is(name)) {
		return "what answers is not a MAX77779 gauge";
	}
' '' 'another chip'\''s registers shown as the battery'
mistake hakios.max77779_fg.h 'if (n.voltage_uv < 2000000 || n.voltage_uv > 5000000) {' 'if (n.voltage_uv < 2000000) {' 'a bus of all ones shown as a battery'
mistake hakios.max77779_fg.h 'if (n.voltage_uv < 2000000 || n.voltage_uv > 5000000) {' 'if (n.voltage_uv > 5000000) {' 'a gauge that reads zero shown as a battery'
mistake hakios.max77779_fg.h '	if (n.percent_hundredths > 10000) {
		n.percent_hundredths = 10000;
	}
' '' 'more than 100 %'
mistake hakios.max77779_fg.h '	n.cycles = cycles / 4;' '	n.cycles = cycles / 100;' 'the cycles counted in hundredths'
mistake hakios.max77779_fg.h '	n.present = !(status & MAX77779_FG_BST);' '	n.present = (status & MAX77779_FG_BST) != 0;' 'the battery there when it is not'
mistake hakios.max77779_fg.h 'n.external = n.wireless || (ok & MAX77779_CHG_CHGIN_OK) != 0;' 'n.external = (ok & MAX77779_CHG_CHGIN_OK) != 0;' 'a wireless pad not counted as power'
mistake hakios.max77779_fg.h '	if (io->rsense == 0) {
		return "the gauge has no sense resistor to count by";
	}
' '	if (io->rsense == 0) {
		return "what answers is not a MAX77779 gauge";
	}
' 'no resistor given another reason'
mistake hakios.max77779_fg.h '	*r = n;
	return NULL;' '	*r = n;
	return n.present ? NULL : "the bus failed";' 'an absent battery reported as a failed read'
echo "max77779-test: $n mistakes, all caught"
