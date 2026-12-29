#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What the phones' speaker feeders share (drivers/audio/hakios.sound_feed.h: the ring behind /dev/hakios-audio, iOS's volume,
# the test tone) on this machine: tools/sound_feed_test.c runs it beside the lines the Galaxy S9's driver had before, under
# the address and undefined-behaviour sanitizers. Then the same test against copies of the header with one mistake in each:
# every one has to fail, or the test would not have caught that mistake.
# usage: tools/sound-feed-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/sound_feed_test.c -o "$2"
}
build drivers/audio "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	python3 - drivers/audio/hakios.sound_feed.h "$tmp/m$n/hakios.sound_feed.h" "$1" "$2" <<'PY'
import sys
path, out, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("sound-feed-test: the line of a mistake is not there exactly once: " + was)
open(out, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "sound-feed-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "sound-feed-test: caught: $3"
}
mistake 'taken = count < room ? count : room' 'taken = room == 0 ? room : count' 'frames written over what nobody has heard'
mistake 'room = f->size - (head - f->tail)' 'room = f->size - head + f->tail - 1' 'a frame of room lost'
mistake 'f->head = head + taken;' 'f->head = (head + taken) % f->size;' 'a counter that wraps at the ring'
mistake 'most = ar > most ? ar : most;' 'most = al > ar ? most : most;' 'the right channel not looked at'
mistake 'f->ring[2 * ((head + i) % f->size) + 1] = (int16_t)r;' 'f->ring[2 * ((head + i) % f->size) + 1] = (int16_t)l;' 'the left channel twice'
mistake 'n = have < count ? have : count;' 'n = have == 0 ? have : count;' 'more taken than there is'
mistake 'f->tail = tail + n;' 'f->tail = tail + count;' 'what was not there counted'
mistake 'below == 0 ? 65536 : g' 'below == 0 ? 65535 : g' 'the loudest a little less than it is'
mistake 'below / 160; tens' 'below / 80; tens' '20 dB for 10'
mistake '(int32_t)g) >> 16' '(int32_t)g) >> 15' 'twice as loud'
mistake 'below != 0 && i < count' 'i < count / 2' 'one half turned down'
mistake '(int16_t)-quarter[k - 24]' 'quarter[k - 24]' 'a tone that is not one'
echo "sound-feed-test: $n mistakes, all caught"
