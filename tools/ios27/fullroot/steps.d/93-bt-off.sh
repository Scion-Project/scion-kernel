#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 93-bt-off.sh ROOT [undo] : Bluetooth switched off in Settings without bluetoothd ending itself. The idea, the two places and the new
# words are danstronics' (his Galaxy S9+ port, iOS 27.2.1; tested by its author on one S9+, not by us). bluetoothd talks to our chip over
# the serial port (H4 on com.apple.uart.bluetooth), a transport Apple has no code to close:
#   close   the function that calls the transport's "close" jumps to the pointer it reads there, and it is 0. Now it returns when the
#           pointer is 0, by the way out the function already has (the word before the jump only had to make room for the question)
#   off     after the controller was told to stop, bluetoothd asks the transport whether it powered off, and ends itself when it did
#           not. Now it goes on
# Four words change, by build of iOS and place in the file; 24C69's places were found by comparing the code around them
# (32 words before and after, one match each). All are looked at before one is written; a build without a list is left as it is.
#   ENABLE_BT_OFF=0/1   off / on. Default: on for the S9 and S9+; off for the Pixel 10, whose bluetoothd is off anyway (ENABLE_BT)
# After 10-macho-a64e.sh, which writes the jump in its other form (both are known here); safe to run again.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
[[ ${DEVICE:-starlte} != frankel ]] || export ENABLE_BT_OFF=${ENABLE_BT_OFF:-0}
feature_setup 93-bt-off BT_OFF

words() { # apply|undo
	"${PY:-python3}" -I - "$R" "$1" <<'PY'
import plistlib, struct, sys
root, how = sys.argv[1:]
PLACES = {'24B156': (0x30c54c, 0x635754), '24C69': (0x30d638, 0x637f9c)}
JUMP = (0xd61f081f, 0xd61f0000)   # braaz x0; br x0 as a64e-rewrite.py leaves it
CLOSE = ((0x7100013f, 0x7a4b1924, 0x54000041, 0xd65f03c0, 0xf9403100),   # ... b.ne +8; ret; ldr x0, [x8, #0x60]; (jump)
         (0x7100013f, 0x7a4b1924, 0x54000580, 0xf9403100, 0xb4000500))   # ... b.eq a ret; ldr; cbz x0, that ret; (jump)
OFF = ((0x35000240, 0xb900727f), (0xd503201f, 0xb900727f))               # cbnz w0, the end; nop
RET = (46, 0xd65f03c0)            # the function's own return, words from its place: where both new branches lead (cbz by way of
CBZ = (44, 0xb4000040)            # another cbz x0 that goes there)

build = plistlib.load(open(root + '/System/Library/CoreServices/SystemVersion.plist', 'rb'))['ProductBuildVersion']
if build not in PLACES:
    print(f'93-bt-off: no places known for iOS build {build}: bluetoothd left as it is (../../speed/samecode.py shows how to find them)')
    sys.exit(0)
with open(root + '/usr/sbin/bluetoothd', 'r+b') as f:
    def at(place, n):
        f.seek(place)
        b = f.read(4 * n)
        return struct.unpack(f'<{n}I', b) if len(b) == 4 * n else None
    close, off = PLACES[build]
    ok = at(close, 5) in CLOSE and (at(close + 20, 1) or (0,))[0] in JUMP and at(off, 2) in OFF
    ok = ok and all(at(close + 4 * i, 1) == (w,) for i, w in (RET, CBZ))
    if not ok:
        print(f'93-bt-off: {build}: /usr/sbin/bluetoothd does not hold the words expected: nothing written', file=sys.stderr)
        # an undo has nothing to take off then, unless one of the two places does hold ours
        sys.exit(how == 'apply' or at(close, 5) == CLOSE[1] or at(off, 2) == OFF[1])
    for place, forms in ((close, CLOSE), (off, OFF)):
        new = forms[how == 'apply']
        if at(place, len(new)) != new:
            f.seek(place)
            f.write(struct.pack(f'<{len(new)}I', *new))
print(f'93-bt-off: {build}: ' + ('Bluetooth can be switched off' if how == 'apply' else 'undone'))
PY
}
feature_inputs() { [[ -f $R/usr/sbin/bluetoothd ]] || feature_skip "no bluetoothd on this root"; }
feature_apply() { words apply; }
feature_undo() { [[ ! -f $R/usr/sbin/bluetoothd ]] || words undo; }
feature_main "$@"
