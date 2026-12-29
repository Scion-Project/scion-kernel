#!/bin/sh
# SPDX-License-Identifier: MIT-0
# How the Pixel 10's kernel leaves a run (drivers/soc/lga/restart/hakios.lga_restart.h: which PSCI call ends what, the timed
# restart's bounds) on this machine: tools/lga_restart_test.c built against it under the address and undefined-behaviour
# sanitizers. Then the same test against copies of the header with one mistake in each: every one has to fail.
# usage: tools/lga-restart-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_restart_test.c -o "$2"
}
build drivers/soc/lga/restart "$tmp/lga_restart_test"
"$tmp/lga_restart_test"

n=0
H=hakios.lga_restart.h
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/lga/restart/$H "$tmp/m$n/"
	python3 - "$tmp/m$n/$H" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-restart-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-restart-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "lga-restart-test: caught: $3"
}
mistake '#define LGA_PSCI_SYSTEM_OFF     0x84000008u' '#define LGA_PSCI_SYSTEM_OFF     0x84000009u' 'power off made a restart'
mistake '#define LGA_PSCI_SYSTEM_RESET   0x84000009u' '#define LGA_PSCI_SYSTEM_RESET   0x84000008u' 'a restart made power off: the phone stays off after a panic'
mistake '#define LGA_PSCI_SYSTEM_RESET   0x84000009u' '#define LGA_PSCI_SYSTEM_RESET   0xc4000009u' 'the 64-bit number, which SYSTEM_RESET does not have'
mistake '	case LGA_END_OFF:
		return LGA_PSCI_SYSTEM_OFF;' '	case LGA_END_OFF:
		return LGA_PSCI_SYSTEM_RESET;' 'asked to power off, the phone restarts'
mistake '	case LGA_END_RESTART:
		return LGA_PSCI_SYSTEM_RESET;' '	case LGA_END_RESTART:
		return 0;' 'a restart not made'
mistake 'return panic_restarts ? LGA_PSCI_SYSTEM_RESET : 0;' 'return panic_restarts >= 0 ? LGA_PSCI_SYSTEM_RESET : 0;' 'a panic restarts although told to stay'
mistake 'return panic_restarts ? LGA_PSCI_SYSTEM_RESET : 0;' 'return panic_restarts ? 0 : LGA_PSCI_SYSTEM_RESET;' 'a panic stays when it should restart'
mistake 'return panic_restarts ? LGA_PSCI_SYSTEM_RESET : 0;' 'return panic_restarts ? LGA_PSCI_SYSTEM_OFF : 0;' 'a panic powers the phone off'
mistake '	default:
		return 0;' '	default:
		return LGA_PSCI_SYSTEM_RESET;' 'a call the platform expert makes for something else restarts the phone'
mistake '#define LGA_RESTART_AFTER_MIN_S    5u ' '#define LGA_RESTART_AFTER_MIN_S    1u ' 'a restart a second after the start taken'
mistake '#define LGA_RESTART_AFTER_MAX_S    86400u' '#define LGA_RESTART_AFTER_MAX_S    864000u' 'more than a day taken'
mistake '	if (asked == 0) {
		return 0;
	}' '' 'no timed restart asked, and it is called refused'
mistake 'asked < LGA_RESTART_AFTER_MIN_S || asked > LGA_RESTART_AFTER_MAX_S' 'asked <= LGA_RESTART_AFTER_MIN_S || asked > LGA_RESTART_AFTER_MAX_S' 'the shortest time refused'
mistake 'asked < LGA_RESTART_AFTER_MIN_S || asked > LGA_RESTART_AFTER_MAX_S' 'asked < LGA_RESTART_AFTER_MIN_S || asked >= LGA_RESTART_AFTER_MAX_S' 'the longest time refused'
mistake '	*secs = 0;
	if (asked == 0) {' '	if (asked == 0) {' 'a refused time left set'
mistake '	*secs = asked;
	return 1;' '	return 1;' 'the time taken and not set'
echo "lga-restart-test: all $n mistakes were caught"
