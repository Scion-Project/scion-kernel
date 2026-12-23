#!/bin/sh
# SPDX-License-Identifier: MIT-0
# A file of an ext4 or ext2 image read piece by piece (ext4ro_read_part() in drivers/modem/hakios.ext4ro.h, which the kernel
# uses for files of /vendor too big for its memory): images made here with mke2fs, a file with a hole in it and an odd size,
# every piece compared with the file under the address and undefined-behaviour sanitizers; then with the reader broken on
# purpose, one line at a time, each caught.
# usage: tools/ext4ro-part-test.sh
set -e
cd "$(dirname "$0")/.."
PATH=$PATH:/sbin:/usr/sbin
if ! command -v mke2fs >/dev/null 2>&1; then
	echo "ext4ro-part-test: no mke2fs (e2fsprogs) here"
	[ -z "$CI" ] || exit 1
	exit 0
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/tree/dir" "$tmp/good"
cp drivers/modem/hakios.ext4ro.h "$tmp/good/"
# 300 KB, 200 KB of nothing, 100001 bytes
python3 - "$tmp/file" "$tmp/tree/dir/file" <<'PY'
import os, sys
head, tail = os.urandom(300 << 10), os.urandom(100001)
for path in sys.argv[1:]:
    with open(path, "wb") as f:
        f.write(head)
        f.seek(500 << 10)
        f.write(tail)
PY
mke2fs -q -t ext4 -b 4096 -d "$tmp/tree" "$tmp/ext4.img" 8M >/dev/null 2>&1
mke2fs -q -t ext2 -b 1024 -d "$tmp/tree" "$tmp/ext2.img" 8M >/dev/null 2>&1

run() { # the header's folder
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Wno-unused-function -I "$1" \
	    tools/ext4ro_part_test.c -o "$1/test"
	"$1/test" "$tmp/ext4.img" /dir/file "$tmp/file" 12 && "$1/test" "$tmp/ext2.img" /dir/file "$tmp/file" 1500
}
run "$tmp/good"

n=0
mistake() { # what the line is, what it becomes, the mistake
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/hakios.ext4ro.h" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("ext4ro-part-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	if run "$tmp/bad" >/dev/null 2>&1; then
		echo "ext4ro-part-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	rm -r "$tmp/bad"
	n=$((n + 1))
}
mistake 'len > ext4ro_size(inode) - at' 'len > ext4ro_size(inode) - at + 1' 'a byte past the end'
mistake 'at % fs->block_size != 0 ||' '' 'a start inside a block'
mistake 'at > ext4ro_size(inode) ||' '' 'a start past the end'
mistake 'if (next != (pblk == 0 ? 0 : pblk + n)) {' 'if (0) {' 'blocks that do not follow one another read as if'
mistake 'if (next != (pblk == 0 ? 0 : pblk + n)) {' 'if (1) {' 'every block read by itself'
mistake 'memcpy(dst + done, fs->blk, len - done);' 'memcpy(dst + done, fs->blk, fs->block_size);' 'the last block whole'
mistake 'bzero(dst + done, (size_t)n * fs->block_size);' ';' 'a hole left as it was'
echo "ext4ro-part-test: $n mistakes, all caught"
