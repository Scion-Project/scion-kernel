#!/bin/sh
# SPDX-License-Identifier: MIT-0
# pvr-ask (pvr-metal/ask), the questions for the first day with a real chip: every one is put to the core in software here, whose
# answers have to be the known ones; then to that core with one thing done differently, as a chip could do it, and the question it
# is about has to say so, and one that touches nothing of it must not. A job that dies or never ends must not take the others along; when no
# job ends any more, that is the end. Every line has to be on the console as well.
# It needs what pvr-nir-test.sh needs and is skipped, saying so, without it; PVR_METAL_REQUIRE_MESA=1 makes that a failure.
# usage: pvr-metal/tests/pvr-ask-test.sh         (MESA_OUT: where the Mesa build is, default mali-metal/out/mesa. PVR_ONCE=1: the first part, with the sanitizers)
set -e
cd "$(dirname "$0")/../.."
OUT=${MESA_OUT:-$PWD/mali-metal/out/mesa}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
skip() {
	echo "pvr-ask-test: SKIPPED: $1"
	[ -z "$PVR_METAL_REQUIRE_MESA" ] || exit 1
	exit 0
}
[ -f "$OUT/mali-metal.libs" ] || skip "no build of Mesa in $OUT: pvr-metal/tests/pvr-nir-test.sh makes one"
for t in ${LLVM_AS:-llvm-as llvm-as-19 llvm-as-18 llvm-as-17 llvm-as-16 llvm-as-15}; do
	command -v "$t" >/dev/null && LLVM_AS=$t && break
	LLVM_AS=
done
[ -n "$LLVM_AS" ] || skip "no llvm-as"
export LLVM_AS
python3 - "$tmp" "$OUT" "$PVR_ONCE" <<'PY'
import os, shutil, subprocess, sys
tmp, mesa, once = sys.argv[1:]
os.environ["ASAN_OPTIONS"] = "detect_leaks=0"

def build(options, **more):
    subprocess.run([sys.executable, "pvr-metal/tests/build-tool.py", "pvr-ask", mesa, tmp + "/tool", *options], env={**os.environ, **more}, check=True)

def asked(program, *options):
    done = subprocess.run([program, "-d", "fake", *options], stdout=subprocess.PIPE, text=True)
    return done.returncode, done.stdout

def said_there(console):
    return open(console).read().splitlines()

QUESTIONS, NOT_HERE = 53, 6                                                 # those the core cannot do, or that are wrong on purpose
build(["-O1", "-g"] if not once else ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"])
status, said = asked(tmp + "/tool/pvr-ask", "-t", "300", "-w", "60")
if status != 0 or "the GPU does small jobs, after" not in said or "asked: %d as they should be, 0 other, 0 did not end well, %d left out" % (QUESTIONS - NOT_HERE, NOT_HERE) not in said:
    sys.exit(said + "pvr-ask-test: not what the core should say")
print("pvr-ask-test: %d questions, and the core's answers are as they should be" % (QUESTIONS - NOT_HERE))
if once:
    sys.exit()
SIM, CORE = "pvr-metal/compiler/sim/pvr_sim_", "pvr-metal/tests/core/pvr_core_"
chips = [
    (SIM + "float.c", "r = fmaf(s[0], s[1], s[2]);", "{ volatile float product = s[0] * s[1]; r = product + s[2]; }", "exact", "OTHER", "a product rounded before the sum"),
    (SIM + "half.c", "(sign | 0x7c00)", "(sign | 0x7bff)", "halves", "OTHER", "the biggest half for what is too big"),
    (SIM + "texture.c", "*part = linear ? at - floorf(at) : 0.0f;", "*part = linear ? floorf((at - floorf(at)) * 16) / 16 : 0.0f;", "weights", "OTHER", "16 steps between texels"),
    (SIM + "texture.c", "around < side ? around : 2 * side - 1 - around", "around < side ? around : around - side", "edges", "OTHER", "repeated and not mirrored"),
    (SIM + "texture.c", "floorf(level + 0.5f)", "floorf(level)", "levels", "OTHER", "the level below, not the nearest"),
    (SIM + "texture.c", "} else if (beyond[0] || beyond[1]) {", "} else if (false) {", "solids", "OTHER", "a cube's filter that stays on its side"),
    (CORE + "compute.c", "y = i / d->size[0] % d->size[1]", "y = i / d->size[0]", "where", "OTHER", "a row too far in a group"),
    (CORE + "iterate.c", "(source & PVR_CORE_BY_W) != 0)", "false)", "triangle", "OTHER", "colours without the depth's part"),
    (CORE + "triangle.c", "return fabs(e->x) > slope * 1e-9 ? e->x > 0 : e->y > 0;", "return true;", "covers", "OTHER", "both triangles have the edge between them"),
    (CORE + "fragment.c", "(float)(f->at % p->width)", "(float)(f->at % p->width % 32)", "place", "OTHER", "places inside of a tile"),
    (CORE + "fragment.c", "task->t->back, f->at, depth, true)", "task->t->back, f->at, f->depth, true)", "depth", "OTHER", "a shader's own depth ignored"),
    (CORE + "depth.c", "return was == 255 ? 255 : (uint8_t)(was + 1);", "return was;", "stencil", "OTHER", "a stencil that does not count"),
    (CORE + "triangle.c", "if (!(w > 0) || !(size > 0)) {", "__builtin_trap();\n	if (!(w > 0) || !(size > 0)) {", "points", "ENDED", "a chip that dies at the first point"),
    (CORE + "compute.c", "job->core->groups++;", "for (;;) { }", "atomics", "LOST", "a chip on which no job ends any more"),
    (CORE + "triangle.c", "if (!(w > 0) || !(size > 0)) {", "for (;;) { }\n	if (!(w > 0) || !(size > 0)) {", "points", "ENDED", "a picture that never ends"),
]
good = tmp + "/good"
shutil.copy(tmp + "/tool/pvr-ask", good)
for source, was, now, question, word, what in chips:
    text = open(source).read()
    if text.count(was) != 1:
        sys.exit("pvr-ask-test: the line of a mistake is not there exactly once: " + was)
    open(tmp + "/instead.c", "w").write(text.replace(was, now))
    build(["-O1", "-g"], INSTEAD=source + "=" + tmp + "/instead.c")
    untouched = "clear"
    open(tmp + "/console", "w").close()
    status, said = asked(tmp + "/tool/pvr-ask", "-c", tmp + "/console", "-m", good, "-t", "6", question, untouched)
    # a chip that is lost is not asked the next one; any other is, and does that one well
    lost = word == "LOST"
    right = status == 3 and "THE GPU IS LOST" in said and untouched not in said if lost else status == 1 and "   %s: " % word in said and "asked: 1 as they should be" in said
    if not right or said_there(tmp + "/console") != ["pvr-ask: " + line for line in said.splitlines()]:
        sys.exit(said + "pvr-ask-test: NOT CAUGHT by `%s`: %s" % (question, what))
print("pvr-ask-test: %d chips that do one thing differently, and the question about it says so" % len(chips))
PY
