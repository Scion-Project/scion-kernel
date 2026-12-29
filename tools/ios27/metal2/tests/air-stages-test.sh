#!/bin/sh
# tools/ios27/metal2/tests/air-stages-test.sh: the host check of AirStages.h (what a Metal library says about the arguments of its
# vertex, fragment and kernel functions). Plain C++17; macOS or Linux; under the address and undefined-behaviour sanitizers. Then
# the same test against copies of the header each with one rule broken on purpose: every one must fail.
set -e
D=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
CXX=${CXX:-c++}
flags="-std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined"
$CXX $flags -o "$T/test" "$D/air-stages-test.cpp"
"$T/test" "$D/air-stages/expected.txt"
mkdir -p "$T/tests/air-stages"
cp "$D/../AirReflect.h" "$T/"; cp "$D/air-stages-test.cpp" "$T/tests/"; cp "$D/air-stages/fixture.h" "$T/tests/air-stages/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$D/../AirStages.h" > "$T/AirStages.h"
	if cmp -s "$D/../AirStages.h" "$T/AirStages.h"; then echo "air-stages: the broken variant '$name' changed nothing" >&2; exit 1; fi
	$CXX -std=c++17 -O1 -w -o "$T/broken" "$T/tests/air-stages-test.cpp"
	if timeout 60 "$T/broken" "$D/air-stages/expected.txt" > /dev/null 2>&1; then echo "air-stages: the broken variant '$name' passed" >&2; exit 1; fi
	n=$((n + 1))
done <<'BROKEN'
an array is its element|s/if (count) {/if (0) {/
the stride is the whole array|s/mem.type->size = size; /mem.type->size = size * count; /
packed_float3 is a type of its own|s/spelled.substr(7) : spelled/spelled : spelled/
columns and rows the wrong way round|s/(columns - 2) \* 3 + (lanes - 2)/(lanes - 2) * 3 + (columns - 2)/
threadgroup memory is a buffer|s/space == 3 ? BindThreadgroup : BindBuffer/BindBuffer/
an unused argument is used|s/arg.used = !has(a, "air.arg_unused");//
a written texture is read|s/has(a, "air.write") ? WriteOnly : ReadOnly/ReadOnly/
one texture of an array|s/|| !arg.count) return m.fail("a resource without a count");/|| !arg.count) return false; arg.count = 1;/
an index that is an expression is 0|s/arg.index)) return true; .*$/arg.index)) arg.index = 0;/
an alignment under 4|s/if (t.align < 4) t.align = 4; .*$//
conditional arguments not marked|s/arg.conditional = conditional;//
a struct's id is that of its first member|s/nested ? indirect : after(indirect, "air.location_index")/nested ? op(info, 0) : after(indirect, "air.location_index")/
a struct takes one id|s/^\t\t\tif (indirect \&\& !nested) one->ids = 1;/\t\t\tif (indirect) one->ids = 1;/
an array of textures is one texture|s/type.compare(0, 6, "array<") == 0/false/
a number in an argument buffer is a resource|s/ \&\& !has(indirect, "air.indirect_constant")//
an array takes one id|s/(count ? count : 1) \* one->ids/one->ids/
a pointer that may be written is read|s/t.access = has(a, "air.read_write") ? "read_write" : /t.access = /
an unknown member type is a float|s/one->kind = Type::Void; .*$/one->dataType = DTFloat;/
BROKEN
echo "air-stages: $n broken variants, every one failed"
