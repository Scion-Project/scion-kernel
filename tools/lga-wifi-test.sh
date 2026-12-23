#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What the Pixel 10's Wi-Fi decides before it touches anything (drivers/wifi/lga/hakios.lga_wifi_plan.h: the steps;
# drivers/soc/lga/pcie/hakios.lga_pcie_smmu.h: the SMMU;
# drivers/soc/lga/board/hakios.lga_abl_text.h: an address of the phone's, the slot; drivers/soc/fdt/hakios.fdt_ro.h: a property of the boot loader's tree; drivers/wifi/lx/hakios.mac_scrub.h:
# no address in the log), on this machine: tools/lga_wifi_test.c built against them under the address and undefined-behaviour
# sanitizers. Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-wifi-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <-I of the headers> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $1 tools/lga_wifi_test.c -o "$2"
}
HEADERS="drivers/wifi/lga/hakios.lga_wifi_plan.h drivers/soc/lga/pcie/hakios.lga_pcie_smmu.h drivers/soc/lga/board/hakios.lga_abl_text.h drivers/soc/fdt/hakios.fdt_ro.h drivers/wifi/lx/hakios.mac_scrub.h"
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
    sys.exit("lga-wifi-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "-Wno-unused-parameter -Wno-unused-variable -I $tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-wifi-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-wifi-test: caught: $4"
}
P=hakios.lga_wifi_plan.h
M=hakios.lga_pcie_smmu.h
A=hakios.lga_abl_text.h
F=hakios.fdt_ro.h
S=hakios.mac_scrub.h
mistake $P 'if (step < 1 || step > LGA_WIFI_STEPS) {' 'if (step > LGA_WIFI_STEPS) {' 'a step 0'
mistake $P '{ .pcie = 1 },' '{ .pcie = 2 },' 'a look that switches the port on'
mistake $P '{ .pcie = 5, .driver = 1 },' '{ .pcie = 5, .driver = 2 },' "step 2 asks for files nobody read"
mistake $P '.driver = 3, .files = true, .dma = true }' '.driver = 3, .files = true }' 'the firmware started without the SMMU looked at'
mistake $P '.driver = 7, .files = true, .dma = true, .station = true }' '.driver = 7, .files = true, .dma = true, .station = true, .ios = true }' 'iOS given the radio a step early'
mistake $P '.driver = 8, .files = true, .dma = true, .station = true, .ios = true }' '.driver = 8, .files = true, .dma = true, .ios = true }' 'nobody waiting for the station'
mistake $M '#define LGA_PCIE_SMMU_PA        0x35100000ull' '#define LGA_PCIE_SMMU_PA        0x05b80000ull' "USB's SMMU looked at"
mistake $M 'if (cr0 & 1u) {' 'if (cr0ack & 0u) {' 'an SMMU that translates taken for one that does not'
mistake $M '((cr0 ^ cr0ack) & 1u) != 0 || ' '' 'a switch under way not seen'
mistake $M ' || (gbpa & (1u << 31)) != 0' '' 'a change of the bypass not seen'
mistake $M '(gbpa & (1u << 20)) != 0' '(gbpa & (1u << 21)) != 0' 'the wrong bit for refusing'
mistake $M 'return does == LGA_PCIE_SMMU_BYPASS;' 'return does != LGA_PCIE_SMMU_REFUSES;' 'a chip let at memory through a translation nobody made'
mistake $A 'if ((bytes[0] & 3) != 0 ||' 'if ((bytes[0] & 1) != 0 ||' "an address made up by somebody taken for the maker's"
mistake $A 'if ((bytes[0] & 3) != 0 ||' 'if ((bytes[0] & 2) != 0 ||' "a group's address taken"
mistake $A ' || (bytes[0] | bytes[1] | bytes[2] | bytes[3] | bytes[4] | bytes[5]) == 0' '' 'an address of zeroes taken'
mistake $A 'if (length != 12 && length != 17) {' 'if (length < 12) {' 'an address of any length'
mistake $A "(uint8_t)(low - 'a' + 10)" "(uint8_t)(low - 'a')" 'a to f read as 0 to 5'
mistake $A '(uint8_t)(bytes[i] << 4 | v)' '(uint8_t)(v << 4 | bytes[i])' 'the digits swapped'
mistake $A "if (step == 3 && i < 5 && text[i * 3 + 2] != ':') {" 'if (step == 3 && i > 5) {' 'anything for a colon'
mistake $A 'while (length > 0 && text[length - 1] == 0) {' 'while (length > 18 && text[length - 1] == 0) {' 'the zero byte at its end counted'
mistake $A "if (at != 0 && line[at - 1] != ' ') {" "if (at != 0 && line[at - 1] == 'q') {" 'the end of another word taken for the slot'
mistake $A "(value[0] == 'a' || value[0] == 'b')" "value[0] != 0" 'a third slot'
mistake $A 'for (end = at + i; end < length && line[end] != 0' 'for (end = at + i; end <= length && line[end] != 0' 'the byte after the line read'
mistake $F 'if (depth == parts + 1 && matched == depth &&' 'if (depth == parts + 1 &&' 'a property of any node as deep'
mistake $F 'if (depth == parts + 1 && matched == depth &&' 'if (matched == parts + 1 &&' "a child's property taken for the node's"
mistake $F 'depth == 0 || (matched == depth && depth <= parts &&' 'depth == 0 || (depth <= parts &&' 'a path found below another node'
mistake $F '				matched--;' '' 'a node that is over still open'
mistake $F 'if (room <= n || p[n] != 0) {' 'if (room <= n) {' 'a name matched by its beginning'
mistake $F 'total > room' 'total == 0' 'a tree larger than its room'
mistake $F 'if (n > end - at || name >= names_size) {' 'if (name >= names_size) {' 'a value that runs out of the tree'
mistake $F 'if (n > end - at || name >= names_size) {' 'if (n > end - at) {' 'a name outside the names'
mistake $F ' || names_size > total - names' '' 'names that run out of the tree'
mistake $F 'end > total - at || ' '' 'nodes that run out of the tree'
mistake $F 'if (parts == FDT_RO_DEPTH) {' 'if (parts == FDT_RO_DEPTH + 1) {' 'a path deeper than there is room for'
mistake $F 'at = (at + n + 3) & ~3u;' 'at = at + n;' 'a value not padded'
mistake $S "n % 3 == 2 ? p[n] == ':' || p[n] == '-' :" "n % 3 == 2 ? p[n] == ':' :" 'an address with dashes left in the log'
mistake $S "|| (c >= 'A' && c <= 'F')" "" 'capitals left in the log'
mistake $S 'if (n == 17) {' 'if (n >= 14) {' 'five pairs taken for an address'
mistake $S '			p += 17;' '			p += 40;' 'the rest of the line not looked at'
mistake $S 'if (p != line && mac_scrub_hex(p[-1])) {' 'if (0) {' 'the end of a longer number taken for an address'
mistake $S 'if (n != 12) {' 'if (n != 11) {' 'twelve digits together left in the log'
mistake $S 'if (n != 12) {
			p++;' 'if (n != 12) {
			p += n + 1;' 'one behind another digit missed'
mistake $S 'n < room - 1' 'n < room' 'a copy one byte too long'
mistake $S "while (n > 0 && to[n - 1] != ' ') {" "while (n > room && to[n - 1] != ' ') {" 'half an address left at the cut'
mistake $S '	(void)mac_scrub(to);' '' 'a copy with the addresses in it'
echo "lga-wifi-test: all $n mistakes caught"
