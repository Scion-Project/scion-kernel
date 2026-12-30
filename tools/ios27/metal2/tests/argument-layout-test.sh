#!/bin/sh
# tools/ios27/metal2/tests/argument-layout-test.sh: the host check of ArgumentLayout.h (where an argument encoder puts each index). Plain
# C++17; macOS or Linux; under the address and undefined-behaviour sanitizers. Then the same test against copies of the header each
# with one rule broken on purpose: every one must fail.
set -e
D=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
CXX=${CXX:-c++}
$CXX -std=c++17 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=undefined -o "$T/test" "$D/argument-layout-test.cpp"
"$T/test"
mkdir -p "$T/tests/air-stages"
cp "$D/../AirReflect.h" "$D/../AirStages.h" "$T/"; cp "$D/argument-layout-test.cpp" "$T/tests/"; cp "$D/air-stages/fixture.h" "$T/tests/air-stages/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$D/../ArgumentLayout.h" > "$T/ArgumentLayout.h"
	if cmp -s "$D/../ArgumentLayout.h" "$T/ArgumentLayout.h"; then echo "argument-layout: the broken variant '$name' changed nothing" >&2; exit 1; fi
	$CXX -std=c++17 -O0 -w -o "$T/broken" "$T/tests/argument-layout-test.cpp"
	if timeout 60 "$T/broken" > /dev/null 2>&1; then echo "argument-layout: the broken variant '$name' passed" >&2; exit 1; fi
	n=$((n + 1))
done <<'BROKEN'
the ids of a struct do not go on in an array|s/ + i \* one.ids//
the elements of an array of structs lie on one another|s/at + i \* one.size/at/
an array has one id|s/id - p.id >= p.count/id != p.id/
a struct's members count from the set's first byte|s/at = offset + m.offset/at = m.offset/
three lie as three|s/lanes == 3 ? 4 : lanes/lanes/
columns and lanes the wrong way round|s/n % 3 + 2 : n + 1, columns = g.columns ? n \/ 3 + 2/n \/ 3 + 2 : n + 1, columns = g.columns ? n % 3 + 2/
a texture is a number|s/one.kind == Type::Texture ? ArgumentPlace::Texture/one.kind == Type::Texture ? ArgumentPlace::Constant/
no way into the set behind a pointer|s/ p.set = one.element;/ ;/
an index given twice is taken|s/p.id < q.id + q.count \&\& q.id < p.id + p.count/false/
the length is not rounded up|s/if (l.align) l.size = .*$//
the alignment of a block is the set's|s/l.align = std::max(l.align, align);/l.align = std::max(l.align, begin);/
the alignment of a block is not kept|s/std::max(align, w.blockAlignment)/align/
BROKEN
echo "argument-layout: $n broken variants, every one failed"
