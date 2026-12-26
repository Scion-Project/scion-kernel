#!/bin/bash
# SPDX-License-Identifier: MIT-0
# bt-off-step-test.sh : steps.d/93-bt-off.sh on a synthetic root (no phone, no Apple files)
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
B=$T/usr/sbin/bluetoothd; unset ENABLE_BT_OFF DEVICE STRICT
mkdir -p "$T/usr/sbin" "$T/System/Library/xpc" "$T/System/Library/CoreServices" "$T/private/var"; : > "$T/System/Library/xpc/launchd.plist"
make() { # BUILD JUMP [OFFSET VALUE]: a file of zeros with the words the step expects, and one of them another
	python3 -I - "$T" "$@" <<'PY'
import plistlib, struct, sys
t, build, jump, *bad = sys.argv[1:]
plistlib.dump({'ProductBuildVersion': build}, open(t + '/System/Library/CoreServices/SystemVersion.plist', 'wb'))
c, o = {'24B156': (0x30c54c, 0x635754)}.get(build, (0x30d638, 0x637f9c))
d = bytearray(o + 64)
struct.pack_into('<6I', d, c, 0x7100013f, 0x7a4b1924, 0x54000041, 0xd65f03c0, 0xf9403100, int(jump, 16))
struct.pack_into('<3I', d, c + 176, 0xb4000040, 0xd61f0000, 0xd65f03c0)
struct.pack_into('<2I', d, o, 0x35000240, 0xb900727f)
if bad: struct.pack_into('<I', d, int(bad[0], 16), int(bad[1], 16))
open(t + '/usr/sbin/bluetoothd', 'wb').write(d)
PY
	cp "$B" "$T/orig"
}
# the patched function done by hand: x0 for (condition holds, pointer), "jump" or "ret", for the words now in the file
runs() { python3 -I - "$B" "$1" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read(); c = int(sys.argv[2], 16)
def run(equal, pointer):
    pc, x0 = c + 8, 1
    for _ in range(20):
        w, = struct.unpack_from('<I', d, pc)
        imm = (w >> 5 & 0x7ffff) * 4
        if w & 0xff00001f == 0x54000000: pc += imm if equal else 4       # b.eq
        elif w & 0xff00001f == 0x54000001: pc += 4 if equal else imm     # b.ne
        elif w & 0xff00001f == 0xb4000000: pc += 4 if x0 else imm        # cbz x0
        elif w == 0xf9403100: x0 = pointer; pc += 4
        elif w == 0xd65f03c0: return 'ret'
        elif w in (0xd61f081f, 0xd61f0000): return 'jump' if x0 else 'jump to 0'
        else: return hex(w)
    return 'no end'
print(','.join(run(*a) for a in ((1, 5), (1, 0), (0, 5), (0, 0))))
PY
}
step() { bash "$H/steps.d/93-bt-off.sh" "$T" "$@" >/dev/null 2>&1; }
ok() { echo "ok   $1"; }; fail() { echo "FAIL $1"; exit 1; }
same() { cmp -s "$B" "$T/orig" && ok "$1" || fail "$1"; }
for b in "24B156 0x30c54c" "24C69 0x30d638"; do
	for j in d61f081f d61f0000; do
		set -- $b; make "$1" $j
		[[ $(runs "$2") == "ret,ret,jump,jump to 0" ]] || fail "$1 $j: the test's own words"
		step; [[ $(runs "$2") == "ret,ret,jump,ret" ]] && ok "$1 $j: no pointer, no jump; the rest as it was" || fail "$1 $j: $(runs "$2")"
		n=$({ cmp -l "$B" "$T/orig" || :; } | awk '{ print int(($1 - 1) / 4) }' | sort -u | wc -l); [[ $n -eq 4 ]] && ok "four words differ" || fail "$n words differ"
		cp "$B" "$T/once"; step; cmp -s "$B" "$T/once" && ok "again: the same" || fail "again"
		step undo; same "undo: the file as it was"
	done
done
make 24D99 d61f0000; step || fail "an unknown build stops the root build"; same "an unknown build: left as it is"
for bad in "0x30d638 0" "0x30d644 0" "0x30d64c d61f0100" "0x30d6e8 0" "0x30d6f0 0" "0x637f9c d503201e" "0x637fa0 0"; do
	make 24C69 d61f0000 $bad; if STRICT=1 step; then fail "another word at ${bad% *} was taken"; fi; same "another word at ${bad% *}: refused, nothing written"
	step || fail "another word at ${bad% *}: the root build stopped without STRICT=1"; same "and the build goes on without the step"
done
make 24C69 d61f0000; step; cp "$B" "$T/once"; printf '\1' | dd of="$B" bs=1 seek=$((0x637fa0)) conv=notrunc 2>/dev/null
if step undo; then fail "half of ours, and undo says it is done"; fi; ok "undo of a file that holds ours beside something else: says so"
make 24C69 d61f0000; DEVICE=frankel step; same "the Pixel 10: off by default"
DEVICE=frankel ENABLE_BT_OFF=1 step; ! cmp -s "$B" "$T/orig" && ok "and on when asked" || fail "frankel, asked"
make 24C69 d61f0000; ENABLE_BT_OFF=0 step; same "ENABLE_BT_OFF=0: off"
rm "$B"; step && [[ ! -e $B ]] && ok "no bluetoothd: nothing made" || fail "no bluetoothd"
echo "bt-off-step-test: all passed"
