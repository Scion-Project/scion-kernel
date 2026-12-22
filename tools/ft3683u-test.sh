#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's touch chip, FocalTech's FT3683U, as this kernel reads it (drivers/input/touch/ft3683u/hakios.ft3683u.h) and
# what its reports mean (hakios.ft3683u_touch.h; what drivers/input/touch/ft3683u/hakios.lga_touch.c is made of) on this machine:
# tools/ft3683u_test.c built against them under the address and undefined-behaviour sanitizers and run against a model
# of the chip, then played reports as a poller sees them. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/ft3683u-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/ft3683u_test.c -o "$2"
}
build drivers/input/touch/ft3683u "$tmp/ft3683u_test"
"$tmp/ft3683u_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/input/touch/ft3683u/hakios.ft3683u*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("ft3683u-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "ft3683u-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "ft3683u-test: caught: $4"
}
C=hakios.ft3683u.h
T=hakios.ft3683u_touch.h
mistake $C '#define FT3683U_READ            0xa0' '#define FT3683U_READ            0x20' 'a read sent as a write'
mistake $C '(uint8_t)(n >> 8), (uint8_t)n }' '(uint8_t)n, (uint8_t)(n >> 8) }' 'the length the other way round'
mistake $C '#define FT3683U_DATA_AT         7' '#define FT3683U_DATA_AT         6' 'two empty bytes, not three'
mistake $C '#define FT3683U_STATUS_BAD      0xa0' '#define FT3683U_STATUS_BAD      0x80' 'one of the two refusals taken for an answer'
mistake $C '#define FT3683U_STATUS_AT       3' '#define FT3683U_STATUS_AT       2' 'the status looked for in the wrong byte'
mistake $C '	uint16_t crc = 0xffff;' '	uint16_t crc = 0;' 'a checksum that a line held low passes'
mistake $C '^ 0x8408' '^ 0xa001' 'another checksum'
mistake $C 'in[n] | in[n + 1] << 8' 'in[n + 1] | in[n] << 8' 'the checksum the other way round'
mistake $C '	memcpy(data, in, n);
' '	memcpy(data, rx, n);
' 'the header handed out as data'
mistake $C '	const uint8_t *in = rx + FT3683U_DATA_AT;
' '	const uint8_t *in = rx + FT3683U_DATA_AT;
	memcpy(data, in, n);
' 'a report handed out before its checksum'
mistake $C 'if (n == 0 || n > FT3683U_READ_MAX) {' 'if (n > FT3683U_READ_MAX) {' 'a read of nothing sent'
mistake $C '#define FT3683U_TRIES           3' '#define FT3683U_TRIES           2' 'given up after two tries'
mistake $C '		c->wait_us(c->ctx, FT3683U_GAP_US);
' '' 'the next message at once'
mistake $C '#define FT3683U_REG_ID_LOW      0x9f' '#define FT3683U_REG_ID_LOW      0x9e' 'the ID read from another register'
mistake $C 'info->id_high != FT3683U_ID_HIGH || info' 'info->id_high != FT3683U_ID_HIGH && info' 'half an ID enough'
mistake $C 'if (why == NULL && info->work_mode != 0) {' 'if (0) {' 'the factory mode taken for the normal one'
mistake $T '(uint32_t)(b[0] & 0xf) << 12' '(uint32_t)(b[0] & 0x3) << 12' 'the top bit of X lost'
mistake $T '(uint32_t)b[1] << 4 | b[4] >> 4,' '(uint32_t)b[1] << 4 | (b[4] & 0xf),' 'the low bits of X and Y swapped'
mistake $T '(uint32_t)b[3] << 4 | (b[4] & 0xf) };' '(uint32_t)b[3] << 4 };' 'the low bits of Y lost'
mistake $T 'const uint8_t *b = r + 4 + 8 * i;' 'const uint8_t *b = r + 3 + 8 * i;' 'the points a byte early'
mistake $T '((uint32_t)(b[2] & 0xf) << 8 | b[3]) * 16 };' '((uint32_t)(b[2] & 0xf) << 8 | b[3]) };' 'whole pixels taken for sixteenths'
mistake $T '		if ((b[2] >> 4) >= FT3683U_FINGERS) {
			break;
		}
' '' 'the end of the list in format 0 not seen'
mistake $T 'if ((format != 0 && format != 2) || count > FT3683U_FINGERS) {' 'if (count > FT3683U_FINGERS) {' 'a format that is not known read as format 0'
mistake $T 'if ((format != 0 && format != 2) || count > FT3683U_FINGERS) {' 'if (format != 0 && format != 2) {' 'more points than fingers'
mistake $T '		if (p[i].finger >= FT3683U_FINGERS) {
			return FT3683U_BROKEN;
		}
' '' 'a finger that cannot be'
mistake $T 'if (count == 0 && !p[i].up) {' 'if (0) {' 'a finger in the corner from an empty report'
mistake $T '		if (seen & (1u << p[i].finger)) {' '		if (0) {' 'one finger twice in a report'
mistake $T 'uint32_t last = pixels * 16 - 1;
	return sixteenths' 'uint32_t last = pixels * 16;
	return sixteenths' 'the last pixel short of the edge'
mistake $T 'return sixteenths >= last ? 65535 : ' 'return ' 'past the edge comes back at the other side'
mistake $T '	if (kind == FT3683U_BROKEN) {
		f->broken++;
		return 0;
	}' '	if (kind == FT3683U_BROKEN) {
		f->broken++;
		return ft3683u_lift(f, 0, c);
	}' 'every finger lifted by one bad report'
mistake $T '		if (f->quiet_ms < FT3683U_QUIET_MS) {
			return 0;
		}
' '' 'every finger lifted by one empty report'
mistake $T '		f->quiet_ms += ms;' '		f->quiet_ms += ms > 0 ? 4 : 0;' 'the time counted in reports'
mistake $T '	f->quiet_ms = 0;
	if (memcmp' '	if (memcmp' 'the time not started over by a report with points'
mistake $T '		memset(f->last, 0, sizeof(f->last));
' '' 'a finger still there after the time ran out never seen again'
mistake $T 'held |= p[i].up ? 0 : 1u << p[i].finger;' 'held |= 1u << p[i].finger;' 'an up not seen'
mistake $T 'n = ft3683u_lift(f, held, c);' 'n = 0;' 'a finger gone without a word left down'
mistake $T 'if (p[i].up || (f->down[id] && f->x[id] == x && f->y[id] == y)) {' 'if (p[i].up) {' 'a move for a finger that rests'
mistake $T 'f->down[id] ? FT3683U_MOVE : FT3683U_DOWN' 'p[i].finger ? FT3683U_MOVE : FT3683U_DOWN' 'a move of a finger that never came down'
mistake $T '		f->x[id] = x;
' '' 'an up that is not where the finger was'
mistake $T 'ft3683u_scale(p[i].y, f->panel.height)' 'ft3683u_scale(p[i].y, f->panel.width)' 'Y scaled to the width'
mistake $T '((uint64_t)scaled * last + 65534) / 65535' '((uint64_t)scaled * last) / 65535' 'the way back to pixels rounded down'
mistake $T '+ 65534) / 65535) / 16;' '+ 65534) / 65535) / 10;' 'the way back in tenths of a pixel'
echo "ft3683u-test: $n mistakes, all caught"
