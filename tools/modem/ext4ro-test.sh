#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The kernel's read-only reader of an ext4 file system (drivers/modem/hakios.ext4ro.h) on this machine:
# tools/modem/ext4ro_test.c under the address and undefined-behaviour sanitizers, over images mke2fs makes here of a folder with
# made-up files: 4 KB blocks with extents as Android's, 1 KB blocks with a block map. Then the same against copies of the reader
# with one mistake in each: every one has to fail. (tools/modem/ext4ro-test.c is for a person: one file of one image, on a Mac.)
# usage: tools/modem/ext4ro-test.sh
set -e
cd "$(dirname "$0")/../.."
PATH=$PATH:/sbin:/usr/sbin
if ! command -v mke2fs >/dev/null 2>&1; then
	echo "ext4ro-test: no mke2fs (e2fsprogs) here"
	[ -z "$CI" ]
	exit
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/tree/one" "$tmp/tree/two"
head -c 5001 /dev/urandom > "$tmp/tree/one/small"
head -c 3000001 /dev/urandom > "$tmp/tree/one/large"
: > "$tmp/tree/one/empty"
python3 - "$tmp/tree/one/holes" <<'PY'
import sys
with open(sys.argv[1], "wb") as f:
    f.write(b"a" * 5000)
    f.seek(900000)
    f.write(b"b" * 70000)
PY
ln -s ../one "$tmp/tree/two/default"
ln -s /one/large "$tmp/tree/two/file"
ln -s ../two/../one/./../one/../two/../one/./../one/../two/../one/../one/small "$tmp/tree/two/far"
ln -s "$(printf './%.0s' $(seq 200))../one/small" "$tmp/tree/two/longest"
ln -s round "$tmp/tree/two/round"
ln -s ../one/none "$tmp/tree/two/none"
mke2fs -q -t ext4 -b 4096 -O 64bit,extent,flex_bg,metadata_csum,dir_index -d "$tmp/tree" "$tmp/extents" 16M >/dev/null 2>&1
mke2fs -q -t ext2 -b 1024 -d "$tmp/tree" "$tmp/map" 16M >/dev/null 2>&1

run() {         # run <directory with the header> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/modem/ext4ro_test.c -o "$2" || exit 1
	timeout 300 "$2" "$tmp/extents" "$tmp/tree" && timeout 300 "$2" "$tmp/map" "$tmp/tree"
}
ASAN_OPTIONS=detect_leaks=0
export ASAN_OPTIONS
run drivers/modem "$tmp/test"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	rm -rf "$tmp/m"
	mkdir "$tmp/m"
	python3 - drivers/modem/hakios.ext4ro.h "$tmp/m/hakios.ext4ro.h" "$1" "$2" <<'PY'
import sys
path, out, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("ext4ro-test: the line of a mistake is not there exactly once: " + was)
open(out, "w").write(text.replace(was, bad))
PY
	if run "$tmp/m" "$tmp/m/test" >/dev/null 2>&1; then
		echo "ext4ro-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "ext4ro-test: caught: $3"
}
mistake 'if (next != pblk + run) {' 'if (false) {' 'blocks that do not lie together read together'
mistake '(run + 1) * fs->block_size <= n - done' 'run * fs->block_size <= n - done' 'a block more than there is room for'
mistake 'if (at > size || n > size - at) {' 'if (at > size) {' "a part past the file's end"
mistake 'if (links == 0) {' 'if (false) {' 'a link to itself followed for ever'
mistake 'ext4ro_walk(fs, in, target, links - 1' 'ext4ro_walk(fs, EXT4RO_ROOT_INO, target, links - 1' 'a link followed from the wrong folder'
mistake 'if (size == 0 || size >= EXT4RO_MAX_LINK) {' 'if (size == 0) {' "a link's target longer than its place"
mistake 'if (size < 60) {' 'if (size < 600) {' "a long target taken from the inode"
mistake 'memcpy(dst + done, fs->blk + in, some);' 'memcpy(dst + done, fs->blk, some);' 'a part from the start of its block'
echo "ext4ro-test: $n mistakes, all caught"
