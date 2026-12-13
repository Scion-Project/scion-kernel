#!/bin/sh
# tools/ios27/metal2/tests/kernel-libraries-test.sh: KernelLibraries.h (source and stitched libraries, reflection objects).
#   1. anywhere: the frontend installs it in one place only, behind the switch's list; the root's Metal step (80-metal-ca.sh) sets
#      the switch for every Metal client (on by default since 13 Dec 2026, phone 2: SBRendererService's Core Image trap gone), and
#      nothing else in the root's steps, the boot lines or the S9 build sets it.
#   2. on macOS with a Metal device: against a real Metal stack (what our objects say, compared with the device's own; stitched
#      libraries through both selectors; refusals; the switch's list). Elsewhere it says so and passes (AirReflect.h, which it
#      stands on, has its own test that runs everywhere: air-reflect-test.sh).
set -e
D=$(cd "$(dirname "$0")" && pwd); M=$D/..; R=$M/../../..
n=$(grep -c 'NBKInstall(' "$M/NativeBridgeMetalFrontend.mm" || true)
[ "$n" = 1 ] || { echo "FAIL: the frontend calls NBKInstall in $n places, not 1"; exit 1; }
grep 'NBKInstall(' "$M/NativeBridgeMetalFrontend.mm" | grep -q 'if(NBKListed(getenv("SWEET_MTL2_KERNEL_LIBS"),getprogname())){const char \*mv=getenv("MM_VISIBLE");if(nmd_native() && !(mv && atoi(mv)>0))NBLOG' ||
	{ echo "FAIL: the frontend's NBKInstall is not behind the switch's list and the mali-metal check"; exit 1; }
set=$(grep -rl 'SWEET_MTL2_KERNEL_LIBS=' "$R/tools/ios27/fullroot" "$R/tools/ios27/cmdline" "$R/tools/ios27/s9" 2>/dev/null | grep -v '/steps.d/metal-ca/80-metal-ca.sh$' || true)
[ -z "$set" ] || { echo "FAIL: the switch is set outside the root's Metal step in: $set"; exit 1; }
grep -qF "printf 'SWEET_MTL2_KERNEL_LIBS=%s\\n' \"\${METAL_CA_KERNEL_LIBS:-*}\"" "$R/tools/ios27/fullroot/steps.d/metal-ca/80-metal-ca.sh" ||
	{ echo "FAIL: the root's Metal step does not set SWEET_MTL2_KERNEL_LIBS for every client by default"; exit 1; }
set=$(grep -rl 'MM_VISIBLE=' "$R/tools/ios27/fullroot" "$R/tools/ios27/cmdline" "$R/tools/ios27/s9" 2>/dev/null || true)
[ -z "$set" ] || { echo "FAIL: MM_VISIBLE (mali-metal's half, NATIVE-METAL.md 9.3) is set by default in: $set"; exit 1; }
echo "kernel-libraries-test: on by default (one install site behind SWEET_MTL2_KERNEL_LIBS's list; the root's Metal step sets it to every client, nothing else sets it)"
if [ "$(uname)" != Darwin ]; then echo "kernel-libraries-test: the comparison with a real device needs macOS with a Metal device: skipped"; exit 0; fi
T=${TMPDIR:-/tmp}/sb-kernel-libraries-test.$$
trap 'rm -f "$T"' EXIT
clang++ -std=c++17 -fobjc-arc -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -framework Metal -framework Foundation -o "$T" "$D/kernel-libraries-test.mm"
"$T" "$D/air-reflect/sample.metal"
