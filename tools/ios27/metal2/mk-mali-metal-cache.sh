#!/bin/bash
# mk-mali-metal-cache.sh MM_PIPELINES QUARTZCORE_METALLIB JOURNAL OUT [LIBMALI_METAL_DYLIB]
#   The native Metal driver's warm shader cache for the root build (steps.d/82-mtl2-native.sh, WARM_MALI_METAL; default
#   tools/ios27/fullroot/warm-mali-metal, git-ignored). It is compiled from Apple's shader library, so it is never in git.
#   MM_PIPELINES        mali-metal's mm-pipelines (make -C mali-metal pipelines; build it on the Mac mini: the phone's dylib is
#                       built with that clang, and its entries are the ones the phone would write -- NATIVE-METAL.md §8)
#   QUARTZCORE_METALLIB the root's System/Library/Frameworks/QuartzCore.framework/default.metallib (read where it lies)
#   JOURNAL             a phone's pipeline journal (SWEET_MTL2_LOG_PIPELINES=1 in mtl2-env; the "R" lines in /var/local/mtl2.log,
#                       or the pipelines.log the phone agents pull)
#   OUT                 written: OUT/*.bin and OUT/MANIFEST ("quartzcore <sha256>", "entries <n>", "mali_metal <sha256>" when
#                       LIBMALI_METAL_DYLIB is given). Step 82 installs it only on a root whose default.metallib has that sha256.
set -euo pipefail
[[ $# -ge 4 ]] || { sed -n 2,12p "$0" >&2; exit 2; }
MP=$1 QC=$2 J=$3 OUT=$4 LIB=${5:-}
sha() { if command -v shasum >/dev/null; then shasum -a 256 "$@"; else sha256sum "$@"; fi; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
rc=0; MM_PIPELINES_CACHE=$T "$MP" "$QC" "$J" | tail -3 || rc=$?
[[ $rc == 0 ]] || echo "mk-mali-metal-cache: mm-pipelines exit $rc: some pipelines were not built (their entries are missing; the phone compiles them)" >&2
n=$(find "$T/mali-metal" -name '*.bin' 2>/dev/null | wc -l | tr -d ' ')
[[ $n -gt 0 ]] || { echo "mk-mali-metal-cache: no entries written" >&2; exit 1; }
rm -rf "$OUT"; mkdir -p "$OUT"; cp "$T"/mali-metal/*.bin "$OUT/"
{ echo "quartzcore $(sha "$QC" | cut -d' ' -f1)"; echo "entries $n"; [[ -z $LIB ]] || echo "mali_metal $(sha "$LIB" | cut -d' ' -f1)"; } > "$OUT/MANIFEST"
echo "mk-mali-metal-cache: $n entries in $OUT"; cat "$OUT/MANIFEST"
