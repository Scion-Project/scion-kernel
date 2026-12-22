#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's power and volume keys (drivers/input/keys/hakios.lga_keys.h) on this machine: tools/lga_keys_test.c built against
# it, hakios.key_state.h and hakios.lga_pad.h under the address and undefined-behaviour sanitizers, and run against a made-up
# pin controller. Then the same test against copies with one mistake in each: every one has to fail, or the test would not
# have caught that mistake.
# usage: tools/lga-keys-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/ok"
cp drivers/input/keys/hakios.lga_keys.h drivers/input/keys/hakios.key_state.h drivers/soc/lga/gpio/hakios.lga_pad.h "$tmp/ok/"
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_keys_test.c -o "$2"
}
build "$tmp/ok" "$tmp/lga_keys_test"
"$tmp/lga_keys_test"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp"/ok/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/hakios.lga_keys.h" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-keys-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-keys-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "lga-keys-test: caught: $3"
	rm -rf "$tmp/m$n"
}
mistake '"power", 0x30, 2' '"power", 0x31, 2' 'another pad for power'
mistake '"volume down", 0x33' '"volume down", 0x34' 'volume up'\''s pad for volume down'
mistake '"volume up", 0x34, 0' '"volume up", 0x34, 2' 'a pull volume up does not have'
mistake 'LGA_KEYS_IDLE_MS        30u' 'LGA_KEYS_IDLE_MS        10u' 'three times the wake-ups'
mistake 'LGA_KEYS_CHANGE_MS      8u' 'LGA_KEYS_CHANGE_MS      30u' 'a press told late'
mistake 'LGA_KEYS_HELD_MS        20000u' 'LGA_KEYS_HELD_MS        60000u' 'a stuck key held for a minute'
mistake 'LGA_KEYS_HELD_MS        20000u' 'LGA_KEYS_HELD_MS        10000u' 'a held key let go too soon'
mistake 'LGA_KEYS_CHANGES        40u' 'LGA_KEYS_CHANGES        400u' 'a noisy pad listened to'
mistake 'LGA_KEYS_CHANGES        40u' 'LGA_KEYS_CHANGES        10u' 'fast fingers taken for noise'
mistake 's[i].function == UINT32_MAX' 's[i].function == UINT32_MAX - 1' 'all ones taken for a controller'
mistake 'bool some = false;' 'bool some = true;' 'all zeros taken for a controller'
mistake '|| s[i].level;' ';' 'a level alone not taken for a sign of life'
mistake '|| s[i].pull != 0 ' '' 'a pull alone not taken for a sign of life'
mistake 's->pull == lga_key_wiring[id].pull' '(s->pull | 3) == (lga_key_wiring[id].pull | 3)' 'another pull than the stock kernel'\''s not said'
mistake 'lga_pad_function_of(s->function) == LGA_PAD_PLAIN && ' '' 'another function than the stock kernel'\''s not said'
mistake 'lga_key_wiring[id].pull && !s->driven;' 'lga_key_wiring[id].pull;' 'a driven pad not said'
mistake '	k->held = false;
	k->live = false;' '	k->live = false;' 'a doubted key still held for iOS'
mistake '	k->live = false;
	k->last = true;' '	k->last = true;' 'a doubted key still believed'
mistake 'if (!lga_keys_there(s)) {
		return false;
	}' '(void)lga_keys_there;' 'a controller that is not there watched'
mistake 'hakios_key_begin(&k->key[i], !s[i].driven, !s[i].level);' 'hakios_key_begin(&k->key[i], true, !s[i].level);' 'a driven pad taken for a key'
mistake 'hakios_key_begin(&k->key[i], !s[i].driven, !s[i].level);' 'hakios_key_begin(&k->key[i], !s[i].driven, false);' 'a key held at the start believed'
mistake 'there && s->function == found->function' '(there | 1) && s->function == found->function' 'a controller that went away still believed'
mistake 's->function == found->function && ' '' 'a pad on another function still believed'
mistake 's->pull == found->pull && ' '' 'a pad with another pull still believed'
mistake 'found->pull && !s->driven;' 'found->pull;' 'a pad driven later still believed'
mistake 'ok != k->pad_ok[id] || s->level != k->level[id]' 's->level != s->level' 'changes not counted'
mistake '	k->level[id] = s->level;' '' 'the level before not kept'
mistake '		key->usable = false;' '' 'a noisy pad listened to again'
mistake '		lga_key_doubt(key);
		key->usable' '		key->usable' 'a noisy key left held'
mistake '		k->pad_ok[id] = false;' '' 'a changed pad said at every look'
mistake '		lga_key_doubt(key);
		return first' '		return first' 'a key left held on a changed pad'
mistake 'saw = hakios_key_look(key, !s->level);' 'saw = hakios_key_look(key, s->level);' 'the level the wrong way round'
mistake '		k->down_ms[id] = now_ms;' '		k->down_ms[id] = k->down_ms[id] != 0 ? k->down_ms[id] : now_ms;' 'the 20 s counted from the first press'
mistake '} else if (key->held && now_ms' '} else if (key->live && now_ms' 'a key nobody holds let go'
mistake '		lga_key_doubt(key);
		return LGA_KEY_TOO_LONG;' '		return LGA_KEY_TOO_LONG;' 'a stuck key said but left held'
mistake '			k->changes[i] = 0;' '' 'the changes of a whole run counted together'
mistake '	if (second) {
		k->second_ms = now_ms;
	}' '' 'the changes forgotten at every look'
mistake 'k->key[i].usable && k->key[i].live && k->key[i].last' 'k->key[i].usable && k->key[i].last' 'short waits for a key held from the start'
mistake 'k->key[i].last != k->key[i].held' 'k->key[i].last' 'short waits for as long as a key is held'
mistake 'return k->key[LGA_KEY_POWER].usable || ' 'return ' 'no longer watching with power left'
echo "lga-keys-test: $n mistakes, all caught"
