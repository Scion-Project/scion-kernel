#!/bin/bash
# sbca-build-of-test.sh: sbca-build-of.py names the build whose QuartzCore table a library carries (CI, no SDK): stand-in
# libraries holding a build's MOVZ/MOVK pair, the other build's, both halves split apart, none.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fail() { echo "sbca-build-of-test: FAIL: $*"; exit 1; }
mk() { python3 - "$1" "$2" "$3" <<'PY'
import struct, sys, random
path, lo, mid = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16)
random.seed(1); w = [0xd503201f] * 64                                  # NOPs
if lo >= 0: w[10] = 0xd2800008 | (lo << 5)                             # movz x8, #lo
if mid >= 0: w[11] = 0xf2a00008 | (mid << 5)                           # movk x8, #mid, lsl #16
open(path, 'wb').write(b''.join(struct.pack('<I', x) for x in w))
PY
}
B=$(python3 - "$H/../../../userland/src/sbca-qc" <<'PY'
import re, sys, os
for b in ('24C69', '24B156'):
    a = int(re.search(r'QC_FRAMEBUFFER_PIXEL_FORMAT\s+(0x[0-9a-fA-F]+)', open(os.path.join(sys.argv[1], b + '.h')).read()).group(1), 16)
    print(b, hex(a & 0xffff), hex((a >> 16) & 0xffff))
PY
)
read -r b1 lo1 mid1 b2 lo2 mid2 <<<"$(echo $B)"
mk "$T/c.dylib" "$lo1" "$mid1"; mk "$T/b.dylib" "$lo2" "$mid2"; mk "$T/half.dylib" "$lo1" -1; mk "$T/none.dylib" -1 -1
[[ $(python3 "$H/sbca-build-of.py" "$T/c.dylib") == "$b1" ]] || fail "$b1's library: $(python3 "$H/sbca-build-of.py" "$T/c.dylib" || true)"
[[ $(python3 "$H/sbca-build-of.py" "$T/b.dylib") == "$b2" ]] || fail "$b2's library"
if python3 "$H/sbca-build-of.py" "$T/half.dylib" >/dev/null; then fail "one half is not a build"; fi
if python3 "$H/sbca-build-of.py" "$T/none.dylib" >/dev/null; then fail "no table is not a build"; fi
echo "sbca-build-of-test: all passed"
