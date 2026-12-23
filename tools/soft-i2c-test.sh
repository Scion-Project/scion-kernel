#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The software I2C master (drivers/soc/i2c/hakios.soft_i2c.h) on this machine, against chips that see only the two wires
# (tools/sensors/wire.h) and check the times of fast mode. Then the same with one mistake in each copy: every one has to fail.
# usage: tools/soft-i2c-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
SRC=drivers/soc/i2c/hakios.soft_i2c.h
build() {       # build <directory of the header> <output> <more>
	cc -O1 -g -Wall -Wextra -Werror $3 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I tools tools/soft_i2c_test.c -o "$2"
}
build drivers/soc/i2c "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	python3 - "$SRC" "$tmp/m$n/hakios.soft_i2c.h" "$1" "$2" <<'PY'
import sys
path, out, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("soft-i2c-test: the line of a mistake is not there exactly once: " + was)
open(out, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-function"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "soft-i2c-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "soft-i2c-test: caught: $3"
	rm -rf "$tmp/m$n"
}
mistake 'SOFT_I2C_LOW_US         2' 'SOFT_I2C_LOW_US         1' 'the clock low too short for fast mode'
mistake 'SOFT_I2C_HIGH_US        1' 'SOFT_I2C_HIGH_US        0' 'the clock high too short'
mistake 'byte >> i & 1, &level' 'byte >> (7 - i) & 1, &level' 'the lowest bit first'
mistake '*acked = !level' '*acked = level' 'a refusal taken for an answer'
mistake 'i + 1 == rx_n' 'false' 'the last byte asked for as if more came'
mistake 'addr << 1 | 1' 'addr << 1' 'a read that says it writes'
mistake 'us >= SOFT_I2C_STRETCH_US' 'us >= 10' 'a chip that thinks not waited for'
mistake 'us >= SOFT_I2C_STRETCH_US' 'false' 'a chip that holds the clock waited for forever'
mistake 'SOFT_I2C_CLEAR_CLOCKS   9' 'SOFT_I2C_CLEAR_CLOCKS   3' 'a chip in the middle of a byte not cleared'
mistake 'addr < 0x08 || addr > 0x77' 'false' 'the call to every I3C chip sent'
mistake '	const char *why = soft_i2c_clear(b);' '	const char *why = NULL;' 'the wires not looked at before a start'
mistake '		soft_i2c_stop(b);
	}
	return why;' '	}
	return why;' 'no stop at the end'
mistake '			if (!acked) {
				return "the chip did not take a byte";
			}
' '' 'a byte that was not taken passed over'
mistake '(uint8_t)(*byte << 1 | level)' '(uint8_t)(*byte << 1 | !level)' 'the bits read upside down'
echo "soft-i2c-test: $n mistakes, all caught"
