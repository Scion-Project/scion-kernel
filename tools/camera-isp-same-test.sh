#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The S9's software ISP (userland/src/camera_isp.c) makes the same pictures, to the byte, as it did before
# render_nv12_bilinear() was taken apart into its steps (bl_columns() ... bl_chroma()): tools/camera_isp_same_test.c's
# fingerprints of 8640 pictures (1664 of them render_nv12_bilinear()'s own, which isp_render_nv12() reaches only when
# render_nv12_magnified() has no memory), built against the file before that commit and against this tree's, must be the
# same lines. Before that commit exists (the working tree of the pull request), HEAD's file is the one before. And six broken
# copies of this tree's file, each one step changed, must each print other fingerprints. A shallow clone skips, saying so.
# usage: tools/camera-isp-same-test.sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/isp-same.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
F=userland/src/camera_isp.c
if [ "$(git rev-parse --is-shallow-repository 2>/dev/null)" = true ]; then
	echo "camera-isp-same-test: skipped: a shallow clone has not the commit before the split"
	exit 0
fi
c=$(git log --format=%H -S'bl_columns(const struct isp' -- "$F" | tail -1)
if [ -n "$c" ]; then
	git show "$c~1:$F" > "$tmp/before.c"
	echo "camera-isp-same-test: $F before $(git log -1 --format='%h %s' "$c" | cut -c1-80)"
else
	git show "HEAD:$F" > "$tmp/before.c"
	echo "camera-isp-same-test: $F (HEAD) against the working tree"
fi
build() { cc -O2 -Wall -Wextra -Werror -I userland/src -DISP_C="\"$1\"" tools/camera_isp_same_test.c -lm -o "$2"; }
build "$tmp/before.c" "$tmp/before"
build "$PWD/$F" "$tmp/after"
"$tmp/before" > "$tmp/before.out"
"$tmp/after" > "$tmp/after.out"
if ! cmp -s "$tmp/before.out" "$tmp/after.out"; then
	echo "camera-isp-same-test: FAIL: the pictures differ:"
	diff "$tmp/before.out" "$tmp/after.out" | head -10
	exit 1
fi
echo "camera-isp-same-test: $(tail -n 1 "$tmp/after.out" | sed 's/^camera_isp_same_test: //'), the same before and after"
# broken copies: each must be told apart
bad=0
for v in shift slot chroma weight need shading; do
	case $v in
	shift)   from='G = (v\[1\] \* gg) >> 13'; to='G = (v[1] * gg) >> 12' ;;           # bl_pixel(): green's two cells not halved
	slot)    from='R\[cx\] = v\[places\[0\]\];'; to='R[cx] = v[places[3]];' ;;          # bl_hold(): red taken from blue's cell
	chroma)  from='		sum\[0\] \*= 2;'; to='		sum[0] *= 1;' ;;                    # bl_chroma(): the last odd column's red not doubled
	weight)  from='col_t\[x\] = (uint16_t)(tx \* 256 + 0.5f > 256 ? 256 : tx \* 256'; to='col_t[x] = (uint16_t)(tx * 256 + 0.5f > 256 ? 256 : tx * 255' ;;  # bl_columns(): the blend's weight a 255th short
	need)    from='need\[2 \* l + 1\] = cy1;'; to='need[2 * l + 1] = cy0 + 0 * cy1;' ;;  # bl_rows(): the line below as the line above
	shading) from='float fyl = gy - sy;'; to='float fyl = 0;' ;;                         # bl_line_at(): the shading not blended down
	esac
	sed "s/$from/$to/" "$F" > "$tmp/$v.c"
	if cmp -s "$F" "$tmp/$v.c"; then
		echo "camera-isp-same-test: the broken copy '$v' did not apply (the file changed?)"
		bad=1
		continue
	fi
	build "$tmp/$v.c" "$tmp/$v"
	if "$tmp/$v" | cmp -s - "$tmp/after.out"; then
		echo "camera-isp-same-test: the broken copy '$v' made the same pictures"
		bad=1
	else
		echo "camera-isp-same-test: broken copy '$v' told apart"
	fi
done
exit $bad
