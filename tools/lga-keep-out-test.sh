#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The memory of the Pixel 10 that neither the loader nor XNU may have (tools/lga_keep_out_test.c), then copies of the table with one
# mistake in each, every one of which has to fail. usage: tools/lga-keep-out-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() { cc -O1 -Wall -Wextra -Werror -Wno-missing-field-initializers -fsanitize=address,undefined -I xnuloader -I "$1" tools/lga_keep_out_test.c -o "$2"; }
mkdir "$tmp/ok" && cp xnuloader/platforms/frankel.c "$tmp/ok/"
build "$tmp/ok" "$tmp/test" && "$tmp/test"
n=0
mistake() {	# mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1)); mkdir "$tmp/m$n"
	python3 - xnuloader/platforms/frankel.c "$tmp/m$n/frankel.c" "$1" "$2" <<'PY'
import sys
text = open(sys.argv[1]).read()
if text.count(sys.argv[3]) != 1:
    sys.exit("lga-keep-out-test: not there exactly once: " + sys.argv[3])
open(sys.argv[2], "w").write(text.replace(sys.argv[3], sys.argv[4]))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then echo "lga-keep-out-test: NOT CAUGHT: $3" >&2; exit 1; fi
	echo "lga-keep-out-test: caught: $3"
}
mistake '0x8d200000, 0x03000000' '0x8d200000, 0x02000000' 'the always-on core 32 MiB and not 48'
mistake '{ 0xf6200000, 0x00001000, "the modem'"'"'s doorbell" },' '' 'the modem'"'"'s doorbell left out'
mistake '0xe8000000, 0x02000000' '0xe8000000, 0x01000000' 'half of the modem'"'"'s memory'
mistake '0xb9f00000, 0x02100000' '0xb9f00000, 0x02000000' 'the GPU'"'"'s firmware short by its last megabyte'
mistake '0xea400000, 0x00c00000' '0xea400000, 0x06c00000' 'an entry over the place the payload lands in'
mistake '0x90200000, 0x00600000' '0x901ff000, 0x00601000' 'two entries that overlap'
