#!/bin/sh
# The headphone route on this machine (sanitizers): tools/audio_route_test.c built against the CS47L93's jack
# (drivers/audio/codec/cs47l93/hakios.cs47l93_jack.h) and HakiosAudio.driver's route (userland/src/hakios_audio_route.h).
# Neither header needs the kernel or CoreAudio.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
	-Idrivers/audio/codec/cs47l93 -Iuserland/src tools/audio_route_test.c -o "$tmp/audio_route_test"
"$tmp/audio_route_test"
