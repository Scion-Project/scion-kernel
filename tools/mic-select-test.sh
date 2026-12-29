#!/bin/sh
# Which microphones iOS has and which a capture takes, on this machine (sanitizers): tools/mic_select_test.c built
# against drivers/audio/hakios.mic_select.h. The audio server's plug-in has its own copy of that file
# (userland/src/hakios_mic_select.h: it is built with only userland/src to include from) and the two must be the same
# bytes. Then the same test against deliberately broken copies of the header: each must FAIL.
set -e
cd "$(dirname "$0")/.."
if ! cmp -s drivers/audio/hakios.mic_select.h userland/src/hakios_mic_select.h; then
	echo "mic-select-test: userland/src/hakios_mic_select.h is not drivers/audio/hakios.mic_select.h: the kernel and the plug-in would disagree" >&2
	exit 1
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <directory with the header> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I"$1" -Idrivers/audio/codec/cs47l93 tools/mic_select_test.c -o "$2"
}
mkdir "$tmp/good"
cp drivers/audio/hakios.mic_select.h "$tmp/good/"
build "$tmp/good" "$tmp/mic_select_test"
"$tmp/mic_select_test"

broken() {      # broken <name> <sed expression>
	mkdir "$tmp/$1"
	sed -e "$2" "$tmp/good/hakios.mic_select.h" >"$tmp/$1/hakios.mic_select.h"
	if cmp -s "$tmp/$1/hakios.mic_select.h" "$tmp/good/hakios.mic_select.h"; then
		echo "mic-select-test: the fault '$1' changed nothing: the test's own list is stale" >&2
		exit 1
	fi
	build "$tmp/$1" "$tmp/$1/mic_select_test"
	if timeout 60 "$tmp/$1/mic_select_test" >"$tmp/$1/out" 2>&1; then
		echo "mic-select-test: the broken header '$1' PASSED: the test does not notice that fault" >&2
		exit 1
	fi
	echo "mic-select-test: broken '$1': fails as it should ($(grep -c '^FAIL' "$tmp/$1/out") checks)"
}
broken any-microphone   's/return mic > HAKIOS_MIC_NONE \&\& mic < HAKIOS_MIC_COUNT \&\& (have->mics \& HAKIOS_MIC_BIT(mic)) != 0;/return mic > HAKIOS_MIC_NONE \&\& mic < HAKIOS_MIC_COUNT \&\& (have->mics + 1) != 0;/'
broken any-channels     's/|| hakios_mic_select_channels(select) > have->channels) {/|| 0) {/'
broken high-bits-taken  's/if ((select \& ~0xFFFFu) != 0 ||/if (0 ||/'
broken pair-swapped     's/return hakios_mic_select(HAKIOS_MIC_MAIN, HAKIOS_MIC_TOP);/return hakios_mic_select(HAKIOS_MIC_TOP, HAKIOS_MIC_MAIN);/'
broken pick-ignored     's/return hakios_mic_select(mic, HAKIOS_MIC_NONE);/return hakios_mic_select(HAKIOS_MIC_MAIN, HAKIOS_MIC_NONE);/'
broken default-is-pair  's/return hakios_mic_select(HAKIOS_MIC_MAIN, HAKIOS_MIC_NONE);/return hakios_mic_select(HAKIOS_MIC_MAIN, HAKIOS_MIC_TOP);/'
broken wrong-source     's/#define HAKIOS_MIC_SOURCE_TOP           0x736d6963u/#define HAKIOS_MIC_SOURCE_TOP           0x666d6963u/'
broken numbered-apart   's/#define HAKIOS_MIC_TOP          2u/#define HAKIOS_MIC_TOP          3u/;s/#define HAKIOS_MIC_HEADSET      3u/#define HAKIOS_MIC_HEADSET      2u/'
broken headset-not-taken 's/return HAKIOS_MIC_SOURCE_HEADSET;/return source;/'
broken gone-pick-kept   's/return hakios_mic_has(have, hakios_mic_of_source(source)) ? source : HAKIOS_MIC_SOURCE_MAIN;/return source;/'
broken gone-capture-kept 's/if (!hakios_mic_select_ok(have->select, have)) {/if (0) {/'
broken change-not-counted 's/have->generation++;/have->generation += 0;/'
broken jack-on-every-phone 's/return (have->comes \& HAKIOS_MIC_BIT(HAKIOS_MIC_HEADSET)) != 0;/return (have->comes + 1) != 0;/'
broken headset-always-there 's/uint32_t mics = present ? have->mics | HAKIOS_MIC_BIT(HAKIOS_MIC_HEADSET) :/uint32_t mics = (present || 1) ? have->mics | HAKIOS_MIC_BIT(HAKIOS_MIC_HEADSET) :/'
