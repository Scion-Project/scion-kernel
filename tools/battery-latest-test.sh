#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The last battery state kept for the power source (drivers/power/battery/hakios.battery_latest.h; what the ios-27 tree's power
# source reads on the Pixel 10) on this machine: tools/battery_latest_test.c built against it under the address and
# undefined-behaviour sanitizers. The header is plain C. Then the same test against copies of the header with one mistake
# in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/battery-latest-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/battery_latest_test.c -o "$2"
}
build drivers/power/battery "$tmp/battery_latest_test"
"$tmp/battery_latest_test"

n=0
H=hakios.battery_latest.h
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/power/battery/$H "$tmp/m$n/"
	python3 - "$tmp/m$n/$H" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("battery-latest-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "battery-latest-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "battery-latest-test: caught: $3"
}
mistake 'return r->present == 1 &&' 'return r->present != 0 &&' 'any nonzero "present" taken for a battery'
mistake 'return r->present == 1 &&' 'return' 'a report with no battery kept'
mistake 'r->voltage_uv >= BATTERY_LATEST_UV_MIN &&' 'r->voltage_uv > BATTERY_LATEST_UV_MIN &&' 'the lowest voltage refused'
mistake 'r->voltage_uv <= BATTERY_LATEST_UV_MAX &&' 'r->voltage_uv < BATTERY_LATEST_UV_MAX &&' 'the highest voltage refused'
mistake '#define BATTERY_LATEST_UV_MIN   2500000' '#define BATTERY_LATEST_UV_MIN   0' 'zero volts kept: an absent gauge shown as an empty battery'
mistake '#define BATTERY_LATEST_UV_MAX   4600000' '#define BATTERY_LATEST_UV_MAX   5200000' 'the gauge answering 0xffff kept'
mistake 'r->percent_hundredths >= 0 && r->percent_hundredths <= 10000;' 'r->percent_hundredths <= 10000;' 'a charge below nothing kept'
mistake 'r->percent_hundredths >= 0 && r->percent_hundredths <= 10000;' 'r->percent_hundredths >= 0;' 'a charge over 100 % kept'
mistake '		l->refused++;
		return 0;' '		l->refused++;' 'a refused report kept all the same'
mistake '		l->refused++;' '		;' 'refused reports not counted'
mistake '	l->at_s = now_s;' '	l->at_s = now_s + 100000;' 'when it was kept put in the future'
mistake '	l->at_s = now_s;' '	l->at_s = now_s / 2;' 'when it was kept put in the past: stale at once'
mistake '	l->kept++;' '	l->kept = 0;' 'kept reports not counted, so never given out'
mistake 'if (l->kept == 0 || now_s - l->at_s' 'if (now_s - l->at_s' 'a state given out before any report'
mistake 'now_s - l->at_s > BATTERY_LATEST_STALE_S)' '(int64_t)(now_s - l->at_s) > (int64_t)BATTERY_LATEST_STALE_S)' 'a clock that went back: an old report taken for a new one'
mistake 'now_s - l->at_s > BATTERY_LATEST_STALE_S)' 'now_s - l->at_s >= BATTERY_LATEST_STALE_S)' 'stale a second early'
mistake '#define BATTERY_LATEST_STALE_S  120u' '#define BATTERY_LATEST_STALE_S  1200u' 'a gauge that stopped answering believed for twenty minutes'
mistake '(r->percent_hundredths + 50) / 100)' '(r->percent_hundredths) / 100)' 'the charge cut, not rounded'
mistake '(r->voltage_uv + 500) / 1000)' '(r->voltage_uv) / 1000)' 'the voltage cut, not rounded'
mistake 's->ma = r->current_ua / 1000;' 's->ma = -r->current_ua / 1000;' 'the current the other way round'
mistake 'r->charge_uah > 0 ? (unsigned)(r->charge_uah / 1000) : 0;' 'r->charge_uah > 0 ? (unsigned)(r->charge_uah) : 0;' 'the charge in uAh given as mAh'
mistake 'r->full_uah > 0 ? (unsigned)(r->full_uah / 1000) : 0;' '(unsigned)(r->full_uah / 1000);' 'an unknown capacity turned into a huge one'
mistake 's->temperature_centi = r->temperature_hundredths;' 's->temperature_centi = r->temperature_hundredths / 100;' 'the temperature in whole degrees where hundredths are meant'
mistake 's->external = r->external == 1;' 's->external = r->external != 0;' 'any nonzero "external" taken for a cable'
mistake 's->full = s->external && (r->status == 4 || s->percent >= 100);' 's->full = (r->status == 4 || s->percent >= 100);' 'full with no cable'
mistake 's->full = s->external && (r->status == 4 || s->percent >= 100);' 's->full = s->external && (r->status == 4);' 'at 100 % on a cable and still "charging"'
mistake 's->full = s->external && (r->status == 4 || s->percent >= 100);' 's->full = s->external && (s->percent >= 100);' 'the charger saying full not believed'
mistake 's->charging = s->external && r->status == 1 && !s->full;' 's->charging = r->status == 1 && !s->full;' 'charging with no cable'
mistake 's->charging = s->external && r->status == 1 && !s->full;' 's->charging = s->external && !s->full;' 'a cable taken for charging while the charger holds off'
mistake 's->charging = s->external && r->status == 1 && !s->full;' 's->charging = s->external && r->status == 1;' 'charging and full at once'
mistake '	case 2: return BATTERY_ADAPTER_DCP;
	case 3: return BATTERY_ADAPTER_CDP;' '	case 2: return BATTERY_ADAPTER_CDP;
	case 3: return BATTERY_ADAPTER_DCP;' 'a charger and a charging port of a computer swapped'
mistake '	if (r->external != 1) {' '	if (r->external > 1) {' 'something on a cable that is not there'
mistake 's->adapter_ma = s->external && r->usb_ua > 0' 's->adapter_ma = r->usb_ua > 0' 'a current offered with no cable'
mistake 's->adapter_mv = s->external && r->usb_uv > 0 ? (unsigned)(r->usb_uv / 1000) : 0;' 's->adapter_mv = s->external ? (unsigned)(r->usb_uv / 1000) : 0;' 'an unknown voltage turned into a huge one'
echo "battery-latest-test: all $n mistakes were caught"
