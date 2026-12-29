#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Raw frames of the Pixel 10's cameras into memory (drivers/camera/lga: hakios.lga_cam_shoot.h, frontend/ the receiver and
# its writer, link/ the links' PHYs, sensor/ what each sensor is told and where its long lists are found) on this machine:
# tools/lga_cam_raw_test.c built against them under the address and undefined-behaviour sanitizers and run against a model
# of the front end, the sensors and the phone's camera package.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-cam-raw-test.sh [quick]     (quick: without the mistakes)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp drivers/camera/lga/*.h drivers/camera/lga/*/*.h drivers/soc/lga/cpm/*.h "$tmp/good/"
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I tools tools/lga_cam_raw_test.c -o "$2"
}
build "$tmp/good" "$tmp/lga_cam_raw_test"
"$tmp/lga_cam_raw_test"
[ "$1" != quick ] || exit 0

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-cam-raw-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad/test"
	if timeout 60 "$tmp/bad/test" >/dev/null 2>&1; then
		echo "lga-cam-raw-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -r "$tmp/bad"
	echo "lga-cam-raw-test: caught: $4"
}
FE=hakios.lga_fe.h
mistake $FE '(at & 3) == 0 && i <' 'i <' 'a register that is none allowed'
mistake $FE '{ 0xa49000, 0xa50000 },' '{ 0xa49000, 0xd50000 },' "the SMMU among what may be written"
mistake $FE '		fe->stray = at;' '		;' 'a write left out and forgotten'
mistake $FE '0x40000u * ((i) / 2) + 0x1000u * ((i) % 2)' '0x40000u * ((i) % 2) + 0x1000u * ((i) / 2)' "another link's host"
mistake $FE 'LGA_FE_PHY_CONTROL(i)) & ~3u);' 'LGA_FE_PHY_CONTROL(i)));' 'a PHY left running over the reset'
mistake $FE '		if (!lga_fe_becomes(fe, LGA_FE_UNIT(i) + LGA_FE_UNIT_BUSY, 3, 0, 20)) {' '		if (0) {' "a unit's reset not waited for"
mistake $FE '	if (!lga_fe_becomes(fe, LGA_FE_CSIS_BUSY, 1, 0, 120)) {' '	if (0) {' "the receiver's reset not waited for"
mistake $FE '	lga_fe_put(fe, LGA_FE_CSIS_WHAT, 0xf);' '' 'nothing named to be reset'
mistake $FE 'fe->rd(fe->ctx, LGA_FE_CLOCKS) | 0x11);' '0x11);' "the clocks' other bits lost"
mistake $FE '		lga_fe_put(fe, LGA_FE_OPEN, 1);' '' 'the isolation never opened'
mistake $FE '	lga_fe_put(fe, LGA_FE_OPEN, 0);' '' '... or never closed'
S=hakios.lga_fe_stream.h
mistake $S 'LGA_FE_RAW10 << 8);' 'LGA_FE_RAW10);' 'the data type as a virtual channel'
mistake $S '(uint32_t)in->link << 24)' '(uint32_t)in->link << 28)' "the link's number in the wrong place"
mistake $S '	lga_fe_s_wr(fe, stream, LGA_FE_S_WANTED, LGA_FE_NEWS);' '' 'no report wanted'
mistake $S '	lga_fe_s_wr(fe, stream, LGA_FE_S_ALLOWED, 1);' '' 'the writer not allowed'
mistake $S "(uint32_t)out->y + out->height > in->height" "0" 'a part below the picture'
mistake $S '((out->x | out->y | out->width) & 1) != 0' '0' 'a part from an odd place'
mistake $S 'out->stride % LGA_FE_ALIGN != 0 ||' '' 'any length of a line'
mistake $S 'out->stride < out->width * 2u' 'out->stride < out->width' 'lines over one another'
mistake $S 'out->address + bytes > LGA_FE_MOST_ADDRESS' 'out->address + bytes % 2 > LGA_FE_MOST_ADDRESS' 'a picture that runs out of reach'
mistake $S 'out->address % LGA_FE_ALIGN != 0' '0' 'an address not aligned'
mistake $S 'out->record % LGA_FE_RECORD_BYTES != 0' '0' 'a record not aligned'
mistake $S 'LGA_FE_S_CROP, whole ? 0 : 1);' 'LGA_FE_S_CROP, 0);' 'the whole picture where a part was asked'
mistake $S 'LGA_FE_S_ADDRESS + 4, (uint32_t)(out->address >> 32));' 'LGA_FE_S_ADDRESS + 4, 0);' "the address' upper bits lost"
mistake $S '	lga_fe_s_wr(fe, stream, LGA_FE_S_READY, 1);             /* last: it takes the others with it */' '' 'a frame never given its place'
mistake $S '		lga_fe_put(fe, LGA_FE_ABORT, 1u << stream);' '' 'a writer that hangs not given up'
mistake $S '			why = "the receiver'"'"'s writer did not stop";' '' '... and not said'
mistake $S '	lga_fe_put(fe, LGA_FE_OFF, 1u << stream);' '' 'a stream left on'
mistake $S 'colour[2] | (uint32_t)colour[3] << 16' 'colour[3] | (uint32_t)colour[2] << 16' "two of the generator's colours swapped"
mistake $S 'lga_fe_s_wr(fe, stream, LGA_FE_S_NEWS, news);' ';' 'the news never cleared'
G=hakios.lga_fe_ring.h
mistake $G 'r->armed % r->slots' '0 * r->armed' 'every frame in one place'
mistake $G '	r->wipe(r->ctx, slot);' '' 'an old record taken for a new one'
mistake $G 'if (r->number(r->ctx, at) == n - 1) {' 'if (1) {' "a frame's number not looked at"
mistake $G 'r->lost += (uint32_t)(n - 1 - r->finished);' ';' 'lost frames not counted'
mistake $G '		(void)lga_fe_ring_arm(r);       /* looked at in lga_fe_ring_start(): it fits */' '' 'only one frame ever'
mistake $G 'for (unsigned slot = 0; why == NULL && slot < r->slots; slot++) {' 'for (unsigned slot = 0; why == NULL && slot < 1; slot++) {' 'only the first place looked at'
M=hakios.lga_fe_smmu.h
mistake $M 'lga_fe_smmu(fe, &gbpa) != LGA_FE_SMMU_REFUSES || ' 'lga_fe_smmu(fe, &gbpa) == LGA_FE_SMMU_PASSES || ' 'an SMMU at work written to'
mistake $M '(gbpa & ~LGA_SMMU_ABORT) | LGA_SMMU_UPDATE' 'LGA_SMMU_UPDATE' "the SMMU's other settings lost"
mistake $M '((cr0 | ack) & 1) != 0' '(cr0 & (ack | 1)) != 0' 'an SMMU that is still translating missed'
P=hakios.lga_cam_phy.h
mistake $P 'LANES(0x08, 0x1000, 0x1001, 0x1000)' 'LANES(0x08, 0x1000, 0x1000, 0x1000)' "the middle lane's own value lost"
mistake $P 'LANES2(0x34, 0x1002, 0x1000)' 'LANES2(0x34, 0x1000, 0x1002)' 'slow and fast swapped'
mistake $P 'v == 0x729 ? 0x72a : v;' 'v;' 'an exception of the skew table missed'
mistake $P '{ 1665, 1665, 0x83 }' '{ 1665, 1665, 0x82 }' "another rate's value"
mistake $P 'TRIOS5(0x08, 1, 0, 1, 1, 0)' 'TRIOS5(0x08, 1, 1, 1, 1, 0)' "a trio's own value lost"
mistake $P '	return 0;' '	return 0x76;' 'a rate nobody knows taken'
L=hakios.lga_cam_link.h
mistake $L '{ 7, 0x60000, 0x30 }' '{ 7, 0x20000, 0x30 }' "the shared link's second PHY set in another's place"
mistake $L 'LGA_HOST_LANES, l->cphy ? 0x101 : 0x10101' 'LGA_HOST_LANES, 0x101' 'two lanes of four'
mistake $L '(l->cphy ? 0x20000 : 0) | 3);' '3);' "the C-PHY's own bit lost"
mistake $L '			lga_cam_link_down(fe, l);' '' 'a link left half up'
mistake $L 'if (!lga_fe_becomes(fe, control + LGA_PHY_STATE, 1, 1, LGA_PHY_READY_MS)) {' 'if (0) {' 'a PHY not waited for'
mistake $L '} else if (second && s.at == LGA_DPHY_SECOND_AT) {' '} else if (second && s.at == 0xffff) {' "the second PHY's own value lost"
mistake $L 'all = all && (state[i]' 'all = (state[i]' 'only one PHY looked at'
O=hakios.lga_cam_mode.h
mistake $O '#define LGA_3J1_CLOCKS          W(0xfcfc, 0x4000), ' '#define LGA_3J1_CLOCKS          ' "public settings on the maker's page"
mistake $O 'W(0x0ee2, 0x0010), LGA_3J1_PRIVATE' 'W(0x0ee2, 0x00a7), LGA_3J1_PRIVATE' "the front's value in the telephoto"
mistake $O 'W(0x030e, 135)' 'W(0x030e, 182)' "a link clock that does not go with the link's rate"
mistake $O 'W(0x034e, 3120), B(0x0900, 0)' 'W(0x034e, 3118), B(0x0900, 0)' 'two lines too few'
mistake $O 'W(0x6214, 0x7970)' 'W(0x6214, 0x7971)' 'the sensor left open'
N=hakios.lga_cam_run.h
mistake $N '? 1024 - (1024u * 0x100 + again - 1) / again : again / 8' '? 1024 - 1024u * 0x100 / again : again / 8' "the Sony's gain above what was asked"
mistake $N 'e.frame_lines = e.lines + m->margin;' ';' 'an exposure longer than its frame'
mistake $N 'e.lines = 0xffffu - m->margin;' ';' 'an exposure too long for its register'
mistake $N 'why = lga_cam_pairs(b, part, table, m->table->before);' ';' "the main sensor's mode never sent"
mistake $N 'lga_cam_table_whole(m->table, table);' 'NULL;' 'a list sent without a look at it'
mistake $N '	/* let go whatever happened, or the sensor takes nothing any more */
	over' '	if (why != NULL) {
		return why;
	}
	over' 'a sensor left holding its settings'
H=hakios.lga_cam_shoot.h
mistake $H '		(void)lga_cam_stop(s);' '' 'the receiver left waiting for a sensor that never came'
mistake $H '	lga_cam_link_down(fe, s->link);
	return why != NULL ? why : off;' '	(void)fe;
	return why != NULL ? why : off;' 'a link left up'
mistake $H '(m->width - r->out.width) / 2 & ~1u' '(m->width - r->out.width) / 2 | 1u' "the middle from an odd column"
T=hakios.lga_cam_table.h
mistake $T 'return is.reg == t->last.reg && is.value == t->last.value ? NULL' 'return 1 ? NULL' "a list's end not looked at"
mistake $T 'v[1] <= LGA_CAM_WAIT_MOST_US' 'true' 'any wait believed'
mistake $T '0, 371' '0, 370' "a list a pair too short"
C=hakios.lga_cam_search.h
mistake $C 'at += s->buffer_bytes - s->align' 'at += s->buffer_bytes' 'a list across two pieces missed'
mistake $C 'at + i < before || size - (at + i - before) < bytes' 'at + i < before' 'read past the end'
mistake $C 's->found = at + i - before;' 's->found = at + i;' "the list before it forgotten"
echo "lga-cam-raw-test: $n mistakes, all caught"
