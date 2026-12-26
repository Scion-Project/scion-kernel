#!/bin/sh
# SPDX-License-Identifier: MIT
# tools/ios27/metal2/tests/refused-functions-test.sh: the host check of RefusedFunctions.h: under the address and
# undefined-behaviour sanitizers, under the thread sanitizer, then with one rule broken on purpose, each of which must fail.
# Before that the frontend: it asks the table in newFunctionWithName: alone, and only for a library known by its bytes.
set -e
D=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
CXX=${CXX:-c++}
F=$D/../NativeBridgeMetalFrontend.mm
[ "$(grep -c 'gRefused\.has(' "$F")" = 1 ] && [ "$(grep -c 'gRefused\.add(' "$F")" = 1 ] || { echo "FAIL: the frontend does not ask the table once"; exit 1; }
grep -q 'if(name && _hashOfBytes)' "$F" || { echo "FAIL: a library whose bytes are not known is in the table"; exit 1; }
# (ThreadSanitizer cannot start under the randomisation of some kernels: setarch -R, as in run.sh)
calm=""; command -v setarch > /dev/null 2>&1 && setarch "$(uname -m)" -R true 2> /dev/null && calm="setarch $(uname -m) -R"
for san in address,undefined thread; do
	$CXX -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=$san -fno-sanitize-recover=all -I"$D/.." -o "$T/test" "$D/refused_functions_test.cpp"
	$calm "$T/test"
done
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$D/../RefusedFunctions.h" > "$T/RefusedFunctions.h"
	if cmp -s "$D/../RefusedFunctions.h" "$T/RefusedFunctions.h"; then echo "refused-functions: the broken variant '$name' changed nothing" >&2; exit 1; fi
	$CXX -std=c++17 -O1 -w -pthread -fsanitize=thread -fno-sanitize-recover=all -I"$T" -o "$T/broken" "$D/refused_functions_test.cpp"
	# (a table two threads write at once may also end in a loop without end: that is no pass either)
	if TSAN_OPTIONS=halt_on_error=1 timeout 120 $calm "$T/broken" > /dev/null 2>&1; then echo "refused-functions: the broken variant '$name' passed" >&2; exit 1; fi
	n=$((n + 1))
done <<'BROKEN'
the hash is a string|s/std::string((const char \*)hash, size)/std::string((const char *)hash)/
the name is left out|s/ + name;/;/
no bound|s/if (_keys.size() >= Most) _keys.clear();//
emptied every time|s/if (_keys.size() >= Most) _keys.clear();/_keys.clear();/
emptied after the refusal went in|s/if (_keys.size() >= Most) _keys.clear();//;s/_keys.insert(key);/_keys.insert(key); if (_keys.size() >= Most) _keys.clear();/
no lock|s/std::lock_guard<std::mutex> lock(_mutex);//
BROKEN
echo "refused-functions: $n broken variants, every one failed"
