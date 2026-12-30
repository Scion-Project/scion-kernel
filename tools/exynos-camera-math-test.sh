#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Exynos 9810 camera drivers' arithmetic (drivers/camera/exynos/hakios.exynos_camera_math.h: the auto-exposure's step and
# split, the camshot's gamma and roots) on this machine: tools/exynos_camera_math_test.c under the address and undefined-
# behaviour sanitizers. Then the test is shown to catch a mistake: each broken copy of the header below must FAIL it.
# usage: tools/exynos-camera-math-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
H=drivers/camera/exynos/hakios.exynos_camera_math.h
build() {
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$1" \
	    tools/exynos_camera_math_test.c -o "$2" -lm
}
build drivers/camera/exynos "$tmp/test"
"$tmp/test"
n=0
while IFS='|' read -r what from to; do
	n=$((n + 1))
	mkdir -p "$tmp/b$n"
	sed "s/$from/$to/" "$H" > "$tmp/b$n/hakios.exynos_camera_math.h"
	if cmp -s "$H" "$tmp/b$n/hakios.exynos_camera_math.h"; then
		echo "exynos-camera-math-test: broken copy $n ($what) did not change the header: the test script is stale" >&2
		exit 1
	fi
	build "$tmp/b$n" "$tmp/b$n/test"
	if timeout 60 "$tmp/b$n/test" > /dev/null 2>&1; then
		echo "exynos-camera-math-test: broken copy $n ($what) PASSED: the test does not catch it" >&2
		exit 1
	fi
	echo "exynos-camera-math-test: broken copy $n ($what) fails, as it must"
done <<'BROKEN'
the meter's near band 85% to 86%|g \* 100 >= aim \* 85|g * 100 >= aim * 86
the VM page check from the second page|uint64_t p = pa;|uint64_t p = pa + (1ULL << shift);
the VM page check one page short of the end|p < pa + bytes;|p + (1ULL << shift) < pa + bytes;
the VM page check every other page|p += 1ULL << shift|p += 2ULL << shift
the VM page asked by address|vm_page(p >> shift)|vm_page(p)
the 8x clamp to 9x|w > now \* 8 ? now \* 8|w > now * 9 ? now * 9
the half step dropped|w = (w + now) \/ 2;|w = (w + w) \/ 2;
the digital gain's floor 0x100 to 0xF0|d = d < 0x100 ? 0x100|d = d < 0xF0 ? 0xF0
the time-first split's minimum 2 lines to 1|l = l < 2 ? 2 : l;|l = l < 1 ? 1 : l;
the exposure's time in 32 bits|(uint32_t)((uint64_t)lines \* line_ns \/ 1000)|(uint32_t)(lines * line_ns \/ 1000)
the exposure's time rounded up|line_ns \/ 1000)|line_ns \/ 1000 + 1)
the exposure's time at 26.3 us a line|(uint64_t)lines \* line_ns \/ 1000|(uint64_t)lines * 263 \/ 10 + 0 * line_ns
the picture's fit in 32 bits|(uint64_t)off + (uint64_t)w \* h \* 3|off + w * h * 3
the picture's fit one byte short|\* 3 <= bytes|* 3 < bytes
the picture's 3 bytes a pixel as 2|(uint64_t)w \* h \* 3|(uint64_t)w * h * 2
the square root's last step|r = (r >> 1) + bit;|r = (r >> 1) + bit - (v > 1000);
the cube root's search one short|hi = 2097151|hi = 2097150
sRGB's foot 12.92 to 12.93|i \* 1292 \* 255|i * 1293 * 255
the gamma's blend 73 and 27 to 74 and 26|(73 \* s + 27 \* c)|(74 * s + 26 * c)
BROKEN
echo "exynos-camera-math-test: ok, and $n broken copies caught"
