#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's touch driver with its question to the always-on core about the bus (drivers/input/touch/hakios.lga_touch.c,
# hakios.lga_touch_bus.c, hakios.tbn_msg.h), on this machine: the files as they stand, built with tools/lga_touch_test.c under the
# address and undefined-behaviour sanitizers, against a made-up phone whose core gives the bus, keeps it, takes it, is silent and
# starts again. The chip's own protocol is tools/ft3683u-test.sh's.
# Then the same with one mistake in each copy: every one has to fail, or the test would not have caught that mistake.
# usage: tools/lga-touch-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
SEARCH="-I drivers/soc/lga/aoc -I drivers/soc/lga/cpm -I drivers/soc/lga/gpio -I drivers/soc/lga/spi -I drivers/soc/spi"
# the kernel's headers those files name: all of them tools/lga_touch_kernel.h
for h in kern/clock.h kern/startup.h kern/thread.h kern/thread_call.h machine/atomic.h machine/machine_routines.h \
    mach/mach_time.h mach/mach_types.h pexpert/pexpert.h sys/hakios.log.h sys/hakios.xnu.h sys/hakios.input.h sys/sysctl.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "lga_touch_kernel.h"' > "$tmp/kernel/$h"
done
build() {       # build <directory of the files> <output> <more flags> <files>
	# (this machine's 64-bit numbers are longs, the kernel's are long longs: tools/ios27/ksyntax.py checks the texts)
	list=
	for f in $4; do list="$list $1/$f"; done
	cc -O1 -g -Wall -Wextra -Werror -Wno-format $3 -fsanitize=address,undefined -fno-sanitize-recover=all -D_GNU_SOURCE \
	    -I "$1" -I "$tmp/kernel" $SEARCH -I tools tools/lga_touch_test.c $list -o "$2"
}
BOTH="hakios.lga_touch.c hakios.lga_touch_bus.c"
build drivers/input/touch "$tmp/test" "" "$BOTH"
"$tmp/test"
build drivers/input/touch "$tmp/alone" "" hakios.lga_touch.c
"$tmp/alone" alone

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	m=$tmp/m$n
	mkdir "$m"
	cp drivers/input/touch/hakios.*.[ch] "$m/"
	python3 - "$m/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-touch-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$m" "$m/test" "-Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function -Wno-unused-parameter" "$BOTH"
	if timeout 60 "$m/test" >/dev/null 2>&1; then
		echo "lga-touch-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-touch-test: caught: $4"
	rm -rf "$m"
}
M=hakios.tbn_msg.h
B=hakios.lga_touch_bus.c
T=hakios.lga_touch.c
mistake $M '#define TBN_OP_ASK_FOR_BUS      2u' '#define TBN_OP_ASK_FOR_BUS      1u' 'the bus given away, not asked for'
mistake $M '#define TBN_OP_WAS_RESET        3u' '#define TBN_OP_WAS_RESET        4u' 'a gesture taken for a reset'
mistake $M 'tbn_get32(in + 8) : 0' 'tbn_get32(in + 4) : 0' 'the operation read where the error is'
mistake $M ' || n != TBN_ANSWER_BYTES' '' 'an answer without its end taken'
mistake $M ' || tbn_get32(in) != id' '' 'the answer to another question taken'
mistake $M '	return *error == 0 ? TBN_YES : TBN_NO;' '	return TBN_YES;' 'a no taken for a yes'
mistake $M '	tbn_put32(out, id);
' '	tbn_put32(out, id + 1);
' 'another id sent than waited for'
mistake $B '	if (on) {
		os_atomic_store(&settle, 1, release);
	}' '' 'not asked when the core starts'
mistake $B '	if (on) {' '	if (!on) {' 'asked when the core is gone'
mistake $B '	os_atomic_store(&news, 1, release);
' '' 'what comes in not looked at'
mistake $B '				os_atomic_store(&settle, 1, relaxed);
' '' 'a reset not heeded'
mistake $B 'if (tbn_said(in, n, last_id, &error) == TBN_WAS_RESET) {' 'if (n > 0) {' 'asked again after any message'
mistake $B 'return os_atomic_xchg(&settle, 0, acquire) != 0;' 'return settle != 0;' 'asked for ever'
mistake $B '++last_id' 'last_id' 'every question the same id'
mistake $B 'for (; now < end; now = now_ms()) {' 'if (now < end) {' 'the first message taken for the answer or none'
mistake $B '		if (why == NULL || said == TBN_NO) {' '		if (why == NULL) {' 'asked three times after a no'
mistake $B '			if (error != last_error) {' '			if (true) {' 'a no said twice a second'
mistake $B '#define TRIES           3u' '#define TRIES           1u' 'asked once'
mistake $B '#define ANSWER_MS       500u' '#define ANSWER_MS       5000u' 'five seconds for an answer'
mistake $B '	if (port == NULL) {
		return "there is no always-on core to ask for the bus";
	}
' '' 'a core asked that is not there'
mistake $T 'if (aoc != 2 && aoc != 3) {' 'if (false) {' 'the pads of a core without power'
mistake $T 'if (why == NULL && !bus_is_ours()) {' 'if (!bus_is_ours()) {' 'the pads taken without a yes'
mistake $T '		why = hakios_lga_spi_pads_back(TOUCH_BUS);
' '' 'the pads left where they were'
mistake $T '	bool away = !bus_is_ours();' '	bool away = why != NULL;' 'no reading after a no, though the pads are ours'
mistake $T '	bool away = !bus_is_ours();' '	bool away = false;' 'read whatever the pads say'
mistake $T '	} else if (!seen.away) {
		say("lga_touch: the data pad' '	} else {
		say("lga_touch: the data pad' 'said twice a second'
mistake $T 'if (unsettled || (look && !bus_is_ours())) {
		lift_all();' 'if (unsettled || (look && !bus_is_ours())) {' 'a finger left down while the bus is away'
mistake $T 'if (unsettled || (look && !bus_is_ours())) {' 'if (unsettled) {' 'the pads not looked at'
mistake $T 'if (unsettled || (look && !bus_is_ours())) {' 'if (look && !bus_is_ours()) {' 'the core not asked while the pads are ours'
mistake $T '	} else if (look) {
		seen.away = false;
	}' '	}' 'pads that came back by themselves not noticed'
mistake $T 'bool look = seen.away || ' 'bool look = ' 'the bus never asked for again after a no'
mistake $T '			delay_for_interval(LOST_POLL_MS, NSEC_PER_MSEC);
			continue;' '			continue;' 'asked without a pause'
echo "lga-touch-test: $n mistakes, all caught"
