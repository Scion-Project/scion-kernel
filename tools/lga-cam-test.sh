#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's cameras powered up, identified and powered down (drivers/camera/lga: power/hakios.slg51002.h and
# hakios.rt6160.h the two power chips, power/hakios.lga_cam_rails.h the supplies and their users, sensor/hakios.lga_cam_parts.h
# the four cameras, sensor/hakios.lga_cam_seq.h the steps) on this machine: tools/lga_cam_test.c built against them under the
# address and undefined-behaviour sanitizers and run against a model of the power chips, the pads and the sensors.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-cam-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp drivers/camera/lga/power/*.h drivers/camera/lga/sensor/*.h drivers/soc/lga/cpm/*.h "$tmp/good/"
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_cam_test.c -o "$2"
}
build "$tmp/good" "$tmp/lga_cam_test"
"$tmp/lga_cam_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-cam-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad/test"
	if timeout 60 "$tmp/bad/test" >/dev/null 2>&1; then
		echo "lga-cam-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -r "$tmp/bad"
	echo "lga-cam-test: caught: $4"
}
mistake hakios.slg51002.h '{ 0x2900, 400, 5, 1200 }' '{ 0x2900, 1200, 10, 1200 }' "a low LDO's selector counted as a high one's"
mistake hakios.slg51002.h '{ 0x2700, 1200, 10, 3000 }' '{ 0x2700, 1200, 10, 3300 }' 'another voltage'
mistake hakios.slg51002.h 'return (value >> SLG_LDOS) == 0;' 'return true;' 'LDO 8 allowed'
mistake hakios.slg51002.h 'if (want < least || want > most) {' 'if (want > most) {' "the chip's lower limit not looked at"
mistake hakios.slg51002.h 'if (*pattern == SLG_PATTERN_AA) {' 'if (0) {' 'the early revision not named'
mistake hakios.slg51002.h 'return *pattern == SLG_PATTERN_AB ? NULL' 'return *pattern != 0 ? NULL' 'any chip taken for the power chip'
mistake hakios.slg51002.h 'return "a camera supply is on at another voltage: left alone";' ';' 'a voltage changed under a supply that is on'
mistake hakios.slg51002.h '(enabled & bit) != 0 ? NULL : slg_put(s, SLG_ENABLE, enabled | bit)' '(enabled & bit) != 0 ? NULL : slg_put(s, SLG_ENABLE, bit)' "the other LDOs switched off with one's switching on"
mistake hakios.slg51002.h '(status & SLG_STATUS_UP) != 0 ? NULL' '1 ? NULL' 'an LDO that did not come up not noticed'
mistake hakios.slg51002.h 'if ((status & SLG_STATUS_LIMIT) != 0) {' 'if (0) {' 'a current limit not noticed'
mistake hakios.rt6160.h '#define RT6160_3V2              47' '#define RT6160_3V2              51' 'the converter at 3.3 V'
mistake hakios.rt6160.h 'if ((*id & 0xf0) != RT6160_ID_VENDOR) {' 'if (0) {' "its relative's steps taken for its own"
mistake hakios.rt6160.h 'control | RT6160_CONTROL_PWM);' 'RT6160_CONTROL_PWM);' "the converter's other bits lost"
mistake hakios.lga_cam_rails.h 'p->wait_us(p->ctx, LGA_CAM_CHIP_US);' '' 'the power chip asked too early'
mistake hakios.lga_cam_rails.h 'p->wait_us(p->ctx, RT6160_READY_US);' '' 'the converter asked too early'
mistake hakios.lga_cam_rails.h '--p->users[rail] == 0' '(--p->users[rail], true)' 'a shared supply off with its first user'
mistake hakios.lga_cam_rails.h '			(void)lga_cam_rail_switch(p, rail, false);' '' 'a supply that failed left as it is'
mistake hakios.lga_cam_rails.h 'if (p->chip_open && lga_cam_rails_idle(p)) {' 'if (0) {' 'the power chip left on'
mistake hakios.lga_cam_parts.h '.name = "telephoto", .sensor = "Samsung 3J1", .bus = 3' '.name = "telephoto", .sensor = "Samsung 3J1", .bus = 8' "the telephoto asked on the front's bus"
mistake hakios.lga_cam_parts.h 'S(LDO6, 1000), S(LDO2, 1000)' 'S(LDO2, 1000), S(LDO6, 1000)' "the ultra-wide's supplies the other way round"
mistake hakios.lga_cam_parts.h '{ LGA_CAM_RESET, 0, 10500 }' '{ LGA_CAM_RESET, 0, 1050 }' 'the main sensor asked too early'
mistake hakios.lga_cam_parts.h '.reset_pad = 10,' '.reset_pad = 6,' "another camera's reset"
mistake hakios.lga_cam_parts.h '.id_reg = 0x0016' '.id_reg = 0x0000' "the ultra-wide's number at the Samsungs' place"
mistake hakios.lga_cam_parts.h '.down = { { LGA_CAM_RESET, 0, 1000 }, { LGA_CAM_CLOCK, 0, 0 }, { LGA_CAM_LENS_RESET, 0, 0 },' '.down = { { LGA_CAM_RESET, 0, 1000 }, { LGA_CAM_CLOCK, 0, 0 },' "the telephoto's lens chip left running"
mistake hakios.lga_cam_seq.h 'if (why == NULL || s->act != LGA_CAM_SUPPLY) {' 'if (why == NULL) {' 'a pad that may have moved not put back'
mistake hakios.lga_cam_seq.h '			(void)lga_cam_down(b, part, is);' '' 'a camera left half on'
mistake hakios.lga_cam_seq.h 'why = slg_ldo_good(&b->power->slg, 1 + s->arg - LGA_CAM_LDO1);' '' 'an LDO never looked at'
mistake hakios.lga_cam_seq.h 'if (part->first_words_us != 0) {' 'if (0) {' "a Samsung sensor's firmware never started"
mistake hakios.lga_cam_seq.h '		b->power->wait_us(b->power->ctx, part->first_words_us);' '' '... or not waited for'
mistake hakios.lga_cam_seq.h 'return v == part->id ? NULL :' 'return v != 0 ? NULL :' 'any number taken for the right one'
mistake hakios.lga_cam_seq.h 'v = (uint16_t)(v << 8 | low);' 'v = (uint16_t)(low << 8 | v);' 'the two halves of a number the wrong way round'
echo "lga-cam-test: $n mistakes, all caught"
