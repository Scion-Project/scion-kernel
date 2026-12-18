#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/camera/camera-audio-test.sh: camera_audio.h's decision (which failures of the capture session's audio
# source the camera runs without) on this machine, under the address and undefined-behaviour sanitizers.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$HERE" \
    "$HERE/camera_audio_test.c" -o "$tmp/camera_audio_test"
"$tmp/camera_audio_test"
