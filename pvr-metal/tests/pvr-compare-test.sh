#!/bin/sh
# SPDX-License-Identifier: MIT-0
# pvr-compare (pvr-metal/tests/compare), which draws with the Pixel 10's driver on a software core what Apple's GPU has drawn, and
# says what is not the same: its own parts under the sanitizers and with one mistake at a time, then the tool over cases with the
# repository's own shaders, whose pictures are worked out here. (Apple's side, reference.m, runs on a Mac only.)
# It needs what pvr-nir-test.sh needs and is skipped, saying so, without it; PVR_METAL_REQUIRE_MESA=1 makes that a failure.
# usage: pvr-metal/tests/pvr-compare-test.sh         (MESA_OUT: where the Mesa build is, default mali-metal/out/mesa)
set -e
cd "$(dirname "$0")/../.."
C=pvr-metal/tests/compare
OUT=${MESA_OUT:-$PWD/mali-metal/out/mesa}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
skip() {
	echo "pvr-compare-test: SKIPPED: $1"
	[ -z "$PVR_METAL_REQUIRE_MESA" ] || exit 1
	exit 0
}
[ -f "$OUT/mali-metal.libs" ] || skip "no build of Mesa in $OUT: pvr-metal/tests/pvr-nir-test.sh makes one"
for t in ${LLVM_AS:-llvm-as llvm-as-19 llvm-as-18 llvm-as-17 llvm-as-16 llvm-as-15}; do
	command -v "$t" >/dev/null && LLVM_AS=$t && break
	LLVM_AS=
done
[ -n "$LLVM_AS" ] || skip "no llvm-as"
python3 - "$tmp" $C "$OUT" <<'PY'
import os, shlex, subprocess, sys
tmp, compare, mesa = sys.argv[1:]
flags = shlex.split(open(mesa + "/mali-metal.cflags").read()) + ["-I" + compare, "-Itools/ios27/metal2/bridge"]
libs = shlex.split(open(mesa + "/mali-metal.libs").read()) + ["-lm", "-lpthread"]
PARTS = ("compare_case.c", "compare_look.c", "compare_test.c")
def wrong(options, changed=None, text=None):
    files = [os.path.join(compare, f) for f in PARTS]
    if changed:
        files[PARTS.index(changed)] = tmp + "/" + changed
        open(tmp + "/" + changed, "w").write(text)
    subprocess.run(["cc", "-std=gnu11", *options, *flags, *files, *libs, "-o", tmp + "/parts"], check=True)
    return subprocess.run([tmp + "/parts", tmp + "/file"], stderr=None if changed is None else subprocess.DEVNULL,
                          stdout=None if changed is None else subprocess.DEVNULL).returncode != 0
if wrong(["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-sign-compare", "-Wno-missing-field-initializers", "-g", "-O1", "-fsanitize=address,undefined",
          "-fno-sanitize-recover=all"]):
    sys.exit("pvr-compare-test: its parts are wrong")
mistakes = [
    ("compare_case.c", "return (n + COMPARE_ALIGN - 1) & ~(COMPARE_ALIGN - 1);", "return n;", "pieces without room between them"),
    ("compare_case.c", "left - sizeof(*piece) < compare_padded(piece->bytes)", "false", "a piece that ends behind the file"),
    ("compare_case.c", "|| p->index != index", "", "a piece of another place"),
    ("compare_case.c", "|| p->stage != stage", "", "a piece of another stage"),
    ("compare_case.c", "(t->type == 5 || t->type == 6 ? 6 : 1)", "1", "a cube with one side"),
    ("compare_case.c", "before = i == level ? all : before;", "before = all;", "every level the last"),
    ("compare_case.c", "t->depth >> level > 1 ? t->depth >> level : 1", "t->depth", "a depth for every level"),
    ("compare_look.c", "if (kind == LOOK_WHOLE) {", "if (false) {", "whole numbers held to what floats are"),
    ("compare_look.c", "|| (isnan(is) && isnan(should))", "", "no number is another than no number"),
    ("compare_look.c", "if (isnan(is) || isnan(should) || ", "if (", "a number for no number"),
    ("compare_look.c", "apart > 1 && isnan(b.part[k])", "apart > 1 && isnan(a.part[k])", "ours is no number: open"),
    ("compare_look.c", "apart > 1 && isnan(b.part[k])", "isnan(b.part[k])", "no number for no number: open"),
    ("compare_look.c", "fmaxf(far, any ? 0 : apart)", "any ? 0 : fmaxf(far, apart)", "one part is no number: the whole texel open"),
    ("compare_look.c", "+ LOOK_RELATIVE * fabsf(should)", "", "large numbers as near as small ones"),
    ("compare_look.c", "fabsf(b) > 1e-20f || fabsf(a) > 1e-20f ?", "true ?", "five for six"),
    ("compare_look.c", "(x & 0x7c00) == 0 && (y & 0x7c00) == 0 ? 1000 :", "", "two for three, as halves"),
    ("compare_look.c", "return fminf(best, far);", "return best;", "halves in a buffer taken for floats"),
    ("compare_look.c", "seen->wrong += far > 1;", "seen->wrong += far > 3;", "three times as far as may be"),
    ("compare_look.c", "turned ? 2 - i : i", "i", "red for blue"),
    ("compare_look.c", "(x < t->width ? is : should)", "is", "ours on both sides"),
]
for name, was, now, what in mistakes:
    text = open(os.path.join(compare, name)).read()
    if text.count(was) != 1:
        sys.exit("pvr-compare-test: the line of a mistake is not there exactly once: " + was)
    if not wrong(["-w"], name, text.replace(was, now)):
        sys.exit("pvr-compare-test: NOT CAUGHT: " + what)
print("pvr-compare-test: its parts are right, %d mistakes caught" % len(mistakes))
subprocess.run(["cc", "-std=gnu11", "-w", *flags, *[os.path.join(compare, f) for f in PARTS], *libs, "-o", tmp + "/parts"], check=True)
PY
python3 pvr-metal/tests/build-tool.py pvr-compare "$OUT" "$tmp/tool"
mkdir "$tmp/air" "$tmp/cases" "$tmp/seen"
for k in tint_vs tint_fs tg_cs; do
	"$LLVM_AS" mali-metal/shaders/mm_$k.ll -o "$tmp/air/$k.bc"
done
"$tmp/parts" "$tmp/air" "$tmp/cases"
"$tmp/tool/pvr-compare" -o "$tmp/seen" "$tmp"/cases/*.case >"$tmp/said" && { echo "pvr-compare-test: it is content with what is wrong"; exit 1; }
if [ "$(cut -d' ' -f1 "$tmp/said" | tr '\n' ' ')" != "same nearly different same different compared: " ] || [ "$(ls "$tmp/seen" | wc -l)" -ne 2 ]; then
	cat "$tmp/said"
	echo "pvr-compare-test: not what these five are"
	exit 1
fi
echo "pvr-compare-test: a picture and a kernel as they have to be, and three that are not"
# how far two pictures are apart, as pvr-compositor's look.py says it: the same, one part of a pixel 2 off, 9 off, and half a picture
python3 - "$tmp/looked" <<'PY'
import os, subprocess, sys
to, row = sys.argv[1], 512 * 4
os.mkdir(to)
apple = bytes(range(256)) * (row * 512 // 256)
at = 100 * row + 7 * 4 + 1  # the green of the pixel at 7, 100
def off(by):
    return apple[:at] + bytes([(apple[at] + by) % 256]) + apple[at + 1:]
CASES = {"same": (apple, 0, "same 262144"), "near": (off(2), 0, "1-2      1"), "far": (off(9), 1, "most   9 at 7,100"), "half": (apple[:row * 256], 1, "no picture of ours")}
for name, (ours, end, says) in CASES.items():
    for who, picture in (("apple", apple), ("ours", ours)):
        open("%s/%s.%s" % (to, name, who), "wb").write(picture)
    done = subprocess.run([sys.executable, "-I", "pvr-metal/tests/compositor/look.py", to, name], capture_output=True, text=True)
    if done.returncode != end or says not in done.stdout:
        sys.exit("pvr-compare-test: look.py about %s: %s%s" % (name, done.stdout, done.stderr))
print("pvr-compare-test: look.py says how far pictures are apart")
PY
