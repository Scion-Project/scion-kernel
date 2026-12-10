#!/bin/sh
# tools/ios27/metal/pipeline-log-test.sh: in the frontend as mk-bundle27.sh builds it (tools/ios27/metal2 with its patches applied
# in its order), every way a pipeline creation fails is logged with its reason under NBLOG_PIPELINE's own budget (N11: N10.2's
# abort, "Metal failed to build render pipeline", had its reason only in a scan of backboardd's memory, NBLOG's 64 lines spent).
#   1. no pipeline refusal goes through NBLOG (whose 64 lines run out), and NBLOG_PIPELINE has its own counter;
#   2. in sweetRenderPipeline and the two synchronous compute creations, every failed return is on a line, or after a line of
#      the same block, that calls NBLOG_PIPELINE.
# The twin: the same checks on the tree without frontend-pipeline-log.diff must fail (else they check nothing).
# Linux or macOS; needs patch(1) and awk.   sh tools/ios27/metal/pipeline-log-test.sh
set -u
command -v patch >/dev/null 2>&1 || { echo "pipeline-log-test: no patch(1): skipped"; exit 0; }
M=$(cd "$(dirname "$0")" && pwd); SB=$(cd "$M/../../.." && pwd)
list=$(sed -n 's/.*for p in \(.*\); do patch .*tools\/ios27\/metal\/patches\/\$p\.diff.*/\1/p' "$M/mk-bundle27.sh")
case " $list " in *" frontend-pipeline-log "*) ;; *) echo "pipeline-log-test: mk-bundle27.sh does not apply frontend-pipeline-log"; exit 1;; esac
T=$(mktemp -d "${TMPDIR:-/tmp}/sb-pipeline-log.XXXXXX"); trap 'rm -rf "$T"' EXIT

# build <dir> <patches...>: tools/ios27/metal2 with these patches applied
build() {
	d=$1; shift; mkdir -p "$d/tools/ios27"; cp -R "$SB/tools/ios27/metal2" "$d/tools/ios27/"
	for p in "$@"; do patch -s -p1 -d "$d" < "$M/patches/$p.diff" || { echo "pipeline-log-test: $p does not apply"; exit 1; }; done
}
# check <frontend.mm>: prints each problem, exit status 0 when none
check() {
	f=$1; bad=0
	if grep -n 'NBLOG(@"native-metal: [a-z]* pipeline' "$f"; then echo "  ^ a pipeline refusal through NBLOG (64 lines a process)"; bad=1; fi
	grep -q 'gPipelineLogged.fetch_add' "$f" || { echo "  no NBLOG_PIPELINE budget of its own"; bad=1; }
	awk '
	/^static NBRenderPipeline \*sweetRenderPipeline\(/ || /^- \(id<MTLComputePipelineState>\)newComputePipelineStateWith(Function|Descriptor):.*options:\(MTLPipelineOption\)options$/ { inf=1; logged=0; name=$0; next }
	inf && /^}/ { inf=0; next }
	inf && /NBLOG_PIPELINE/ { logged=1 }
	inf && /return nil;|return \(NBRenderPipeline \*\)nbFailed|return nbFailed/ {
		if (!logged) { printf "  unlogged failure: %s\n    in %s\n", $0, substr(name, 1, 100); bad=1 }
	}
	inf && /^ [^ ]/ && !/NBLOG_PIPELINE/ && !/return nil;/ { logged=0 }
	inf && /^ if\(/ && /NBLOG_PIPELINE/ { logged=1 }
	END { exit bad }' "$f" || bad=1
	return $bad
}

build "$T/with" $list
# the twin: the patches before frontend-pipeline-log only (a later one may take its context: frontend-texture-log does)
without=$(echo "$list" | sed 's/ *frontend-pipeline-log.*//')
build "$T/without" $without
F=tools/ios27/metal2/NativeBridgeMetalFrontend.mm
fail=0
echo "-- the frontend as mk-bundle27.sh builds it"
if check "$T/with/$F"; then echo "   every pipeline failure is logged under NBLOG_PIPELINE"; else fail=1; fi
echo "-- twin: without frontend-pipeline-log.diff the check must fail"
if check "$T/without/$F" > "$T/twin.out"; then echo "   it passed: the check sees nothing"; fail=1; else echo "   it fails ($(grep -c . "$T/twin.out") lines), as it should"; fi
[ $fail -eq 0 ] && echo "pipeline-log-test: ok" || echo "pipeline-log-test: FAILED"
exit $fail
