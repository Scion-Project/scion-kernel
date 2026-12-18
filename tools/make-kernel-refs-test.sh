#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Every script tools/make-kernel.sh runs (python3 X.py, sh/bash X.sh, or a path ending in .sh run as a command) is in this
# tree: `make kernel` stopped at a script that was never committed (tools/trace-vfs-switch-root.py and
# tools/trace-vfs-cache.py, called from b8bf2237 and 04c5b082 on; neither file was ever in the history). And a copy of
# make-kernel.sh that calls a script the tree has not must fail this test.
# usage: tools/make-kernel-refs-test.sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/mk-refs.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
# refs FILE: the scripts FILE runs, one a line
refs() {
	sed 's/#.*//' "$1" | grep -oE '(python3|sh|bash)[[:space:]]+[A-Za-z0-9_./-]+\.(py|sh)|(^|[[:space:]])(\./|[A-Za-z0-9_-]+/)[A-Za-z0-9_./-]*\.sh' |
	    sed -E 's/^(python3|sh|bash)[[:space:]]+//; s/^[[:space:]]+//; s#^\./##' | sort -u
}
# missing FILE: those of them not in the tree
missing() {
	refs "$1" | while read -r f; do
		[ -f "$f" ] || echo "$f"
	done
}
n=$(refs tools/make-kernel.sh | wc -l)
m=$(missing tools/make-kernel.sh)
if [ -n "$m" ]; then
	echo "make-kernel-refs-test: tools/make-kernel.sh runs scripts this tree has not:" $m
	exit 1
fi
echo "make-kernel-refs-test: the $n scripts tools/make-kernel.sh runs are all in the tree"
# the broken copy: the call b8bf2237 added, back in
awk '{ print } /^export XNU_SRC=/ && !done { print "\tpython3 tools/trace-vfs-switch-root.py \"$SRC\" || exit 1"; done = 1 }' \
    tools/make-kernel.sh > "$tmp/make-kernel.sh"
if [ -z "$(missing "$tmp/make-kernel.sh")" ]; then
	echo "make-kernel-refs-test: a copy calling tools/trace-vfs-switch-root.py was not caught"
	exit 1
fi
echo "make-kernel-refs-test: a copy calling tools/trace-vfs-switch-root.py caught: $(missing "$tmp/make-kernel.sh")"
