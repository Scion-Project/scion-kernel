#!/bin/sh
# tools/ios27/metal2/tests/argument-encoder-test.sh: ArgumentEncoder.h, what an app fills argument buffers with.
#   on macOS with a Metal device: the bytes it writes are those the Mac's own encoder writes. Elsewhere that is said and skipped;
#   ArgumentLayout.h, which says where each goes, has its own test that runs everywhere.
set -e
D=$(cd "$(dirname "$0")" && pwd)
if [ "$(uname)" != Darwin ]; then echo "argument-encoder-test: needs macOS with a Metal device: skipped"; exit 0; fi
T=$(mktemp); trap 'rm -f "$T"' EXIT
clang++ -std=c++17 -fobjc-arc -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-deprecated-declarations -framework Metal -framework Foundation -o "$T" "$D/argument-encoder-test.mm"
"$T" "$D/air-stages/sample.metal"
