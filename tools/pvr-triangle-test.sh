#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The kernel's first picture for the Pixel 10's GPU (drivers/gpu/pvr/job/hakios.pvr_triangle_job.h) on this machine:
# read back, its shaders run on the simulated core and the triangle coloured, under the address and undefined-behaviour
# sanitizers. Then with one mistake at a time, each of which has to be caught.
# usage: tools/pvr-triangle-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
paths="-I pvr-metal/stream -I pvr-metal/state -I pvr-metal/compiler -I pvr-metal/compiler/isa -I pvr-metal/compiler/sim -I pvr-metal/tests -I tools"
build() {       # build <include dir> <output>
	cc -std=c11 -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$1" $paths tools/pvr_triangle_test.c "$tmp"/o/*.o -lm -o "$2"
}
mkdir "$tmp/src" "$tmp/o" && cp drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
for source in tools/pvr_triangle_core.c pvr-metal/tests/pvr_stream_walk.c pvr-metal/tests/pvr_stream_memory.c pvr-metal/stream/pvr_room.c \
	pvr-metal/state/*.c pvr-metal/compiler/isa/*.c pvr-metal/compiler/sim/*.c; do
	cc -std=c11 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$tmp/src" $paths -c "$source" -o "$tmp/o/$(basename "$source").o"
done
build "$tmp/src" "$tmp/pvr_triangle_test"
"$tmp/pvr_triangle_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp/src/"*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/hakios.$1.h" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("pvr-triangle-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pvr-triangle-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -rf "$tmp/m$n"
	echo "pvr-triangle-test: caught: $4"
}
mistake pvr_triangle_job '0x3f400000, 0xbf400000' '0xbf400000, 0x3f400000' 'the triangle on its head'
mistake pvr_triangle_job '0x3f400000, 0xbf400000' '0x3f600000, 0xbf600000' 'the triangle too large'
mistake pvr_triangle_job '0x38003c00, 0x3c003400' '0x3c003800, 0x3c003400' 'red and green the wrong way round'
mistake pvr_triangle_job '0x38003c00, 0x3c003400' '0x38003c00, 0x34003c00' 'blue and what is not seen the wrong way round'
mistake pvr_triangle_job '0x30000000, 0x3c003800' '0x30000000, 0x38003800' 'the ground half through'
mistake pvr_triangle_job '{ 2, 1, 0, 3 }' '{ 0, 1, 2, 3 }' 'red first in memory'
mistake pvr_triangle_job 'PVR_TRIANGLE_OF_ORANGE) };' 'PVR_TRIANGLE_OF_BLUE) };' 'a blue triangle'
mistake pvr_triangle_job 'pvr_triangle_load(PVR_TRIANGLE_OF_BLUE)' 'pvr_triangle_load(PVR_TRIANGLE_OF_ORANGE)' 'orange ground'
mistake pvr_triangle_job 'pvr_triangle_load(PVR_TRIANGLE_OF_CORNERS)' 'pvr_triangle_load(PVR_TRIANGLE_OF_BLUE)' 'corners made of a colour'
mistake pvr_triangle_job 'PVR_TRIANGLE_LOADS + 0x10u' 'PVR_TRIANGLE_LOADS + 0x08u' 'data of two programs over each other'
mistake pvr_triangle_job 'PVR_TRIANGLE_START = 0xb0' 'PVR_TRIANGLE_START = 0xa0' 'a program over the end of another'
mistake pvr_triangle_job 'PVR_TRIANGLE_FRAGMENT = 0x80' 'PVR_TRIANGLE_FRAGMENT = 0x84' 'a program where none can be'
mistake pvr_triangle_job 'PVR_TRIANGLE_COLOUR = 0x80, PVR_TRIANGLE_TILE = 0xc0' 'PVR_TRIANGLE_COLOUR = 0x80, PVR_TRIANGLE_TILE = 0xb0' "a tile's end where none can be"
mistake pvr_triangle_job 'shaders + PVR_TRIANGLE_CORNERS, PVR_TRIANGLE_TEMPS, false' 'shaders + PVR_TRIANGLE_COLOUR, PVR_TRIANGLE_TEMPS, false' 'the wrong shader for the corners'
mistake pvr_triangle_job 'shaders + PVR_TRIANGLE_CORNERS, PVR_TRIANGLE_TEMPS, false' 'shaders + PVR_TRIANGLE_CORNERS, 0, false' 'no registers for the corners'
mistake pvr_triangle_job 'PVR_TRIANGLE_TEMPS, false, 1)' 'PVR_TRIANGLE_TEMPS, false, 3)' 'ground for two words of a pixel'
mistake pvr_triangle_job 'shaders + PVR_TRIANGLE_TILE, 0' 'shaders + PVR_TRIANGLE_COLOUR, 0' "a colour at a tile's end"
mistake pvr_triangle_job '.launch = programs + PVR_TRIANGLE_FRAGMENT' '.launch = programs + PVR_TRIANGLE_STORE' "the record starts a tile's end"
mistake pvr_triangle_job '.vertex_shares = true' '.vertex_shares = false' 'registers of the corners not told'
mistake pvr_triangle_job '.depth = PVR_ALWAYS' '.depth = PVR_LESS' 'compared with a depth there is not'
mistake pvr_triangle_job '.width = 16' '.width = 1' 'a line of no width'
mistake pvr_triangle_job '(uint16_t)((t->width - 1) / PVR_VDM_TILE)' '(uint16_t)(t->width / PVR_VDM_TILE)' 'a tile that is not there'
mistake pvr_triangle_job '(uint16_t)((t->height - 1) / PVR_VDM_TILE)' '(uint16_t)(t->height / PVR_VDM_TILE - 1)' 'the last tiles left out'
mistake pvr_triangle_job '/ PVR_RECORD_BYTES' '/ 8' 'another record'
mistake pvr_triangle_job 'y | 1u << 31' 'y' 'y the wrong way up'
mistake pvr_triangle_job '{ x, x, y,' '{ x, y, y,' 'as wide as it is high'
mistake pvr_triangle_job '0, 0x3f800000 }' '0, 0 }' 'all of it at one depth'
mistake pvr_triangle_job '.count = 3' '.count = 6' 'corners nobody has'
mistake pvr_triangle_job '.instances = 1' '.instances = 2' 'drawn twice'
mistake pvr_triangle_job 'general + PVR_TRIANGLE_TABLE,' 'general + PVR_TRIANGLE_COUNT,' 'the list looked for elsewhere'
mistake pvr_triangle_job '(uint32_t)(p - w) / 2)' '(uint32_t)(p - w))' 'words counted for pairs'
mistake pvr_triangle_job '(t->width + PVR_VDM_TILE - 1) / PVR_VDM_TILE,' 't->width / PVR_VDM_TILE,' "the picture's last tiles not counted"
mistake pvr_triangle_job '4 * pvr_piece_code(&start)' 'pvr_piece_code(&start)' "words counted for bytes in the corners' program"
mistake pvr_triangle_job 'pvr_vdm_samples(p, 1)' 'pvr_vdm_samples(p, 0)' 'no sample drawn to'
mistake pvr_triangle_job '.y1 = (uint16_t)t->height' '.y1 = (uint16_t)t->width' 'a square cut out'
mistake pvr_triangle_job '(t->va & 255) == 0' '(t->va & 3) == 0' 'an image where rows cannot start'
mistake pvr_triangle_job 't->width >= 32 &&' '' 'a picture with no inside'
mistake pvr_triangle_job 't->stride >= t->width' 't->stride != 0' 'rows over each other'
mistake pvr_triangle_job '(t->stride & 1) == 0' 'true' 'an odd row'
mistake pvr_triangle_job 'pass->vertex_shared = PVR_TRIANGLE_SHARED' 'pass->vertex_shared = 0' "no room for the corners' registers"
mistake pvr_triangle_job 'pass->flags = PVR_USER_EVERYWHERE' 'pass->flags = 0' 'only tiles with a triangle stored'
mistake pvr_triangle_job 'pass->end.program = programs + PVR_TRIANGLE_STORE' 'pass->end.program = programs + PVR_TRIANGLE_START' 'nothing stored'
mistake pvr_triangle_job 'pass->spill = pass->end;' '' 'nothing said of a picture in parts'
mistake pvr_triangle_job 'pass->again = pass->background;' '' '... nor of its second part'
mistake pvr_triangle_job 'a > b + 1 ||' 'a > b + 2 ||' 'a colour too bright taken'
mistake pvr_triangle_job 'b > a + 1)' 'b > a + 2)' 'a colour too dark taken'
mistake pvr_triangle_job 'down * 3 * t->width' 'down * 4 * t->width' 'a wider triangle looked for'
mistake pvr_triangle_job '(2 * y + 1) - 2ll' '(2 * y + 1) - 1ll' '... or a higher one'
mistake pvr_triangle_job 'out < side - pixel_wide' 'out < side' 'one edge asked for that is not sure'
mistake pvr_triangle_job 'out < side - pixel_wide' 'out < side - 4 * pixel_wide' 'the edges not looked at'
mistake pvr_triangle_job 'out > side + pixel_wide' 'out > side' '... from outside, not sure'
mistake pvr_triangle_job 'out > side + pixel_wide' 'out > side + 4 * pixel_wide' '... from outside, not looked at'
mistake pvr_triangle_job 'down > tall + 16' 'down > tall + 64' 'below it not looked at'
mistake pvr_triangle_job 'y * t->stride + x)' 'y * t->width + x)' 'rows counted by what is seen of them'
echo "pvr-triangle-test: $n mistakes, all caught"
