#!/bin/sh
# panvk-build-id-test.sh: the PanVK build ID (panvk-build-id.sh, mesa26-panvk-cache-id.patch) moves exactly when a compile can.
#   Host only, no Mesa needed. MESA_SRC=<a Mesa 26.2.6 tree> additionally checks that mk-panvk27.sh's PATCHES apply in order to it,
#   mesa26-panvk-cache-id.patch included (CI does not download Mesa, so that part runs only where a tree is given).
set -eu
H=$(cd "$(dirname "$0")" && pwd)
ID=$H/panvk-build-id.sh
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fail=0
check() { if [ "$2" = "$3" ]; then r=same; else r=differs; fi
	if [ "$r" = "$1" ]; then echo "ok   $4 ($r)"; else echo "FAIL $4: expected $1, got $r"; fail=1; fi; }
printf 'diff a\n+one\n' > $T/p1.patch; printf 'diff b\n+two\n' > $T/p2.patch
M=b9436b3e1a8be76fbd4823dc884f90596ab7c6ac5e1867a305e66ffccfb31a92 O="--buildtype=release -Db_ndebug=true"
base=$($ID $M "$O" $T/p1.patch $T/p2.patch)
[ ${#base} = 64 ] && echo "ok   the ID is a SHA-256 ($base)" || { echo "FAIL not a SHA-256: $base"; fail=1; }
check same "$base" "$($ID $M "$O" $T/p1.patch $T/p2.patch)" "the same inputs"
check same "$base" "$($ID $M "  --buildtype=release
	-Db_ndebug=true " $T/p1.patch $T/p2.patch)" "the options reflowed"
check differs "$base" "$($ID $M "$O -Dfoo=1" $T/p1.patch $T/p2.patch)" "another meson option"
check differs "$base" "$($ID 0000$M "$O" $T/p1.patch $T/p2.patch)" "another Mesa tarball"
check differs "$base" "$($ID $M "$O" $T/p2.patch $T/p1.patch)" "the patches in another order"
check differs "$base" "$($ID $M "$O" $T/p1.patch)" "a patch fewer"
cp $T/p2.patch $T/keep; printf '+three\n' >> $T/p2.patch
check differs "$base" "$($ID $M "$O" $T/p1.patch $T/p2.patch)" "one byte more in a patch"
cp $T/keep $T/p2.patch
check same "$base" "$($ID $M "$O" $T/p1.patch $T/p2.patch)" "the patch as it was"
mkdir -p $T/x; cp $T/p1.patch $T/x/p1.patch
check same "$base" "$($ID $M "$O" $T/x/p1.patch $T/p2.patch)" "the same patch from another directory"
# the shim is not an input: the script never reads starbite-drm
grep -q 'starbite-drm/' "$ID" && { echo "FAIL panvk-build-id.sh reads the DRM shim"; fail=1; } || echo "ok   the DRM shim is not an input"
if $ID $M "$O" $T/nothere.patch >/dev/null 2>&1; then echo "FAIL a missing patch gave an ID"; fail=1; else echo "ok   a missing patch is an error"; fi
# mk-panvk27.sh: the real PATCHES give an ID, the cache-id patch is among them, after mesa26-panvk-ios
P=$(sed -n '/^PATCHES="/,/"$/p' "$H/mk-panvk27.sh" | sed 's/^PATCHES="//; s/"$//' | tr -s ' \t\n' ' ')
$ID $M "" $P >/dev/null && echo "ok   mk-panvk27.sh's PATCHES all exist" || { echo "FAIL mk-panvk27.sh's PATCHES"; fail=1; }
case " $P " in *" mesa26-panvk-ios "*" mesa26-panvk-cache-id "*) echo "ok   mesa26-panvk-cache-id is applied after mesa26-panvk-ios";;
	*) echo "FAIL mesa26-panvk-cache-id is not in PATCHES after mesa26-panvk-ios"; fail=1;; esac
grep -q 'PANVK_CACHE_ID:-' "$H/mk-panvk27.sh" && ! grep -q 'PANVK_CACHE_ID:-content' "$H/mk-panvk27.sh" &&
	echo "ok   PANVK_CACHE_ID=content is opt-in" || { echo "FAIL PANVK_CACHE_ID is not opt-in"; fail=1; }
# the patch keeps the old UUID without the define (both changes are under #ifdef STARBITE_PANVK_BUILD_ID)
CP=$H/../mesa-ios/mesa26-panvk-cache-id.patch
n=$(grep -c '^+#ifdef STARBITE_PANVK_BUILD_ID' "$CP"); [ "$n" = 2 ] && echo "ok   both UUID changes are under the define" ||
	{ echo "FAIL expected 2 '#ifdef STARBITE_PANVK_BUILD_ID' in the patch, found $n"; fail=1; }
if [ -n "${MESA_SRC:-}" ]; then
	cp -R "$MESA_SRC" $T/mesa
	for p in $P; do patch -s -p1 -d $T/mesa < "$H/../mesa-ios/$p.patch" || { echo "FAIL $p does not apply"; fail=1; break; }; done
	[ $fail = 0 ] && echo "ok   PATCHES apply to $MESA_SRC in order"
fi
[ $fail = 0 ] && echo "panvk-build-id-test: all passed" || { echo "panvk-build-id-test: FAILED"; exit 1; }
