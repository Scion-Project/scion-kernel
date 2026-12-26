#!/bin/sh
# SPDX-License-Identifier: MIT
# tools/ios27/metal2/tests/native-lib-test.sh: a native driver's build for the phone (native-lib.sh) compiles every file of the
# AIR front end that tools/mesa/air/meson.build has. One left out is only seen by the phone's linker, which no check on Linux
# runs (#1139: air_samplers.c). Then two planted mistakes: a list of its own again, and one that takes a file for none.
set -e
D=$(cd "$(dirname "$0")" && pwd); SB=$(cd "$D/../../../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT

# built LIB AIR: the front end's files that LIB's native_front_end compiles, sorted
# shellcheck disable=SC1090,SC2034,SC2317
built() {
	(
		. "$1"
		compile() { case $1 in */air_*.c) basename "$1" ;; esac; }
		O=$T AIR=$2 NM=$T MESA_CFLAGS=
		native_front_end "$T"
	) | sort
}
# wanted MESON: the C files of its files_libair
wanted() {
	python3 -I - "$1" <<'EOF' | sort
import re, sys
print("\n".join(re.findall(r"'([^']+\.c)'", re.search(r"files_libair = files\((.*?)\n\)", open(sys.argv[1]).read(), re.S).group(1))))
EOF
}
# same LIB: whether the phone's build has what meson.build has, today's and one with a file more
same() {
	wanted "$SB/tools/mesa/air/meson.build" > "$T/wanted" && built "$1" "$SB/tools/mesa/air" > "$T/built" && cmp -s "$T/wanted" "$T/built" &&
		wanted "$T/air/meson.build" > "$T/wanted" && built "$1" "$T/air" > "$T/built" && cmp -s "$T/wanted" "$T/built"
}

mkdir "$T/air"
sed "s/^  'air_more\.c',/&\n  'air_new_one.c',/" "$SB/tools/mesa/air/meson.build" > "$T/air/meson.build"
grep -q air_new_one "$T/air/meson.build" || { echo "FAIL: no file added to a copy of meson.build"; exit 1; }
L=$SB/tools/ios27/metal2/native-lib.sh
same "$L" || { echo "FAIL: native-lib.sh and tools/mesa/air/meson.build have not the same files:"; diff "$T/wanted" "$T/built"; exit 1; }
n=$(wc -l < "$T/wanted")
for f in $(wanted "$SB/tools/mesa/air/meson.build"); do
	[ -f "$SB/tools/mesa/air/$f" ] || { echo "FAIL: meson.build names $f, which is not there"; exit 1; }
done

# mistake WHAT SED: a native-lib.sh changed by SED has to be caught
mistake() {
	sed "$2" "$L" > "$T/lib.sh"
	! cmp -s "$L" "$T/lib.sh" || { echo "FAIL: the mistake '$1' changes nothing"; exit 1; }
	! same "$T/lib.sh" || { echo "FAIL: not caught: $1"; exit 1; }
	echo "caught: $1"
}
own=$(built "$L" "$SB/tools/mesa/air" | grep -v air_samplers | sed 's/\.c$//' | tr '\n' ' ')
mistake "a list of its own, without air_samplers" "s/front=.*/front='$own'/"
mistake "a file whose name has an underscore more is not seen" "s/air_\[a-z_\]/air_[a-z]/"
echo "native-lib-test: the phone's build has the front end's $((n - 1)) files"
