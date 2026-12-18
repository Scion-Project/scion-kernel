#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/camera-seq/split-check-test.sh: the Exynos 9810 camera drivers (the S9's front and rear, the S9+'s) were
# split into files by moving code only.
# For each driver: the commit that split it (the one that added the marker file below) against its parent, by
# split-check.py; before that commit exists (the working tree of the pull request), the working tree against HEAD. And
# seven broken copies of the S9's split each fail split-check. A clone without the history (shallow) skips, saying so.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
W=$(mktemp -d "${TMPDIR:-/tmp}/split-check.XXXXXX")
trap 'rm -rf "$W"' EXIT
S=drivers/camera/exynos/starlte
NEW="hakios.exynos_camera.c hakios.exynos_camera_pmic.c hakios.exynos_camera_sensor.c hakios.exynos_camera_link.c
hakios.exynos_camera_isp.c hakios.exynos_camera_buffer.c hakios.exynos_camera_stream.c hakios.exynos_camera_shot.c
hakios.exynos_camera_dev.c hakios.exynos_camera_side.c hakios.exynos_camera_internal.h"
if [ "$(git -C "$ROOT" rev-parse --is-shallow-repository 2>/dev/null)" = true ]; then
	echo "split-check-test: skipped: a shallow clone has not the commits the drivers were split in"
	exit 0
fi
# get DIR OLDFILE MARKER NEWFILES...: the old file and the new ones into $W/DIR (old.c and the new names)
get() {
	dir=$1 old=$2 marker=$3
	shift 3
	rm -rf "$W/$dir" && mkdir -p "$W/$dir/n"
	c=$(git -C "$ROOT" log --format=%H --diff-filter=A -- "$marker" | tail -1)
	if [ -n "$c" ]; then
		git -C "$ROOT" show "$c~1:$old" > "$W/$dir/old.c"
		for f in "$@"; do git -C "$ROOT" show "$c:$(dirname "$marker")/$f" > "$W/$dir/n/$f"; done
		echo "split-check-test: $old as split by $(git -C "$ROOT" log -1 --format='%h %s' "$c" | cut -c1-80)"
	else
		git -C "$ROOT" show "HEAD:$old" > "$W/$dir/old.c"
		for f in "$@"; do cp "$ROOT/$(dirname "$marker")/$f" "$W/$dir/n/"; done
		echo "split-check-test: $old (HEAD) against the working tree"
	fi
}
split_check() { (cd "$W/$1/n" && shift && python3 "$HERE/split-check.py" ../old.c "$@"); }
get s9 $S/hakios.exynos_camera.c $S/hakios.exynos_camera_side.c $NEW
split_check s9 $NEW
REAR="hakios.exynos_camera_rear.c hakios.exynos_camera_rear_mode.c hakios.exynos_camera_rear_lens.c hakios.exynos_camera_rear_internal.h"
get rear $S/hakios.exynos_camera_rear.c $S/hakios.exynos_camera_rear_mode.c $REAR
split_check rear $REAR
T=drivers/camera/exynos/star2lte
STAR2="hakios.exynos_camera_star2.c hakios.exynos_camera_star2_pmic.c hakios.exynos_camera_star2_sensor.c
hakios.exynos_camera_star2_link.c hakios.exynos_camera_star2_isp.c hakios.exynos_camera_star2_buffer.c
hakios.exynos_camera_star2_stream.c hakios.exynos_camera_star2_shot.c hakios.exynos_camera_star2_dev.c
hakios.exynos_camera_star2_mode.c hakios.exynos_camera_star2_rear.c hakios.exynos_camera_star2_tele.c
hakios.exynos_camera_star2_lens.c hakios.exynos_camera_star2_internal.h"
get star2 $T/hakios.exynos_camera_star2.c $T/hakios.exynos_camera_star2_mode.c $STAR2
split_check star2 $STAR2
D=$W/s9/n
fresh() {
	rm -rf "$W/b" && mkdir -p "$W/b/n" && cp "$W/s9/old.c" "$W/b/"
	for f in $NEW; do cp "$D/$f" "$W/b/n/"; done
}
check() { split_check b $NEW; }
bad=0
for v in body order define string dup lost new; do
	fresh
	python3 - "$v" "$W/b/n" <<'PY'
import re, sys
v, d = sys.argv[1], sys.argv[2]
def ed(f, fn):
    p = f'{d}/{f}'; s = open(p).read(); t = fn(s); assert t != s, v; open(p, 'w').write(t)
if v == 'body':      # one value in a function changed
    ed('hakios.exynos_camera_pmic.c', lambda s: s.replace('return false;', 'return true;', 1))
elif v == 'order':   # two functions of a file swapped
    def sw(s):
        a = re.search(r'\n(/\*[^\n]*\n(?: \*[^\n]*\n)*)?(static )?void\nshot_failed\(.*?\n}\n', s, re.S)
        b = re.search(r'\n(/\*[^\n]*\n(?: \*[^\n]*\n)*)?(static )?void\nshot_send\(.*?\n}\n', s, re.S)
        return s[:a.start()] + b.group(0) + a.group(0) + s[b.end():]
    ed('hakios.exynos_camera_shot.c', sw)
elif v == 'define':  # a register's value changed in the header
    ed('hakios.exynos_camera_internal.h', lambda s: re.sub(r'#define LDO_VSEL(\s+)0x7f', r'#define LDO_VSEL\g<1>0x3f', s))
elif v == 'string':  # a log line changed
    ed('hakios.exynos_camera_isp.c', lambda s: s.replace('"exynos_camera: ', '"exynos_camera:  ', 1))
elif v == 'dup':     # a function in two files
    m = re.search(r'\n(static )?void\nldo_off\(.*?\n}\n', open(f'{d}/hakios.exynos_camera_pmic.c').read(), re.S)
    ed('hakios.exynos_camera_link.c', lambda s: s.replace('\n#endif /* HAKIOS_DEVICE_IS_STAR2LTE */', m.group(0) + '\n#endif /* HAKIOS_DEVICE_IS_STAR2LTE */'))
elif v == 'lost':    # a function dropped
    ed('hakios.exynos_camera_side.c', lambda s: re.sub(r'\n(static )?void\nfront_side\(.*?\n}\n', '\n', s, flags=re.S))
elif v == 'new':     # a function that was not there
    ed('hakios.exynos_camera_shot.c', lambda s: s.replace('\n#endif /* HAKIOS_DEVICE_IS_STAR2LTE */', '\nstatic void\nextra(void)\n{\n}\n#endif /* HAKIOS_DEVICE_IS_STAR2LTE */'))
PY
	if check > "$W/out" 2>&1; then
		echo "split-check-test: the broken copy '$v' PASSED split-check"
		bad=1
	else
		echo "split-check-test: broken copy '$v' caught: $(head -1 "$W/out" | cut -c1-110)"
	fi
done
exit $bad
