#!/bin/sh
# SPDX-License-Identifier: MIT-0
# pvr-sweep (pvr-metal/tests/sweep), which counts how many functions of a Metal library become programs of the Pixel 10's GPU:
# its own parts under the sanitizers and with one mistake at a time, then the tool over a few of the repository's own shaders.
# The second half needs what pvr-nir-test.sh needs and is skipped, saying so, without it; PVR_METAL_REQUIRE_MESA=1 makes that a failure.
# usage: pvr-metal/tests/pvr-sweep-test.sh           (MESA_OUT: where the Mesa build is, default mali-metal/out/mesa)
set -e
cd "$(dirname "$0")/../.."
S=pvr-metal/tests/sweep
OUT=${MESA_OUT:-$PWD/mali-metal/out/mesa}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 - "$tmp" $S <<'PY'
import os, subprocess, sys
tmp, sweep = sys.argv[1:]
RIGHT = """all made=1 refused=4 crashed=1 slow=0 nothing=1
why     3 refused no room (b7)
why     1 refused a vector of # parts (a)
why     1 crashed no room (d)
"""
PARTS = ("sweep_alone.c", "sweep_reasons.c", "sweep_test.c")
def wrong(options, changed=None, text=None):
    files = [os.path.join(sweep, f) for f in PARTS]
    if changed:
        files[PARTS.index(changed)] = tmp + "/" + changed
        open(tmp + "/" + changed, "w").write(text)
    subprocess.run(["cc", "-std=gnu11", *options, "-I" + sweep, *files, "-o", tmp + "/parts"], check=True)
    r = subprocess.run([tmp + "/parts"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    return r.returncode != 0 or r.stdout != RIGHT, r.stdout
bad, said = wrong(["-Wall", "-Wextra", "-Werror", "-g", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"])
if bad:
    sys.exit("pvr-sweep-test: its parts are wrong:\n" + said)
mistakes = [
    ("sweep_alone.c", "WTERMSIG(status) == SIGALRM ? SWEEP_SLOW : SWEEP_CRASHED", "SWEEP_CRASHED", "one that takes too long has crashed"),
    ("sweep_alone.c", "alarm(seconds);", "alarm(60);", "a minute for everybody"),
    ("sweep_alone.c", "\t\tresult->end = SWEEP_CRASHED;\n\t\tsnprintf(result->why, sizeof(result->why), \"it left", "\t\tsnprintf(result->why, sizeof(result->why), \"it left",
     "one that just leaves is made"),
    ("sweep_alone.c", "if (line[0] != 0) {", "{", "an empty last line for a reason"),
    ("sweep_alone.c", "memset(shared, 0, sizeof(*shared));", "", "the reason of the function before"),
    ("sweep_reasons.c", "behind != NULL ? behind + 2 : why", "why", "a reason for each function's name"),
    ("sweep_reasons.c", "sweep.list[i].end != result->end || ", "", "a crash counted as a refusal"),
    ("sweep_reasons.c", " && strncmp(why, \" -- \", 4) != 0", "", "the explanation is part of the reason"),
    ("sweep_reasons.c", "(x->count < y->count) - (x->count > y->count)", "(x->count > y->count) - (x->count < y->count)", "the rarest reason first"),
]
for name, was, now, what in mistakes:
    text = open(os.path.join(sweep, name)).read()
    if was not in text:
        sys.exit("pvr-sweep-test: the line of a mistake is not there: " + was)
    if not wrong(["-w"], name, text.replace(was, now))[0]:
        sys.exit("pvr-sweep-test: NOT CAUGHT: " + what)
print("pvr-sweep-test: its parts are right, %d mistakes caught" % len(mistakes))
PY
skip() {
	echo "pvr-sweep-test: SKIPPED the tool: $1"
	[ -z "$PVR_METAL_REQUIRE_MESA" ] || exit 1
	exit 0
}
[ -f "$OUT/mali-metal.libs" ] || skip "no build of Mesa in $OUT: pvr-metal/tests/pvr-nir-test.sh makes one"
for t in ${LLVM_AS:-llvm-as llvm-as-19 llvm-as-18 llvm-as-17 llvm-as-16 llvm-as-15}; do
	command -v "$t" >/dev/null && LLVM_AS=$t && break
	LLVM_AS=
done
[ -n "$LLVM_AS" ] || skip "no llvm-as"
python3 pvr-metal/tests/build-tool.py pvr-sweep "$OUT" "$tmp/tool"
for k in tri_vs tint_fs tg_cs; do
	"$LLVM_AS" mali-metal/shaders/mm_$k.ll -o "$tmp/$k.bc"
done
# and one that calls a function there is none of
sed 's/air\.sample_texture_2d\.v4f32/air.sample_nothing_2d.v4f32/' mali-metal/shaders/mm_tint_fs.ll | "$LLVM_AS" -o "$tmp/none.bc"
"$tmp/tool/pvr-sweep" "$tmp/tri_vs.bc" "$tmp/tint_fs.bc" "$tmp/tg_cs.bc" "$tmp/none.bc" >"$tmp/said" || { cat "$tmp/said"; exit 1; }
if ! grep -q '^all made=3 refused=1 crashed=0 slow=0 nothing=0$' "$tmp/said" || ! grep -q '^refused f .*sample_nothing' "$tmp/said"; then
	cat "$tmp/said"
	echo "pvr-sweep-test: not what becomes of these four"
	exit 1
fi
echo "pvr-sweep-test: three functions made, and one refused that asks for what there is not"
