#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What the Pixel 10's GPU is told about images and samplers, and where texels are (pvr-metal/state), on this machine,
# under the address and undefined-behaviour sanitizers; then with one mistake at a time, each of which has to be caught.
# usage: pvr-metal/tests/pvr-state-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <source dir> <output>
	cc -std=c11 -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I tests \
		tests/pvr_state_test.c "$1"/*.c -lm -o "$2"
}
build state "$tmp/pvr_state_test"
"$tmp/pvr_state_test"

python3 - "$tmp" <<'PY'
# one mistake at a time: some by hand, and every bit position and every format's numbers
import concurrent.futures, os, re, shutil, subprocess, sys
tmp = sys.argv[1]
files = {f: open("state/" + f).read() for f in sorted(os.listdir("state")) if f.endswith((".c", ".h"))}
mistakes = []
def mistake(name, was, bad, what):
    if files[name].count(was) < 1:
        sys.exit("pvr-state-test: the line of a mistake is not there: " + was)
    mistakes.append((name, files[name].replace(was, bad, 1), what))
mistake("pvr_image.c", "i->array ? i->layers : PVR_CUBE_SIDES", "i->layers", "a cube without its sides")
mistake("pvr_image.c", "component <= PVR_COMPONENT_3 ? info->from[component] : component", "component", "a swizzle that forgets the format's own")
mistake("pvr_image.c", "i->address % pvr_image_align(i) == 0 && ", "", "an image that starts anywhere")
mistake("pvr_image.c", "i->samples_log2 != 0 ? PVR_SAMPLES_ALIGN : PVR_ADDRESS_ALIGN", "PVR_ADDRESS_ALIGN", "several samples that start where one may")
mistake("pvr_image.c", "i->type == PVR_IMAGE_2D && i->levels == 1 && !i->array", "true", "several samples in any shape")
mistake("pvr_image.c", "(i->type == PVR_IMAGE_LINEAR || i->samples_log2 != 0) &&", "i->type == PVR_IMAGE_LINEAR &&", "several samples of a block")
mistake("pvr_layout.c", "* info->bytes << samples_log2", "* info->bytes", "memory for one sample")
mistake("pvr_layout.c", "(uint64_t)height + PVR_SAMPLES_SIDE - 1u", "(uint64_t)height", "sides cut down to whole tiles")
mistake("pvr_image.c", "i->stride >= i->width && ", "", "rows that overlap")
mistake("pvr_image.c", "i->width == i->height && ", "", "a cube with oblong sides")
mistake("pvr_image.c", "i->level_count <= i->levels - i->first_level && ", "", "levels that are not there")
mistake("pvr_image.c", "(i->type == PVR_IMAGE_CUBE ? PVR_IMAGE_SIDES : 0)", "0", "no state for the sides of a cube")
mistake("pvr_image.c", "\t\tfrom.layers *= PVR_CUBE_SIDES;\n", "", "one side to a cube")
mistake("pvr_image.c", "\t\tn -= PVR_IMAGE_SIDES;\n", "", "a cube's sides from the second level on")
mistake("pvr_image.c", "\tfrom.first_level += n;\n", "", "a state of level 0 for every level")
mistake("pvr_image.c", "\tfrom.level_count -= n;\n", "", "states of levels behind the last")
mistake("pvr_sampler.c", "if (!(level > (float)least / PVR_LEVEL_PARTS)) {", "if (0) {", "a level below the least")
mistake("pvr_sampler.c", "(s->anisotropy & (s->anisotropy - 1u)) == 0", "true", "three samples")
mistake("pvr_sampler.c", "PVR_BIAS_ZERO + pvr", "pvr", "a bias that starts at 0")
mistake("pvr_layout.c", "levels == 1 ? 1 : most", "levels", "layers without room for all levels")
mistake("pvr_layout.c", "log2.width = pvr_log2_up(", "log2.width = pvr_log2_up(1u + ", "sides that are too large")
mistake("pvr_layout.c", "(at[0] & 1u) | (at[1] & 1u) << 1 |", "(at[1] & 1u) | (at[0] & 1u) << 1 |", "x and y the wrong way round in a cell")
mistake("pvr_layout.c", "bit < bits[axis]", "true", "turns taken by a side that has no more")
mistake("pvr_layout.c", "return from > by ? from - by : 0;", "return from - by;", "less than one cell")
mistake("pvr_state_bits.h", "bit % 32u + width > 32u", "false", "a number that ends with its word")
for name in ("pvr_image.c", "pvr_sampler.c"):
    for m in re.finditer(r"#define (PVR_(?:IMAGE|SAMPLER)_\w+)\s+(\d+), (\d+)", files[name]):
        text = files[name]
        bad = text[:m.start(2)] + str(int(m.group(2)) ^ 1) + text[m.end(2):]
        mistakes.append((name, bad, m.group(1) + " a bit off"))
text = files["pvr_pixel.c"]
for m in re.finditer(r"\[(PVR_PIXEL_(\w+))\] = (\{.*?\}, )(\d+), (\d), (true|false), 0x(\w+),", text):
    if m.group(2) == "A8_UNORM":
        continue        # Vulkan's driver had none to compare with
    for group, bad in ((4, str(int(m.group(4)) ^ 1)), (5, str(int(m.group(5)) ^ 1)), (6, "true" if m.group(6) == "false" else "false"),
                       (7, "%x" % (int(m.group(7), 16) ^ 1))):
        mistakes.append(("pvr_pixel.c", text[:m.start(group)] + bad + text[m.end(group):], m.group(1) + ", number %d" % group))
def missed(n):
    name, bad, what = mistakes[n]
    d = "%s/m%d" % (tmp, n)
    os.mkdir(d)
    for f, t in files.items():
        open(d + "/" + f, "w").write(bad if f == name else t)
    subprocess.run(["cc", "-std=c11", "-O1", "-w", "-I" + d, "-Itests", "tests/pvr_state_test.c"] +
        [d + "/" + f for f in files if f.endswith(".c")] + ["-lm", "-o", d + "/test"], check=True)
    # what never ends is stopped by the processor time it takes: by the clock, a busy computer would seem to catch every mistake
    r = subprocess.run(["sh", "-c", 'ulimit -t 60 && exec "$0"', d + "/test"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
    shutil.rmtree(d)
    return None if r else what
with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
    bad = [w for w in pool.map(missed, range(len(mistakes))) if w]
if bad:
    sys.exit("pvr-state-test: NOT CAUGHT: " + "; ".join(bad))
print("pvr-state-test: %d mistakes, all caught" % len(mistakes))
PY
