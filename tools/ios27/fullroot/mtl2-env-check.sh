#!/bin/bash
# mtl2-env-check.sh MTL2_ENV [REQUIRED] : exit 0 when every KEY=VALUE line of REQUIRED (default: mtl2-env.required beside
# this script; # lines and blank lines skipped) is a line of MTL2_ENV, else name each missing one and exit 1 (2: no file).
set -uo pipefail
E=$1; Q=${2:-$(cd "$(dirname "$0")" && pwd)/mtl2-env.required}
[[ -f $Q ]] || { echo "mtl2-env-check: no list $Q"; exit 2; }
[[ -f $E ]] || { echo "mtl2-env-check: no mtl2-env at $E"; exit 2; }
miss=0
while IFS= read -r l; do [[ -z $l || $l == \#* ]] && continue
	grep -qxF -- "$l" "$E" || { echo "mtl2-env-check: missing $l"; miss=$((miss+1)); }; done < "$Q"
[[ $miss == 0 ]] && { echo "mtl2-env-check: all $(grep -cv '^#\|^$' "$Q") required lines present"; exit 0; }
exit 1
