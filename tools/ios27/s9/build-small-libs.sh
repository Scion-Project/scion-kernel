#!/bin/bash
# SPDX-License-Identifier: MIT-0
# build-small-libs.sh OUT : the three small libraries of the iOS 27 root's userland (docs/ios27/INSTALL-S9.md section 4) that
# had no build recipe, laid out as the root has them, in OUT (the overlay/ directory the root build reads):
#   OUT/usr/lib/sbmtlc.dylib  tools/ios27/metal/sbmtlc.c: inserted into Metal clients other than backboardd (sweetinject), so that
#                             the kernel starts them with ptrauth_disabled=1 and dyld takes the arm64 Metal plug-in; os_log capture
#   OUT/usr/lib/m.dylib       the same library (sbmtlc.c with tools/ios27/metal/sbwall.m, the stop-gap static wallpaper, which
#                             sbmtlc.c starts, and tools/ios27/metal/sbfps.m, SpringBoard's frame rate requests raised to 60,
#                             which starts itself in SpringBoard only; off: sb_fps=0; and tools/ios27/metal/frameobs.m, a
#                             main-run-loop timing diagnostic, off unless /private/var/local/frameobs_on exists), under the
#                             name the kernel's built-in sweetinject gives PosterBoard and SpringBoard
#   OUT/usr/lib/b.dylib       tools/ios27/brightness/sbbright.m: the brightness slider, in backboardd (built-in sweetinject);
#                             and tools/ios27/brightness/sbmg.c, backboardd's MobileGestalt questions (off unless bb_mg=N)
# As the test phones' copies were made (28 November 2026, read from them): arm64, iOS 16.0 minimum, Xcode 16.4's iPhoneOS
# SDK (DEVELOPER_DIR, as for the kernel), ad hoc signed. Nothing of Apple's is copied: the SDK's headers and stubs are linked
# against, as for any program. A few seconds.
set -euo pipefail
OUT=${1:?usage: build-small-libs.sh OUT_DIR}
T27=$(cd "$(dirname "$0")/.." && pwd)
: "${DEVELOPER_DIR:?DEVELOPER_DIR: Xcode 16.4 (export DEVELOPER_DIR=/Applications/Xcode_16.4.app/Contents/Developer)}"
export DEVELOPER_DIR
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
CC=(xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=16.0 -isysroot "$SDK" -O2 -Wall -Wno-unused-function)
mkdir -p "$OUT/usr/lib"
# sbmtlc.c starts sbwall.m's wallpaper and sbfps.m starts itself (both do something only in SpringBoard), so both libraries hold all three files
for lib in sbmtlc m; do
	"${CC[@]}" -dynamiclib -install_name /usr/lib/sbmtlc.dylib -fobjc-arc -framework CoreFoundation -framework Foundation \
		-weak_framework UIKit -framework QuartzCore -framework CoreGraphics -lobjc \
		"$T27/metal/sbmtlc.c" "$T27/metal/sbwall.m" "$T27/metal/sbfps.m" "$T27/metal/frameobs.m" -o "$OUT/usr/lib/$lib.dylib"
done
"${CC[@]}" -dynamiclib -install_name /usr/lib/b.dylib -fobjc-arc -framework Foundation -framework CoreFoundation -lobjc \
	-lMobileGestalt -Wl,-not_for_dyld_shared_cache "$T27/brightness/sbbright.m" "$T27/brightness/sbmg.c" -o "$OUT/usr/lib/b.dylib"
for f in sbmtlc m b; do
	codesign -f -s - "$OUT/usr/lib/$f.dylib" 2>/dev/null
	echo "build-small-libs: $OUT/usr/lib/$f.dylib $(shasum -a 256 "$OUT/usr/lib/$f.dylib" | cut -c1-16)"
done
