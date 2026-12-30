#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Switching idle cores off (drivers/power/idle): tools/idle_down_test.c runs the rules and both phones' tables on this machine, by
# themselves and on a made-up phone with a model of PSCI, under the address and undefined-behaviour sanitizers. Then the same with
# one mistake in each copy: every one has to fail, or the test would not have caught that mistake.
# usage: tools/idle-down-test.sh [quick]              quick: without the mistakes
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <directory of the files> <more>
	cc -O1 -g -Wall -Wextra -Werror $2 -I "$1" tools/idle_down_test.c -o "$1/test"
}
mkdir "$tmp/right"
cp drivers/power/idle/*.h drivers/power/idle/*/*.h "$tmp/right/"
build "$tmp/right" "-fsanitize=address,undefined -fno-sanitize-recover=all"
"$tmp/right/test"
[ "$1" != quick ] || exit 0

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	rm -rf "$tmp/wrong"
	mkdir "$tmp/wrong"
	cp "$tmp/right/"*.h "$tmp/wrong/"
	python3 - "$tmp/wrong/$1" "$2" "$3" <<'PY'
import sys
path, was, now = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("idle-down-test: the text of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, now))
PY
	build "$tmp/wrong" -w
	if timeout 60 "$tmp/wrong/test" > /dev/null 2>&1; then
		echo "idle-down-test: mistake $n was not caught: $4"
		exit 1
	fi
}
d=hakios.idle_down.h
mistake $d '? 30 : 16' '? 16 : 30' "the two formats' bits for a power-down changed over"
mistake $d 'if (!idle_down_is_off(soc->power_state, soc->extended))' 'if (0)' "a state that only waits is taken"
mistake $d 'version != -1 && version < 2' 'version < -1' "an answer that is no version is taken"
mistake $d 'version != -1 && ' '' "PSCI 0.1, the S9's, is refused"
mistake $d 'return soc->extended ? "PSCI is older' 'return 0 ? "PSCI is older' "the extended format before PSCI 1.0"
mistake $d 'if (features < 0)' 'if (0)' "a firmware without CPU_SUSPEND"
mistake $d '(features & 2) != 0' '(features & 1) != 0' "OS-initiated mode taken for the extended format"
mistake $d '!= soc->extended) {' '> soc->extended) {' "the original format is taken for the extended"
mistake $d 'uint32_t cpu = 1; cpu < cores' 'uint32_t cpu = 0; cpu < cores' "core 0, which keeps the timers, goes off"
mistake $d 'mode == 1 && kind[cpu] == 0' 'mode == 1' "mode 1 has every core"
mistake $d 'mode == 1 && kind[cpu] == 0' 'mode == 1 && cpu < 4' "mode 1 by the kernel's numbers"
mistake $d 'mode == 2 ||' 'mode >= 2 ||' "a mode nobody wrote"
mistake $d 'cpu < cores && ' '' "a core that is not there"
mistake $d 'return next >= stay && last_idle >= stay;' 'return next >= stay;' "the history is not looked at"
mistake $d 'return next >= stay && last_idle >= stay;' 'return last_idle >= stay;' "the next timer is not looked at"
mistake $d 'return next >= stay &&' 'return next > stay &&' "a timer exactly at the limit"
mistake $d 'if (a->held)' 'if (0)' "a driver's hold is ignored"
mistake $d 'a->times >= a->tries' 'a->times > a->tries' "one try too many"
mistake $d 'a->tries != 0 && ' '' "no limit is taken for no try"
mistake $d 'a->only_without && a->has_timer' 'a->only_without' "a core without a timer stays on"
mistake $d 'a->only_without && a->has_timer' 'a->has_timer' "a core with a timer always stays on"
mistake $d 'a->next < a->stay ? IDLE_DOWN_SHORT : IDLE_DOWN_HISTORY' 'IDLE_DOWN_SHORT' "a short history counted as a near timer"
mistake $d 'a->now < a->not_before' '0' "a refusal is forgotten"
mistake $d 'a->now < a->not_before' 'a->now <= a->not_before' "a refusal lasts a tick longer"
mistake $d 'due - now > lead ? due - lead' 'due - now > lead ? due' "woken when the timer is due, a leave latency late"
mistake $d 'due > now && ' '' "a timer that is past"
l=hakios.idle_lga.h
mistake $l '0x40000003, .extended = true' '0x40010033, .extended = true' "the cluster goes off with the core"
mistake $l '.extended = true' '.extended = false' "the Pixel's format"
mistake $l '.tries = 100' '.tries = 0' "the Pixel has no limit on tries"
mistake $l '132, 296, 3610' '132, 296, 361' "a little core's shortest stay"
mistake $l '130, 274, 2720' '130, 27, 2720' "a middle core's way back"
mistake $l '110, 413, 3950' '110, 274, 3950' "the big core's way back"
mistake $l 'core < 2 ? 0' 'core < 4 ? 0' "the S9's number of little cores"
mistake $l 'core < 7 ? 1' 'core < 5 ? 1' "cores 5 and 6 have the middle ones' times"
mistake $l ': phys_id & 0xff;' ': 0;' "QEMU's cores are all little ones"
s=hakios.idle_exynos9810.h
mistake $s '0x10000, .extended = false' '0x1010000, .extended = false' "the S9's cluster goes off with the core"
mistake $s '70, 160, 2000' '70, 160, 200' "the A55s' shortest stay"
mistake $s '235, 220, 3500' '235, 160, 3500' "the M3s' way back"
mistake $s 'cpu < 4 ? 0 : 1' 'cpu < 5 ? 0 : 1' "an M3 taken for an A55"
mistake $s '.tries = 0' '.tries = 100' "the S9's limit on tries changed"
g=hakios.lga_idle_guard.h
mistake $g 'if (!fork_has_rules)' 'if (0)' "a fork without the Pixel's rules goes ahead"
mistake $g 'shim_says >> 16 != LGA_SHIM_MARK || ' '' "any answer with a one in it taken for the shim's"
mistake $g ' || (shim_says & LGA_SHIM_SUSPEND) == 0' '' "a shim that does not say it can bring a core back"
mistake $g 'shim_says >> 16 !=' '(uint16_t)(shim_says >> 16) !=' "an answer looked at in its lower half alone"
mistake $g '0x5346u' '0xffffu' "the -1 of an older shim taken for its mark"
mistake $g '0xC6005346ull' '0xC6005343ull' "the shim's other call, which starts another kernel"
echo "idle-down-test: all $n mistakes were caught"
