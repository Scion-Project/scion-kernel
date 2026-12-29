#!/bin/sh
# SPDX-License-Identifier: MIT-0
# drivers/display/panel/lga/hakios.lga_panel.h and hakios.gs_panels.h, the Pixel 10 panel driver's arithmetic and tables (the
# brightness of a level, the commands of a refresh rate and of sleep, the list of commands that may be sent, each as the
# DSI packet it goes out as), with tools/lga_panel_test.c built against them under the address and undefined-behaviour
# sanitizers, and run. Then the same test against copies of the headers with one mistake in each: every one has to fail,
# or the test would not have caught that mistake. Plain C.
# usage: tools/lga-panel-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <output> <include dir>...
	out=$1
	shift
	inc=
	for d in "$@"; do inc="$inc -I $d"; done
	# shellcheck disable=SC2086
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $inc tools/lga_panel_test.c -o "$out"
}
build "$tmp/lga_panel_test" drivers/display/panel/lga drivers/display/core
"$tmp/lga_panel_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/display/panel/lga/hakios.lga_panel.h drivers/display/panel/lga/hakios.gs_panels.h drivers/display/core/hakios.disp_timing.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-panel-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n/test" "$tmp/m$n"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-panel-test: NOT caught: $4" >&2
		exit 1
	fi
	rm -rf "$tmp/m$n"
}

# the tables
mistake hakios.gs_panels.h '{ 2, { 0x83, 0x08 }, 0 }' '{ 2, { 0x83, 0x00 }, 0 }' "flea told 120 Hz for 60"
mistake hakios.gs_panels.h '.hz_120 = { 4, { { 3, { 0xF0, 0x5A, 0x5A }, 0 }, { 2, { 0x83, 0x00 }, 0 }' '.hz_120 = { 4, { { 3, { 0xF0, 0x5A, 0x5A }, 0 }, { 2, { 0x83, 0x08 }, 0 }' "flea told 60 Hz for 120"
mistake hakios.gs_panels.h '.hz_60 = { 2, { { 2, { 0x2F, 0x02 }, 0 }' '.hz_60 = { 2, { { 2, { 0x2F, 0x00 }, 0 }' "fleb told 120 Hz for 60"
mistake hakios.gs_panels.h '.hz_120 = { 2, { { 2, { 0x2F, 0x00 }, 0 }' '.hz_120 = { 2, { { 2, { 0x2F, 0x02 }, 0 }' "fleb told 60 Hz for 120"
mistake hakios.gs_panels.h '.hz_60 = { 2, { { 2, { 0x2F, 0x02 }, 0 }, { 1, { 0x00 }, 0 } } },' '.hz_60 = { 1, { { 2, { 0x2F, 0x02 }, 0 }, { 1, { 0x00 }, 0 } } },' "fleb's rate without the command that flushes it"
mistake hakios.gs_panels.h '.hz_60 = { 4, { { 3, { 0xF0, 0x5A, 0x5A }, 0 }, { 2, { 0x83, 0x08 }, 0 }, { 2, { 0xF7, 0x2F }, 0 }, { 3, { 0xF0, 0xA5, 0xA5 }, 0 } } },' '.hz_60 = { 3, { { 3, { 0xF0, 0x5A, 0x5A }, 0 }, { 2, { 0x83, 0x08 }, 0 }, { 2, { 0xF7, 0x2F }, 0 }, { 3, { 0xF0, 0xA5, 0xA5 }, 0 } } },' "flea's test key left on after a rate"
mistake hakios.gs_panels.h '.hz_more_rev = GS_REV_EVT1_1,' '.hz_more_rev = GS_REV_NONE,' "a rate sent to the fleb revision that needs more with it"
mistake hakios.gs_panels.h '.off = { 2, { { 1, { 0x28 }, 0 }, { 1, { 0x10 }, 120 } } },' '.off = { 2, { { 1, { 0x28 }, 0 }, { 1, { 0x10 }, 0 } } },' "flea: no wait after sleep in"
mistake hakios.gs_panels.h '.off = { 2, { { 1, { 0x28 }, 100 }, { 1, { 0x10 }, 120 } } },' '.off = { 2, { { 1, { 0x28 }, 0 }, { 1, { 0x10 }, 120 } } },' "fleb: no wait after display off"
mistake hakios.gs_panels.h '.off = { 2, { { 1, { 0x28 }, 100 }, { 1, { 0x10 }, 120 } } },
		.on = { 2, { { 1, { 0x11 }, 120 }, { 1, { 0x29 }, 0 } } },' '.off = { 2, { { 1, { 0x28 }, 100 }, { 1, { 0x10 }, 120 } } },
		.on = { 2, { { 1, { 0x11 }, 0 }, { 1, { 0x29 }, 0 } } },' "fleb: display on with no wait after sleep out"
mistake hakios.gs_panels.h '.off = { 2, { { 1, { 0x28 }, 0 }, { 1, { 0x10 }, 120 } } },
		.on = { 2, { { 1, { 0x11 }, 120 }, { 1, { 0x29 }, 0 } } },' '.off = { 2, { { 1, { 0x28 }, 0 }, { 1, { 0x10 }, 120 } } },
		.on = { 2, { { 1, { 0x29 }, 120 }, { 1, { 0x11 }, 0 } } },' "flea: display on before sleep out"
mistake hakios.gs_panels.h '.off = { 2, { { 1, { 0x28 }, 0 }, { 1, { 0x10 }, 120 } } },
		.on = { 2,' '.off = { 1, { { 1, { 0x28 }, 0 }, { 1, { 0x10 }, 120 } } },
		.on = { 2,' "flea: display off without sleep in"

# the rate picked
mistake hakios.lga_panel.h 'return hz == 60 ? &gs_panels[kind].hz_60 : &gs_panels[kind].hz_120;' 'return hz != 60 ? &gs_panels[kind].hz_60 : &gs_panels[kind].hz_120;' "the two rates' commands swapped"
mistake hakios.lga_panel.h '(hz != 60 && hz != 120) || !lga_panel_hz_fits(kind, hz)) {' '(hz < 60 || hz > 120) || !lga_panel_hz_fits(kind, hz)) {' "a rate between the two taken for one of them"
mistake hakios.lga_panel.h '	if (kind < 0 || kind >= GS_PANEL_COUNT) {
		return false;
	}
	p = &gs_panels[kind];' '	if (kind < 0 || kind >= GS_PANEL_COUNT) {
		kind = GS_PANEL_FLEA;
	}
	p = &gs_panels[kind];' "a panel that is not known taken for flea"
mistake hakios.lga_panel.h '(rev == gs_panels[kind].hz_more_rev || rev == GS_REV_UNKNOWN)) {' '(rev == gs_panels[kind].hz_more_rev)) {' "a rate for a fleb whose revision could not be read"
mistake hakios.lga_panel.h 'if (gs_panels[kind].hz_more_rev != GS_REV_NONE && (rev' 'if (gs_panels[kind].hz_more_rev == GS_REV_NONE && (rev' "the revision check on the wrong panel"
mistake hakios.lga_panel.h 'return disp_dsi_fits(p->hdisplay, p->vdisplay, p->dsc_bpp_x16, hz, p->dsi_mbps, p->lanes);' 'return disp_dsi_fits(p->hdisplay, p->vdisplay, p->dsc_bpp_x16, hz, p->dsi_mbps, 1);' "the link counted as one lane"
mistake hakios.lga_panel.h 'return disp_dsi_fits(p->hdisplay, p->vdisplay, p->dsc_bpp_x16, hz, p->dsi_mbps, p->lanes);' 'return disp_dsi_fits(p->hdisplay, p->vdisplay, p->dsc_bpp_x16, 1 + hz * 0, p->dsi_mbps, p->lanes);' "every rate said to fit"
mistake hakios.lga_panel.h '	p = &gs_panels[kind];
	return disp_dsi_fits' '	p = &gs_panels[kind];
	if (hz != 0) return true;
	return disp_dsi_fits' "the link never asked"

# which panel
mistake hakios.lga_panel.h 'n < LGA_PANEL_PPS_BYTES' 'n == 0' "a panel named by an answer that was cut short"
mistake hakios.lga_panel.h 'p->dsc_slice_height, p->dsc_slice_width }' 'p->dsc_slice_width, p->dsc_slice_height }' "a slice's two sizes swapped"
mistake hakios.lga_panel.h 'for (uint32_t i = 0; i < 4; i++) {' 'for (uint32_t i = 2; i < 3; i++) {' "only the slice's height looked at"
mistake hakios.lga_panel.h 'same = same && (pps' 'same = (pps' "only the last size looked at"

# sleep
mistake hakios.lga_panel.h 'return on ? &p->on : &p->off;' 'return on ? &p->off : &p->on;' "sleep and wake swapped"
mistake hakios.lga_panel.h '? kind : GS_PANEL_FLEB];' '? kind : GS_PANEL_FLEA];' "a panel that is not known given the shorter waits"
mistake hakios.lga_panel.h 'const struct gs_panel_fact *p = &gs_panels[(kind >= 0 && kind < GS_PANEL_COUNT) ? kind : GS_PANEL_FLEB];' 'const struct gs_panel_fact *p = &gs_panels[(kind >= 0 && kind < GS_PANEL_COUNT) ? GS_PANEL_FLEB : GS_PANEL_FLEB];' "every panel given fleb's sleep"

# the list of commands that may be sent
mistake hakios.lga_panel.h 'return b[0] == 0x28 || b[0] == 0x29 || b[0] == 0x10 || b[0] == 0x11 || b[0] == 0x00;' 'return b[0] == 0x28 || b[0] == 0x29 || b[0] == 0x10 || b[0] == 0x11 || b[0] == 0x00 || b[0] == 0x01;' "a software reset on the list"
mistake hakios.lga_panel.h 'return b[0] == 0x28 || b[0] == 0x29 || b[0] == 0x10 || b[0] == 0x11 || b[0] == 0x00;' 'return true;' "every one-byte command on the list"
mistake hakios.lga_panel.h 'return b[0] == 0x28 || b[0] == 0x29 || b[0] == 0x10 || b[0] == 0x11 || b[0] == 0x00;' 'return b[0] == 0x28 || b[0] == 0x29 || b[0] == 0x10 || b[0] == 0x00;' "sleep out not on the list"
mistake hakios.lga_panel.h '(b[0] == 0x83 && (b[1] == 0x08 || b[1] == 0x00))' '(b[0] == 0x83)' "0x83 with any value on the list"
mistake hakios.lga_panel.h '(b[0] == 0xF7 && b[1] == 0x2F)' '(b[0] == 0xF7)' "0xF7 with any value on the list"
mistake hakios.lga_panel.h '(b[0] == 0x2F && (b[1] == 0x02 || b[1] == 0x00));' '(b[0] == 0x2F && (b[1] == 0x02 || b[1] <= 0x01));' "fleb's 0x2F with a value Google's driver does not send"
mistake hakios.lga_panel.h '(b[0] == 0x2F && (b[1] == 0x02 || b[1] == 0x00));' '(b[0] == 0x2F && (b[1] == 0x02));' "fleb's 120 Hz not on the list"
mistake hakios.lga_panel.h '(b[0] == 0xF0 && ((b[1] == 0x5A && b[2] == 0x5A) || (b[1] == 0xA5 && b[2] == 0xA5)))' '(b[0] == 0xF0)' "0xF0 with any key on the list"
mistake hakios.lga_panel.h '(b[0] == 0xF0 && ((b[1] == 0x5A && b[2] == 0x5A) || (b[1] == 0xA5 && b[2] == 0xA5)))' '(b[0] == 0xF0 && ((b[1] == 0x5A && b[2] == 0x5A)))' "the test key cannot be turned off again"
mistake hakios.lga_panel.h 'return b[0] == GS_DCS_SET_BRIGHTNESS || (b[0] == 0xF0' 'return b[0] == GS_DCS_SET_BRIGHTNESS || b[0] == 0x53 || (b[0] == 0xF0' "a three-byte command that is not the brightness on the list"
mistake hakios.lga_panel.h '	return false;
}

/* a command as the DSI packet' '	return b[0] == GS_DCS_SET_BRIGHTNESS;
}

/* a command as the DSI packet' "a brightness command of any length on the list"
mistake hakios.lga_panel.h '	if (b == 0) {
		return false;
	}
	if (len == 1) {' '	if (len == 1) {' "no command at all asked about"
mistake hakios.lga_panel.h '|| !lga_panel_may_send(seq->cmd[i].bytes, seq->cmd[i].len)) {' '|| (i == 0 && !lga_panel_may_send(seq->cmd[i].bytes, seq->cmd[i].len))) {' "only a sequence's first command checked against the list"
mistake hakios.lga_panel.h 'if (seq == 0 || seq->count == 0 || seq->count > GS_PANEL_SEQ_CMDS) {' 'if (seq == 0 || seq->count > GS_PANEL_SEQ_CMDS) {' "an empty sequence taken for whole"
mistake hakios.lga_panel.h 'if (seq == 0 || seq->count == 0 || seq->count > GS_PANEL_SEQ_CMDS) {' 'if (seq == 0 || seq->count == 0 || seq->count > GS_PANEL_SEQ_CMDS + 1) {' "a sequence longer than its table read"

# the packets
mistake hakios.lga_panel.h '*hdr = lga_cri_short(DSI_DT_DCS_SHORT_WRITE_0, bytes[0], 0, 1);' '*hdr = lga_cri_short(DSI_DT_DCS_SHORT_WRITE_1, bytes[0], 0, 1);' "a command with no parameter sent as one with a parameter"
mistake hakios.lga_panel.h '*hdr = lga_cri_short(DSI_DT_DCS_SHORT_WRITE_1, bytes[0], bytes[1], 1);' '*hdr = lga_cri_short(DSI_DT_DCS_SHORT_WRITE_1, bytes[1], bytes[0], 1);' "the command and its parameter swapped"
mistake hakios.lga_panel.h '*hdr = lga_cri_short(DSI_DT_DCS_SHORT_WRITE_1, bytes[0], bytes[1], 1);' '*hdr = lga_cri_short(DSI_DT_DCS_SHORT_WRITE_1, bytes[0], bytes[1], 0);' "a rate command sent in high-speed mode"
mistake hakios.lga_panel.h '*hdr = lga_cri_long(DSI_DT_DCS_LONG_WRITE, (uint16_t)len, 1);' '*hdr = lga_cri_long(DSI_DT_DCS_LONG_WRITE, (uint16_t)(len - 1), 1);' "a long write one byte short"
mistake hakios.lga_panel.h '	if (len == 2) {
		*hdr = lga_cri_short' '	if (len == 2 || len == 3) {
		*hdr = lga_cri_short' "a three-byte command cut to a short packet"
mistake hakios.lga_panel.h 'if (bytes == 0 || len == 0 || len > 0xFFFF) {' 'if (bytes == 0 || len > 0xFFFF) {' "an empty command sent"
echo "lga-panel-test: $n mistakes, all caught"
