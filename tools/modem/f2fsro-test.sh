#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The kernel's read-only reader of an f2fs file system (drivers/modem/hakios.f2fsro.h: the Pixel 10's modem driver reads the
# modem's own two files of the EFS partition with it) on this machine, with no phone and nothing of one's:
# tools/modem/f2fsro_test.c under the address and undefined-behaviour sanitizers, over tools/modem/f2fsro.xz.b64. That is a
# 64 MB file system as f2fs-tools 1.16.0 makes it (mkfs.f2fs, then sload.f2fs of
# a folder with made-up files: two of 512 KB, one of 4.5 MB, one of 8 bytes, 300 empty ones), its version texts and number
# blanked, compressed, as text; the tools are not on every machine that runs this.
# Then the same against copies of the reader with one mistake in each: every one has to fail.
# usage: tools/modem/f2fsro-test.sh
set -e
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 -c 'import base64, lzma, sys; sys.stdout.buffer.write(lzma.decompress(base64.b64decode(open("tools/modem/f2fsro.xz.b64").read())))' > "$tmp/image"
build() {       # build <directory with the header> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/modem/f2fsro_test.c -o "$2"
}
build drivers/modem "$tmp/test"
"$tmp/test" "$tmp/image"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	rm -rf "$tmp/m"
	mkdir "$tmp/m"
	python3 - drivers/modem/hakios.f2fsro.h "$tmp/m/hakios.f2fsro.h" "$1" "$2" <<'PY'
import sys
path, out, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("f2fsro-test: the line of a mistake is not there exactly once: " + was)
open(out, "w").write(text.replace(was, bad))
PY
	build "$tmp/m" "$tmp/m/test"
	if timeout 120 "$tmp/m/test" "$tmp/image" >/dev/null 2>&1; then
		echo "f2fsro-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "f2fsro-test: caught: $3"
}
mistake '!(flags & F2FSRO_CP_CLOSED) || ' '' 'a file system Android did not close read all the same'
mistake 'return crc == f2fsro_le32(dst + at);' 'return true;' 'a damaged checkpoint believed'
mistake 'address += F2FSRO_SEGMENT;' ';' 'the older of the two node tables'
mistake 'at = f2fsro_le32(entry + 9);' ';' "the checkpoint's journal not looked at"
mistake 'dst + 4 * ((n - count) % F2FSRO_DIRECT)' 'dst + 4 * (n % F2FSRO_DIRECT)' "a long file's second half from the wrong block"
mistake '*size - done < F2FSRO_BLOCK ? *size - done : F2FSRO_BLOCK' 'F2FSRO_BLOCK' "a file's last block whole, past its place"
mistake '	if (*size > cap) {' '	if (*size > cap + 4096) {' 'a file larger than its place'
mistake '|| *size > (count - 1) * 4)' ')' 'a small file longer than its inode'
mistake 'f2fsro_le16(entries + 11 * i + 8) == length && ' '' 'a name that only begins like the one wanted'
echo "f2fsro-test: $n mistakes, all caught"
