#!/bin/sh
# tools/ios27/metal2/tests/stage-reflection-test.sh: StageReflection.h, the reflection of render and compute pipelines.
#   1. anywhere: the frontend answers reflection in its synchronous calls, which every other one goes through
#   2. on macOS with a Metal device: every binding and vertex attribute of air-stages/sample.metal, compared with what the Mac's
#      own device reports. Elsewhere that part says so and is skipped; AirStages.h has its own test that runs everywhere.
set -e
D=$(cd "$(dirname "$0")" && pwd)
F=$D/../NativeBridgeMetalFrontend.mm
[ "$(grep -c 'NBReflectRender(' "$F")" = 1 ] && [ "$(grep -c 'NBReflectCompute(' "$F")" = 2 ] ||
	{ echo "FAIL: the frontend does not answer reflection in its one render and two compute calls"; exit 1; }
if [ "$(uname)" != Darwin ]; then echo "stage-reflection-test: the comparison with a real device needs macOS with a Metal device: skipped"; exit 0; fi
T=$(mktemp); trap 'rm -f "$T"' EXIT
clang++ -std=c++17 -fobjc-arc -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -framework Metal -framework Foundation -o "$T" "$D/stage-reflection-test.mm"
"$T" "$D/air-stages/sample.metal"
