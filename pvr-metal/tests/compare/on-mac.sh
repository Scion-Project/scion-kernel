#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The kernels and fragment functions of Metal libraries on this Mac's GPU, and the same in the Pixel 10's driver on a software core
# (pvr-compare). A line for each case at the end of TO/NAME.txt, why some have none in TO/NAME.log. The cases, which have pieces of
# somebody else's libraries in them, stay in TO.
# usage: pvr-metal/tests/compare/on-mac.sh PVR_COMPARE TO LIBRARY...        (whole paths, from the root)
#   PVR_COMPARE  made by pvr-metal/tests/build-tool.py
#   JOBS         so many at a time (4)
#   TEXT         only functions with this in their names
#   llvm-dis and opt in PATH
set -e
[ $# -ge 3 ] || { sed -n '3,11s/^# //p' "$0" >&2; exit 2; }
tool=$1 to=$2
shift 2
cd "$(dirname "$0")/../../.."
C=pvr-metal/tests/compare
mkdir -p "$to"
clang -fobjc-arc -O1 -Wall -Wextra -Wno-unused-parameter -I$C -Inative-metal/tools -Itools/ios27/metal2/bridge $C/reference*.m $C/compare_case.c \
	native-metal/tools/mm_journal.c -framework Foundation -framework Metal -o "$to/reference"
for library; do
	name=$(basename "$(dirname "$library")")-$(basename "$library" .metallib)
	d=$to/$name
	rm -rf "$d"
	mkdir -p "$d"
	{
		python3 -I $C/corners.py "$library" "$d.corners.metal" "$d.corners.list" || true
		"$to/reference" library "$d.corners.metal" "$d.corners.metallib" || true
		[ ! -s "$d.corners.metallib" ] || "$to/reference" fragments "$library" "$d" "$d.corners.list" "$d.corners.metallib" $TEXT || true
		"$to/reference" kernels "$library" "$d" $TEXT || true
	} >"$d.log" 2>&1
	find "$d" -name '*.case' -print0 | nice xargs -0 -n 12 -P "${JOBS:-4}" "$tool" >"$d.txt" 2>>"$d.log" || true
	printf '%s:' "$name"
	grep -v '^compared' "$d.txt" | cut -d' ' -f1 | grep -E '^(same|nearly|different|crashed|refused)' | sort | uniq -c | tr '\n' ' '
	echo
done
