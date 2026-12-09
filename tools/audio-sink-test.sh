#!/bin/sh
# HakiosAudio.driver's tries to open the speaker's node again (userland/src/hakios_audio_sink.h, issue #402) on this
# machine: tools/audio_sink_test.c built against the header and run. The header needs nothing of CoreAudio.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O2 -Wall -Wextra -Iuserland/src tools/audio_sink_test.c -o "$tmp/audio_sink_test"
"$tmp/audio_sink_test"
