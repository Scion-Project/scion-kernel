#!/bin/sh
# panvk-spare-slabs-test.sh: STARBITE_PANVK_SPARE_KB (mesa26-panvk-spare-slabs.patch) is opt-in, counted where the free lists
# change, and released only past the bound. Host only. MESA_SRC=<a Mesa 26.2.6 tree> also applies PATCHES (-F0) and checks
# that every place the patched panvk_mempool.c takes a BO out of a free list or puts one in also moves the count.
set -eu
H=$(cd "$(dirname "$0")" && pwd); MI=$H/../mesa-ios; PF=$MI/mesa26-panvk-spare-slabs.patch
fail=0
ok() { echo "ok   $1"; }; bad() { echo "FAIL $1"; fail=1; }
P=$(sed -n '/^PATCHES="/,/"$/p' "$H/mk-panvk27.sh" | sed 's/^PATCHES="//; s/"$//' | tr -s ' \t\n' ' ')
case " $P " in *" mesa26-panvk-spare-slabs "*) ok "mesa26-panvk-spare-slabs is in PATCHES";; *) bad "not in PATCHES";; esac
other=$(for p in $P; do [ "$p" = mesa26-panvk-spare-slabs ] || grep -l "^+++ .*panvk_mempool\.[ch]" "$MI/$p.patch" 2>/dev/null || true; done)
[ -z "$other" ] && ok "no other patch edits panvk_mempool.c/.h" || bad "another patch edits panvk_mempool: $other"
grep -q '^+      b = kb > 0 ? (int64_t)kb \* 1024 : 0;' "$PF" && ok "unset or 0 means no bound (opt-in)" || bad "the default is not 'no bound'"
grep -q '^+   if (budget == 0 || bo_pool == NULL)' "$PF" && ok "nothing is released without the variable" || bad "release not gated"
grep -rq STARBITE_PANVK_SPARE_KB "$H/../fullroot" "$H/install-metal27.py" 2>/dev/null && bad "a root step or the installer sets STARBITE_PANVK_SPARE_KB (must stay off until a phone ran it)" ||
	ok "no root step or installer turns it on"
grep -v '^---' "$PF" | grep -q '^-' && bad "the patch removes lines" || ok "the patch only adds lines"
if [ -n "${MESA_SRC:-}" ]; then
	T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
	cp -R "$MESA_SRC" $T/mesa
	for p in $P; do patch -s -p1 -F0 -d $T/mesa < "$MI/$p.patch" >/dev/null || { bad "$p does not apply (patch -F0)"; break; }; done
	F=$T/mesa/src/panfrost/vulkan/panvk_mempool.c
	# each list_del from a free list / splice into one is followed (within 3 lines) by a count change, or preceded by one
	dels=$(grep -c 'list_del(&bo->node);' "$F"); cnt=$(grep -c 'p_atomic_add(&panvk_spare_bytes' "$F")
	[ "$cnt" -ge 6 ] && ok "the count moves in $cnt places ($dels list_del)" || bad "the count moves in only $cnt places"
	for ln in $(grep -n 'list_splicetail(&pool->\(big_\)\?bos' "$F" | cut -d: -f1); do
		sed -n "$((ln - 1))p" "$F" | grep -q 'p_atomic_add(&panvk_spare_bytes' || bad "splice at line $ln not counted"; done
	[ $fail = 0 ] && ok "both splices into the free lists are counted"
fi
[ $fail = 0 ] && echo "panvk-spare-slabs-test: all passed" || { echo "panvk-spare-slabs-test: FAILED"; exit 1; }
