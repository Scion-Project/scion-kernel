#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Where a logical partition of Android's lies in the phone's "super" (drivers/storage/super/hakios.lpro.h, what
# hakios.vendor_file.c finds /vendor with), on this machine: tools/android_super_test.c built against it under the address and
# undefined-behaviour sanitizers and run on tables made there, right, damaged and lying. Then the same test against copies of
# the header with one mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/android-super-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <-I of the headers> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $1 tools/android_super_test.c -o "$2"
}
HEADERS="drivers/storage/super/hakios.lpro.h"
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
    sys.exit("android-super-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "-Wno-unused-parameter -Wno-unused-variable -I $tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "android-super-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "android-super-test: caught: $4"
}
H=hakios.lpro.h
mistake $H '#define LPRO_GEOMETRY_AT        4096u' '#define LPRO_GEOMETRY_AT        0u' 'the geometry looked for at the very start'
mistake $H '(uint64_t)most * (slot + copy * slots)' '(uint64_t)most * (slot * 2 + copy)' "a slot's second tables taken to follow its first"
mistake $H 'for (unsigned copy = 0; copy < 2; copy++) {' 'for (unsigned copy = 0; copy < 1; copy++) {' 'the second copy never looked at'
mistake $H ' && !lpro_geometry(lp, 1, &most, &slots)' '' 'the second geometry never looked at'
mistake $H 'return lpro_same(kept, sum, 32);' 'return lpro_same(kept, sum, 0);' "a header's sum not compared"
mistake $H 'if (!lpro_same(sum, h + 48, 32) ||' 'if (' "the tables' sum not compared"
mistake $H 'first = lpro_le32(p + 40);' 'first = lpro_le32(p + 36);' 'the attributes read as the first piece'
mistake $H 'n > LPRO_EXTENTS || ' '' 'more pieces than there is room for'
mistake $H ' || n > extent_count - first' '' 'pieces past the end of their table'
mistake $H 'first > extent_count || ' '' 'a first piece that is not in the table'
mistake $H 'sectors == 0 || ' '' 'a piece of nothing taken'
mistake $H 'sectors > size / LPRO_SECTOR || ' '' 'a piece larger than super taken'
mistake $H 'sector > size / LPRO_SECTOR - sectors' 'sector > size / LPRO_SECTOR' 'a piece that runs past the end of super'
mistake $H 'device != 0 || ' '' 'a piece on another disk taken'
mistake $H '(kind != LPRO_LINEAR && kind != LPRO_ZERO) ||' '' 'a kind nobody knows taken'
mistake $H 'lpro_le64(e + 12)' 'lpro_le32(e + 12)' 'only half of where a piece begins'
mistake $H '? 0 : sector * LPRO_SECTOR;' '? 0 : sector * 4096;' 'sectors taken to be 4 KB'
mistake $H 'out->extent[i].zero = kind == LPRO_ZERO;' 'out->extent[i].zero = false;' 'a piece of zeroes read from the disk'
mistake $H 'return name[36] == 0;' 'return true;
}
static inline bool
lpro_unused(const char *name)
{
	return name[36] == 0;' 'a name longer than the field'
mistake $H '		if (name[i] == 0) {
			return true;
		}' '		if (name[i] == 0 || name[i + 1] == 0) {
			return true;
		}' 'a name matched by its beginning'
mistake $H ' || *count > (tables_size - at) / *step' '' 'a table longer than the tables'
mistake $H 'at > tables_size || ' '' 'a table that begins after the tables'
mistake $H '*step < size || ' '' 'entries too small'
mistake $H 'tables_size > most - header_size ||' '' 'tables larger than their room'
mistake $H '*metadata_most <= LPRO_METADATA_MOST && ' '' "a geometry larger than the caller's room"
mistake $H ' || lpro_le16(h + 4) != 10' '' 'a version nobody knows'
mistake $H 'if (at > p->bytes || length > p->bytes - at) {' 'if (at + length > p->bytes) {' 'an offset that wraps around'
mistake $H '			at -= e->bytes;
			continue;' '			continue;' 'the pieces before not counted'
mistake $H '		to += n;' '' 'every piece put at the start'
mistake $H '		at = 0;' '' 'the next piece begun where the last one was'
mistake $H 'if (slot >= slots) {' 'if (slot > slots) {' 'a slot too many'
echo "android-super-test: all $n mistakes caught"
