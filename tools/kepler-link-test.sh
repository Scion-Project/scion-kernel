#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's GNSS chip on the wire (drivers/gnss/kepler/hakios.kepler_link.h) on this machine: tools/kepler_link_test.c
# built against it under the address and undefined-behaviour sanitizers and run against a made-up chip. Then the same test
# against copies with one mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/kepler-link-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/ok"
cp drivers/gnss/kepler/hakios.kepler_link.h "$tmp/ok/"
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/kepler_link_test.c -o "$2"
}
build "$tmp/ok" "$tmp/kepler_link_test"
"$tmp/kepler_link_test"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	python3 - "$tmp/ok/hakios.kepler_link.h" "$tmp/m$n/hakios.kepler_link.h" "$1" "$2" <<'PY'
import sys
path, out, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("kepler-link-test: the line of a mistake is not there exactly once: " + was)
open(out, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "kepler-link-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "kepler-link-test: caught: $3"
	rm -rf "$tmp/m$n"
}
mistake 'b[i] = b[i + 3];' 'b[i + 3] = b[i + 3];' 'a word turned round wrongly'
mistake '		kepler_turn_words(l->in, KEPLER_CHUNK);
' '' 'what the chip says handed up as it is on the wire'
mistake '	kepler_turn_words(l->out, whole);
' '' 'what is sent not turned round'
mistake '			kepler_turn_words(l->in, whole);
' '' 'what comes in during a message not turned round'
mistake 'KEPLER_CHUNK            64u' 'KEPLER_CHUNK            128u' 'more read at a time than the chip offers'
mistake 'KEPLER_BURST            2048u' 'KEPLER_BURST            4096u' 'the pulse forgotten in between'
mistake 'KEPLER_PULSE_US         100u' 'KEPLER_PULSE_US         10u' 'a pulse too short'
mistake 'KEPLER_ANSWER_US        5000000u' 'KEPLER_ANSWER_US        500000u' 'the chip given up on too soon'
mistake 'while (*why == NULL && high && *n < KEPLER_TURN)' 'while (*why == NULL && high)' 'a chip that never stops never answered'
mistake 'while (*why == NULL && high && *n < KEPLER_TURN)' 'while (*why == NULL && *n < KEPLER_TURN)' 'read while the chip has nothing'
mistake 'if (nothing >= KEPLER_NOTHING_MAX)' 'if (nothing >= 16u * KEPLER_NOTHING_MAX)' 'a dead wire read for ever'
mistake '? nothing + KEPLER_CHUNK : 0;' '? nothing + KEPLER_CHUNK : nothing;' 'zeros in between taken for a dead wire'
mistake 'if (b[0] != 0x00 && b[0] != 0xff) {
		return false;
	}
' '' 'any one value taken for a dead wire'
mistake 'if (b[0] != 0x00 && b[0] != 0xff)' 'if (b[0] != 0x00)' 'a wire pulled up not taken for a dead one'
mistake '			if (*why != NULL) {
				break;
			}
			l->wait_us(l->ctx, KEPLER_PULSE_US);
			*why = l->our_line(l->ctx, false);' '			l->wait_us(l->ctx, KEPLER_PULSE_US);' 'the line left up while the chip speaks'
mistake 'l->out[i] = i < n ? bytes[i] : 0;' 'l->out[i] = i < n ? bytes[i] : 0xff;' 'a message filled up with something else'
mistake 'size_t whole = (n + 3) & ~(size_t)3;' 'size_t whole = n;' 'a message that is not whole words'
mistake 'if (n == 0 || n > KEPLER_SEND_MAX)' 'if (n > KEPLER_SEND_MAX)' 'an empty message sent'
mistake 'if (n == 0 || n > KEPLER_SEND_MAX)' 'if (n == 0)' 'a message longer than the buffer'
mistake 'if (*why == NULL && high) {' 'if (*why == NULL) {' 'sent to a chip that did not answer'
mistake '			l->got(l->ctx, l->in, whole);
' '' 'what the chip said meanwhile lost'
mistake '	const char *down = l->our_line(l->ctx, false);' '	const char *down = NULL;' 'the line left up after a message'
mistake 'high ? KEPLER_DONE : KEPLER_SILENT' 'KEPLER_DONE' 'a silent chip called a success'
mistake 'waited += KEPLER_LOOK_US' 'waited += 1' 'the wait counted wrongly'
echo "kepler-link-test: $n mistakes, all caught"
