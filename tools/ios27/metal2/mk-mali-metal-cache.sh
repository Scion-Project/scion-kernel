#!/bin/bash
# mk-mali-metal-cache.sh MM_PIPELINES QUARTZCORE_METALLIB JOURNAL[:JOURNAL...] OUT [LIBMALI_METAL_DYLIB]
#   The native Metal driver's warm shader cache for the root build (steps.d/82-mtl2-native.sh, WARM_MALI_METAL; default
#   tools/ios27/fullroot/warm-mali-metal, git-ignored). It is compiled from Apple's shader libraries, so it is never in git.
#   MM_PIPELINES        mali-metal's mm-pipelines (make -C mali-metal pipelines; build it on the Mac mini: the phone's dylib is
#                       built with that clang, and its entries are the ones the phone would write -- NATIVE-METAL.md §8)
#   QUARTZCORE_METALLIB the root's System/Library/Frameworks/QuartzCore.framework/default.metallib (read where it lies)
#   JOURNAL             a phone's pipeline journal (SWEET_MTL2_LOG_PIPELINES=1 in mtl2-env; the "R" and "S" lines of
#                       /var/local/m2v-cache/u<uid>/pipelines.log, or the pipelines.log the phone agents pull). Several,
#                       joined by ':', are made as one union (a line made twice is made once): the last cache's journals
#                       and a phone's own lines pulled before a reinstall, so the union grows.
#   OUT                 written: OUT/*.bin and OUT/MANIFEST ("quartzcore <sha256>", "entries <n>", "mali_metal <sha256>" when
#                       LIBMALI_METAL_DYLIB is given, "libraries <n>" and "kernels <made>" with MM_CACHE_ROOT). Step 82
#                       and gate/channel/mkroot.sh install it only on a root whose default.metallib (and bundle) match.
#   MM_CACHE_ROOT=DIR   the root (mounted read-only): every .metallib under it is offered too, after QuartzCore's, and a
#                       journal line's function is made from the first library that has it. The journal does not say which
#                       library a function came from, and the key is the function's bitcode, not its library. Without it
#                       only QuartzCore's functions are made: SpringBoard's RenderBox (uber_vertex, path_*) and SiriUICore
#                       pipelines and cameracaptured's (NRFV1, MPSImage, CoreImage, the Cinematic frameworks) were refused
#                       here ("no function ... in the library") and compiled on the phone at every fresh root's first boot.
#                       The root's /private/var/local/mtl2-env MM_* switches (MM_VISIBLE, MM_DEPTH, MM_MSAA ...) are used
#                       as the phone uses them: without MM_VISIBLE=1 a kernel writing a texture is refused here.
#   MM_CACHE_KERNELS    with MM_CACHE_ROOT: "all" (the default) makes every kernel of every library as a compute
#                       pipeline (keyed by the function alone, no layout: the entry newComputePipelineStateWithFunction:
#                       looks up; the journal has no compute pipelines); "none"; or a file of library paths (one a line,
#                       as found under MM_CACHE_ROOT) whose kernels are made. A kernel its process specializes with
#                       constant values has another key and is still compiled on the phone.
set -euo pipefail
[[ $# -ge 4 ]] || { sed -n 2,35p "$0" >&2; exit 2; }
MP=$1 QC=$2 J=$3 OUT=$4 LIB=${5:-}
ROOT=${MM_CACHE_ROOT:-} KERNELS=${MM_CACHE_KERNELS:-all}
. "$(cd "$(dirname "$0")/../.." && pwd)/lib/sh/sha256.sh"     # sha
T=$(mktemp -d "${TMPDIR:-/tmp}/mk-mali-metal-cache.XXXXXX"); trap 'rm -rf "$T"' EXIT

# the journals' union, in the order given (mm-pipelines makes each distinct line once)
IFS=: read -r -a JS <<<"$J"
for j in "${JS[@]}"; do [[ -f $j ]] || { echo "mk-mali-metal-cache: no journal $j" >&2; exit 2; }; cat "$j"; echo; done > "$T/journal.log"
[[ ${#JS[@]} -le 1 ]] || echo "mk-mali-metal-cache: ${#JS[@]} journals, $(grep -c '^R ' "$T/journal.log") R lines"

LIBS=$QC nlibs=1 envs=()
if [[ -n $ROOT ]]; then
	[[ -d $ROOT/System/Library ]] || { echo "mk-mali-metal-cache: MM_CACHE_ROOT $ROOT is not a root" >&2; exit 2; }
	{ echo "$QC"; find "$ROOT" -name '*.metallib' -type f 2>/dev/null | LC_ALL=C sort | grep -vxF "$QC" || true; } > "$T/libraries"
	nlibs=$(wc -l < "$T/libraries" | tr -d ' ')
	LIBS=@$T/libraries
	case $KERNELS in
	all) envs+=(MM_PIPELINES_KERNELS=1) ;;
	none) ;;
	*) [[ -f $KERNELS ]] || { echo "mk-mali-metal-cache: MM_CACHE_KERNELS $KERNELS: no such file" >&2; exit 2; }
	   envs+=("MM_PIPELINES_KERNELS=$KERNELS") ;;
	esac
	E=$ROOT/private/var/local/mtl2-env
	if [[ -f $E ]]; then
		while IFS= read -r l; do envs+=("$l"); done < <(grep -E '^MM_[A-Z0-9_]+=[^ ]*$' "$E" || true)
	else
		echo "mk-mali-metal-cache: $E missing: the driver's default switches (a kernel writing a texture is refused)" >&2
	fi
	echo "mk-mali-metal-cache: $nlibs libraries from $ROOT; kernels: $KERNELS; switches: ${envs[*]:-none}"
fi

rc=0; env ${envs[@]+"${envs[@]}"} MM_PIPELINES_CACHE="$T" "$MP" "$LIBS" "$T/journal.log" > "$T/out" || rc=$?
grep -E 'libraries|R lines|after the first|kernels:|shader cache' "$T/out" || true
[[ $rc == 0 ]] || echo "mk-mali-metal-cache: mm-pipelines exit $rc: some pipelines were not built (their entries are missing; the phone compiles them)" >&2
[[ $rc != 2 ]] || { tail -5 "$T/out" >&2; exit 1; }
n=$(find "$T/mali-metal" -name '*.bin' 2>/dev/null | wc -l | tr -d ' ')
[[ $n -gt 0 ]] || { echo "mk-mali-metal-cache: no entries written" >&2; exit 1; }
rm -rf "$OUT"; mkdir -p "$OUT"; find "$T/mali-metal" -name '*.bin' -exec sh -c 'cp "$@" "$0"' "$OUT" {} +
{ echo "quartzcore $(sha "$QC" | cut -d' ' -f1)"; echo "entries $n"; [[ -z $LIB ]] || echo "mali_metal $(sha "$LIB" | cut -d' ' -f1)"
  [[ -z $ROOT ]] || { echo "libraries $nlibs"; sed -n 's/^mm-pipelines: kernels: [0-9]* in [0-9]* libraries: \([0-9]*\) made.*/kernels \1/p' "$T/out"; }
  echo "journal $(sha "$T/journal.log" | cut -d' ' -f1)"; } > "$OUT/MANIFEST"
echo "mk-mali-metal-cache: $n entries in $OUT"; cat "$OUT/MANIFEST"
