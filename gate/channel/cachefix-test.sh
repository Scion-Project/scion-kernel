#!/bin/bash
# SPDX-License-Identifier: MIT-0
# gate/channel/cachefix.sh against stand-in tools (no cache, no image, any host): every fix is run and then checked with its
# dry run; a stock cache is patched, a patched one left alone, a tool that fails or leaves the cache unpatched fails the
# whole; CNTFRQ_FIX=0 skips cntfrq-fix. Then cachefix.sh with one rule broken on purpose: every broken copy must fail.
set -u
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
fails=0
mkdir -p "$tmp/tools/speed" "$tmp/root/System/Library/Caches/com.apple.dyld"
touch "$tmp/root/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e"
# a stand-in tool: state in $tmp/state/<tool> (stock|patched|broken|stuck); a write patches a stock cache unless stuck
for t in swift-timebase audio-timebase cntfrq-fix; do
	cat > "$tmp/tools/speed/$t.py" <<PY
import os, sys
s = os.path.join("$tmp", "state", "$t"); st = open(s).read().strip() if os.path.exists(s) else "stock"
open(os.path.join("$tmp", "calls"), "a").write("$t " + " ".join(sys.argv[2:]) + "\n")
if st == "broken": print("$t: unknown words, refused"); sys.exit(1)
if "--dry-run" in sys.argv: print("already patched for this timebase" if st == "patched" else "dry run: nothing written"); sys.exit(0)
if st == "patched": print("already patched for this timebase"); sys.exit(0)
if st == "stock": open(s, "w").write("patched")
print("DONE")
PY
done
run() { # run NAME EXPECT_RC [ENV...]: cachefix.sh with the given state and env
	local name=$1 want=$2; shift 2
	env "$@" TOOLS="$tmp/tools" PY=python3 bash "${SCRIPT:-gate/channel/cachefix.sh}" "$tmp/root" > "$tmp/out" 2>&1; local got=$?
	[ "$got" = "$want" ] || { echo "cachefix-test: $name: exit $got, expected $want"; sed 's/^/    /' "$tmp/out"; fails=$((fails+1)); }
}
state() { rm -rf "$tmp/state" "$tmp/calls"; mkdir -p "$tmp/state"; while [ $# -gt 0 ]; do echo "$2" > "$tmp/state/$1"; shift 2; done; }
calls() { cat "$tmp/calls" 2>/dev/null | grep -c "^$1 "; }
suite() {
	state; run "stock cache" 0
	for t in swift-timebase audio-timebase cntfrq-fix; do [ "$(calls $t)" -ge 2 ] || { echo "cachefix-test: $t not run and checked"; fails=$((fails+1)); }
		[ "$(cat "$tmp/state/$t" 2>/dev/null)" = patched ] || { echo "cachefix-test: $t not patched"; fails=$((fails+1)); }; done
	grep -q "patched now" "$tmp/out" || { echo "cachefix-test: no 'patched now' said"; fails=$((fails+1)); }
	state swift-timebase patched audio-timebase patched cntfrq-fix patched; run "already patched" 0
	grep -q "was already patched" "$tmp/out" || { echo "cachefix-test: 'was already patched' not said"; fails=$((fails+1)); }
	state audio-timebase broken; run "a tool refuses the cache" 1
	state swift-timebase stuck; run "a write that does not patch" 1
	state; run "CNTFRQ_FIX=0" 0 CNTFRQ_FIX=0
	[ "$(calls cntfrq-fix)" = 0 ] || { echo "cachefix-test: cntfrq-fix run with CNTFRQ_FIX=0"; fails=$((fails+1)); }
	rm -rf "$tmp/root2"; mkdir -p "$tmp/root2"; env TOOLS="$tmp/tools" bash "${SCRIPT:-gate/channel/cachefix.sh}" "$tmp/root2" > "$tmp/out" 2>&1 \
		&& { echo "cachefix-test: a root without a cache passed"; fails=$((fails+1)); }
}
suite
[ $fails = 0 ] || { echo "cachefix-test: $fails failures"; exit 1; }
# broken on purpose: each copy must make the suite fail
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" gate/channel/cachefix.sh > "$tmp/broken.sh"
	cmp -s gate/channel/cachefix.sh "$tmp/broken.sh" && { echo "cachefix-test: broken variant '$name' changed nothing"; exit 1; }
	fails=0; SCRIPT="$tmp/broken.sh" suite > /dev/null 2>&1
	[ $fails -gt 0 ] || { echo "cachefix-test: broken variant '$name' passed"; exit 1; }
	n=$((n+1))
done <<'BROKEN'
audio clock left out|s/fixes="swift-timebase audio-timebase"/fixes="swift-timebase"/
no check after the write|s/grep -q "already patched"; then/true; then/
a failing tool ignored|s/; rc=1; continue; }/; continue; }/
cntfrq always run|s/\[ "${CNTFRQ_FIX:-1}" = 1 \] \&\& //
BROKEN
echo "cachefix-test: all checks passed; $n broken variants, each failed as it must"
