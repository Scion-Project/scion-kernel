#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9 modem driver's codecs (drivers/modem/shannon/hakios.shannon_{sipc,toc,inet}.h: the shared memory's
# layout and SIPC5 frames, RADIO's table of contents and CRC-32, the Internet checksum and the boot arguments' text) on
# this machine (the table's entry and the CRC are shared: drivers/modem/sipc/hakios.sipc_toc.h): tools/modem/shannon_codec_test.c built against them under the address and undefined-behaviour sanitizers,
# and run; then built again against each deliberately wrong copy of a header below (one line of the real header bent),
# every one of which must fail. The headers are plain C.
# usage: tools/modem/shannon-codec-test.sh
set -e
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
H=drivers/modem/shannon
CF="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
# shellcheck disable=SC2086
cc $CF -I "$H" -I drivers/modem/sipc tools/modem/shannon_codec_test.c -o "$tmp/shannon_codec_test"
"$tmp/shannon_codec_test"
# FILE|what is wrong|sed expression (it must change the file)
n=0
while IFS='|' read -r file what expr; do
	[ -n "$file" ] || continue
	n=$((n + 1))
	mkdir -p "$tmp/w$n"
	cp "$H"/hakios.shannon_*.h drivers/modem/sipc/*.h "$tmp/w$n/"
	cp "$tmp/w$n/$file" "$tmp/right"
	sed -e "$expr" "$tmp/right" > "$tmp/w$n/$file"
	if cmp -s "$tmp/right" "$tmp/w$n/$file"; then
		echo "shannon-codec-test: wrong copy $n ($what) did not change $file: the list is out of date"
		exit 1
	fi
	# (a wrong copy may leave a parameter unused: warnings are not errors there)
	# shellcheck disable=SC2086
	cc $CF -Wno-error -w -I "$tmp/w$n" tools/modem/shannon_codec_test.c -o "$tmp/w$n/t"
	if timeout 60 "$tmp/w$n/t" > "$tmp/w$n/out" 2>&1; then
		echo "shannon-codec-test: wrong copy $n ($what) passed: the test does not see it"
		exit 1
	fi
	echo "wrong copy $n ($what): caught ($(tail -1 "$tmp/w$n/out"))"
done <<'LIST'
hakios.shannon_sipc.h|the file ring's index one off|s/^#define RING_RFS                3u/#define RING_RFS                4u/
hakios.shannon_sipc.h|the zero-copy slots without headroom|s/^#define ZMB_HEADROOM            64u/#define ZMB_HEADROOM            0u/
hakios.sipc_toc.h|CRC-32 with a wrong polynomial|s/0xedb88320, 0xf00f9344/0xedb88321, 0xf00f9344/
hakios.sipc_toc.h|a name of 12 bytes not ended|/e->name\[sizeof(e->name) - 1\] = 0;/d
hakios.shannon_toc.h|BOOT exactly up to MAIN refused|s/boot->size > main->address - boot->address/boot->size >= main->address - boot->address/
hakios.shannon_toc.h|a memory table of six entries taken|s/count <= 5 ? count : 0/count <= 6 ? count : 0/
hakios.shannon_toc.h|an IPC entry's size not compared|s/ || s != CP_IPC_BYTES//
hakios.shannon_inet.h|the odd byte added low|s/sum += (uint32_t)p\[n - 1\] << 8;/sum += (uint32_t)p[n - 1];/
hakios.shannon_inet.h|the carry folded once|s/while (sum >> 16) {/if (sum >> 16) {/
hakios.shannon_inet.h|an address number of 256 taken|s/value <= 255;/value <= 256;/
hakios.shannon_inet.h|loopback taken for a host|s/ \&\& a\[0\] != 127//
hakios.shannon_inet.h|an underscore taken in an APN|s/c == '.' || c == '-'/c == '.' || c == '_'/
hakios.shannon_inet.h|four digits taken for an operator code|s/if (d >= 5) {/if (d >= 4) {/
LIST
echo "shannon-codec-test: ok ($n wrong copies caught)"
