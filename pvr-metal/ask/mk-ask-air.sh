#!/bin/sh
# SPDX-License-Identifier: MIT-0
# pvr-metal/ask/mk-ask-air.sh: ask.metal -> ask.ll, by hand on a Mac when ask.metal was changed. DEVELOPER_DIR: an Xcode that has
# the Metal compiler; LLVM_DIS: LLVM's, 18 or later.
set -e
D=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
xcrun -sdk iphoneos metal -target air64-apple-ios18.0 -std=metal3.2 -fno-fast-math -O2 -c "$D/ask.metal" -o "$T/ask.air"
"${LLVM_DIS:-/opt/homebrew/opt/llvm/bin/llvm-dis}" "$T/ask.air" -o "$T/ask.ll"
python3 "$D/tidy.py" "$T/ask.ll" "$D/ask.ll"
