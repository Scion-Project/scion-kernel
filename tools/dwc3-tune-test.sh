#!/bin/sh
# SPDX-License-Identifier: MIT-0
# How each SoC sets its DWC3 up as a USB device (drivers/usb/dwc3/hakios.dwc3_tune.h, the Exynos 9810's table in
# hakios.exynos_usb_tune.h, the Tensor G5's in hakios.lga_usb_port.h) on this machine: tools/dwc3_tune_test.c built
# against them under the address and undefined-behaviour sanitizers. The Galaxy S9's registers get what they got before
# the table existed. Then the same test against copies with one mistake in each: every one has to fail, or the test would
# not have caught that mistake.
# usage: tools/dwc3-tune-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <-I of the headers> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $1 -I drivers/soc/lga/cpm tools/dwc3_tune_test.c -o "$2"
}
build "-I drivers/usb/dwc3 -I drivers/usb/exynos -I drivers/usb/lga" "$tmp/dwc3_tune_test"
"$tmp/dwc3_tune_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/usb/dwc3/*_regs.h drivers/usb/dwc3/*_tune.h drivers/usb/exynos/*.h drivers/usb/lga/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("dwc3-tune-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "-I $tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "dwc3-tune-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "dwc3-tune-test: caught: $4"
}
tune=hakios.dwc3_tune.h s9=hakios.exynos_usb_tune.h lga=hakios.lga_usb_port.h
mistake $tune 'return v | (t->gctl_set & ~GCTL_PRTCAPDIR_MASK) | GCTL_PRTCAP_DEVICE;' 'return v | t->gctl_set | GCTL_PRTCAP_DEVICE;' 'a table that can make the phone a USB host'
mistake $tune 'v &= ~(GCTL_SCALEDOWN_MASK | GCTL_PRTCAPDIR_MASK);' 'v &= ~GCTL_SCALEDOWN_MASK;' 'the direction the boot loader left kept'
mistake $tune 'v &= ~(GCTL_SCALEDOWN_MASK | GCTL_PRTCAPDIR_MASK);' 'v &= ~GCTL_PRTCAPDIR_MASK;' 'the simulation timers left on'
mistake $tune 'v &= ~(t->gusb2_clear | GUSB2_SUSPHY);' 'v &= ~t->gusb2_clear;' 'the PHY left to suspend by itself'
mistake $tune 'v = (v & ~t->gsbuscfg0_clear) | t->gsbuscfg0_set;' 'v |= t->gsbuscfg0_set;' 'the old burst sizes left on'
mistake $tune 'gsnpsid >= 0x5533220au' 'gsnpsid > 0x5533220au' 'the first core with request info left out'
mistake $tune 'if (t->reqinfo && (' 'if ((' 'request info on a SoC that did not ask for it'
mistake $tune 'return ns <= 0x3ffu ? ns : 0;' 'return ns;' 'a period GUCTL has no room for'
mistake $tune 'return ns != 0 ? (v & ~GUCTL_REFCLKPER_MASK) | GUCTL_REFCLKPER(ns) : v;' 'return ns != 0 ? v | GUCTL_REFCLKPER(ns) : v;' 'the new period mixed with the old one'
mistake $tune '1000000000ull / ((uint64_t)t->refclk_hz * ns) - 125000ull' '1000000000ull / ((uint64_t)t->refclk_hz * ns)' "the period's rounding worked out wrong"
mistake $tune '480000000u / t->refclk_hz' '240000000u / t->refclk_hz' 'the 240 MHz step half as big'
mistake $tune ' | (times & 1u) << 31' '' 'the odd half of the 240 MHz step lost'
mistake $tune '		if (t->refclk_lpm_sel) {
			v |= GFLADJ_REFCLK_LPM_SEL;
		}' '		v |= GFLADJ_REFCLK_LPM_SEL;' "the low-power clock's choice made for every SoC"
mistake $tune '| GFLADJ_30MHZ_SDBND_SEL |' '|' 'the frame length written but not used'
mistake $tune '(v & ~GFLADJ_30MHZ_MASK)' 'v' 'the frame length mixed with the old one'
mistake $s9 '.refclk_ns = 0x14' '.refclk_ns = 0x34' "the S9's clock period changed"
mistake $s9 'GUSB2_U2_FREECLK_EXISTS | GUSB2_ENBLSLPM' 'GUSB2_ENBLSLPM' "the S9's free-running clock left on"
mistake $s9 '	.reqinfo = true,
' '' "the S9's request info lost"
mistake $lga '.refclk_hz = 19200000' '.refclk_hz = 24000000' "the Tensor's clock taken for 24 MHz"
mistake $lga '.gsbuscfg0_clear = GSBUSCFG0_BURST_MASK' '.gsbuscfg0_clear = 0' "the Tensor's bursts not kept to INCR4"
mistake $lga '.reset_settle_ms = 50' '.reset_settle_ms = 0' 'a DWC_usb31 not waited for after its reset'
echo "dwc3-tune-test: $n mistakes, each caught"
