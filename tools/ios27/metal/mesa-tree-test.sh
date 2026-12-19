#!/bin/sh
# mesa-tree-test.sh: mesa-tree.sh keeps a tree patched with the wanted set, removes a stale one (or refuses with
#   MESA_STALE=refuse) and never touches anything but the tree it is given. Host only, no Mesa needed.
set -eu
H=$(cd "$(dirname "$0")" && pwd)
MT=$H/mesa-tree.sh
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fail=0
expect() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: expected '$2', got '$3'"; fail=1; fi; }
expect "a missing tree is made" make "$($MT $T/mesa aaa)"
mkdir -p $T/mesa/src; echo keepme > $T/sibling
expect "a tree without a record is used, with a warning" unrecorded "$($MT $T/mesa aaa)"
echo aaa > $T/mesa/.scion-patches
expect "a tree with the wanted patches is kept" keep "$($MT $T/mesa aaa)"
[ -d $T/mesa/src ] && echo "ok   ... and left in place" || { echo "FAIL the kept tree was removed"; fail=1; }
r=0; out=$(MESA_STALE=refuse $MT $T/mesa bbb) || r=$?
expect "a stale tree is reported with MESA_STALE=refuse" stale "$out"
expect "... and the script fails" 1 "$r"
[ -d $T/mesa/src ] && echo "ok   ... and the tree is left alone" || { echo "FAIL MESA_STALE=refuse removed the tree"; fail=1; }
expect "a stale tree is reported" stale "$($MT $T/mesa bbb)"
[ ! -e $T/mesa ] && echo "ok   ... and removed, to be made again" || { echo "FAIL the stale tree is still there"; fail=1; }
[ "$(cat $T/sibling)" = keepme ] && echo "ok   files next to the tree are untouched" || { echo "FAIL a sibling file changed"; fail=1; }
expect "after removal the tree is made" make "$($MT $T/mesa bbb)"
exit $fail
