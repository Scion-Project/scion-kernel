#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Metal driver for the Pixel 10's GPU (pvr-metal/driver) on a GPU of the test's own memory, under the address and
# undefined-behaviour sanitizers: memory used again, textures, states, pipelines from Apple's kind of shader (AIR), shaders
# kept on the disk. Then with one mistake at a time, each of which has to be caught.
# It needs the host build of Mesa that mali-metal's checks make (mali-metal/tools/mesa-host.sh) and LLVM's assembler.
# Without them it is skipped, saying so; PVR_METAL_REQUIRE_MESA=1 makes that a failure.
# usage: pvr-metal/tests/pvr-driver-test.sh           (MESA_OUT: where the Mesa build is, default mali-metal/out/mesa)
set -e
cd "$(dirname "$0")/../.."
OUT=${MESA_OUT:-$PWD/mali-metal/out/mesa}
skip() {
	echo "pvr-driver-test: SKIPPED: $1"
	[ -z "$PVR_METAL_REQUIRE_MESA" ] || exit 1
	exit 0
}
[ -f "$OUT/mali-metal.libs" ] || skip "no build of Mesa in $OUT: pvr-metal/tests/pvr-nir-test.sh makes one"
for t in ${LLVM_AS:-llvm-as llvm-as-19 llvm-as-18 llvm-as-17 llvm-as-16 llvm-as-15}; do
	command -v "$t" >/dev/null && LLVM_AS=$t && break
	LLVM_AS=
done
[ -n "$LLVM_AS" ] || skip "no llvm-as"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/air"
for k in tri_vs tint_vs tri_fs tint_fs mrt_fs tg_cs sample_cs texw_cs; do
	"$LLVM_AS" mali-metal/shaders/mm_$k.ll -o "$tmp/air/mm_$k.bc"
done
python3 - "$tmp" "$OUT" <<'PY'
import concurrent.futures, glob, os, platform, shlex, shutil, subprocess, sys
tmp, out = sys.argv[1:]
def folders(*patterns):
    return sorted({d for p in patterns for d in glob.glob(p) if os.path.isdir(d)})
mesa = shlex.split(open(out + "/mali-metal.cflags").read()) + ["-I" + out + "/build/src/compiler/nir"]
libs = shlex.split(open(out + "/mali-metal.libs").read())
warnings = ("-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare -Wno-type-limits").split()
own = ["-I" + d for d in folders("pvr-metal/driver/*", "pvr-metal/stream", "pvr-metal/state", "pvr-metal/compiler", "pvr-metal/compiler/*",
    "pvr-metal/tests/driver", "drivers/gpu/pvr/program", "drivers/gpu/pvr/mmu", "drivers/gpu/pvr/user", "native-metal/include",
    "native-metal/src", "tools/ios27/metal2/bridge")]
sanitizers = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
# the driver and what is under it, native-metal's helpers that know no GPU, and the test
driver = sorted(glob.glob("pvr-metal/driver/*/*.c"))
under = sorted(sum((glob.glob(p) for p in ("pvr-metal/stream/*.c", "pvr-metal/state/*.c", "pvr-metal/compiler/isa/*.c", "pvr-metal/compiler/ir/*.c",
    "pvr-metal/compiler/back/*.c", "pvr-metal/compiler/nir/*.c", "pvr-metal/compiler/graphics/*.c", "native-metal/src/mesa/*.c",
    "native-metal/src/support/*.c", "pvr-metal/tests/driver/*.c")), []))
under.remove("native-metal/src/support/uses.c")         # passes: not written yet
pool = concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JOBS", os.cpu_count())))

def compiled(source, to, extra, first=()):
    o = "%s/%s.o" % (to, os.path.basename(source))
    subprocess.run(["cc", "-std=gnu11", *extra, *first, *own, *mesa, "-c", source, "-o", o], check=True)
    return o
def build(to, extra):
    os.mkdir(to)
    return list(pool.map(lambda s: compiled(s, to, extra + (warnings + ["-Werror"] if "/driver/" in s else ["-w"])), driver + under))
def linked(objects, to, extra):
    r = subprocess.run(["cc", *extra, *objects, *libs, "-lm", "-lpthread", "-o", to], capture_output=True, text=True)
    if r.returncode:
        sys.exit("pvr-driver-test: does not link: " + r.stderr[-2000:])
def run(d, **more):
    # a large mmap randomisation can stop the sanitizers before main
    calm = ["setarch", platform.machine(), "-R"] if shutil.which("setarch") else []
    os.mkdir(d + "/cache")
    return subprocess.run([*calm, d + "/test", tmp + "/air", d + "/cache"], timeout=300, **more).returncode

checked = ["-O1", "-g"] + sanitizers
os.mkdir(tmp + "/c")
linked(build(tmp + "/checked", checked), tmp + "/c/test", checked)
if run(tmp + "/c"):
    sys.exit("pvr-driver-test: failed")
if os.environ.get("PVR_ONCE"):
    sys.exit(0)

mistakes = []
def mistake(name, was, bad, what):
    path = "pvr-metal/driver/" + name
    text = open(path).read()
    if text.count(was) != 1:
        sys.exit("pvr-driver-test: the line of a mistake is not there exactly once: " + was)
    mistakes.append((path, text.replace(was, bad), what))
# memory
mistake("memory/pvr_turns.c", "turns->now < turn + 2 &&", "turns->now < turn + 1 &&", "a turn that is never over while passes come and go")
mistake("memory/pvr_turns.c", "alive[(turns->now + 1) % 2] == 0", "alive[turns->now % 2] == 0", "a turn that ends under a pass")
mistake("memory/pvr_turns.c", "over = turns->now >= turn + 2;", "over = turns->now >= turn + 1;", "what the pass before this one still reads")
mistake("memory/pvr_slots.c", "|| !pvr_turn_over(slots->turns, block->back[side].turn)", "", "a state written over while a pass reads it")
mistake("memory/pvr_slots.c", "block->used -= block->back[side].n;", "", "slots that never come back")
mistake("memory/pvr_slots.c", "\t\tblock->back[side].slots[word] = 0;\n", "", "a slot free for the second time")
mistake("memory/pvr_slots.c", "pvr_slot_block_sweep(slots, block, side);       /*", "/*", "slots of an old turn that wait for the new one")
mistake("memory/pvr_shelf.c", "if (all || pvr_turn_over(shelf->turns, block->turn)) {", "if (true) {", "a pipeline's memory gone under a pass")
mistake("memory/pvr_shelf.c", "\t\t\tblock->users++;\n", "", "a block that goes with the first of its pipelines")
mistake("memory/pvr_shelf.c", "\tpvr_shelf_leave(shelf, shelf->now[kind]);\n\tshelf->now[kind] = block;", "\tshelf->now[kind] = block;", "full blocks that stay for ever")
mistake("memory/pvr_shelf.c", "least + PVR_SHELF_MARGIN > PVR_SHELF_BLOCK ?", "false ?", "a shader larger than a block")
# images
mistake("image/pvr_texels.c", "return (at - bits) & bits;", "return (at + 1) & bits;", "the next texel along one side")
mistake("image/pvr_texels.c", "uint64_t z = first & bits.z;", "uint64_t z = 0;", "a box that does not start at the first slice")
mistake("image/pvr_texels.c", "uint64_t y = first & bits.y;", "uint64_t y = 0;", "a box that does not start at the first row")
mistake("image/pvr_texels.c", "rows->at + k * rows->image + j * rows->row", "rows->at + j * rows->row", "every slice from the same rows")
mistake("image/pvr_image_facts.c", "(image->first_layer + box->layer) * image->layout.layer", "image->first_layer * image->layout.layer", "always the first layer")
mistake("image/pvr_image_facts.c", "(box->width + w - 1) / w", "box->width / w", "a block at the edge that is not whole")
mistake("image/pvr_image_view.c", "image->base + image->first_layer * image->layout.layer;", "image->base;", "a view of a layer that shows the first one")
mistake("image/pvr_image_view.c", "from[asks - MTL_SWIZZLE_RED]", "i", "a swizzle that is not looked at")
mistake("image/pvr_image_view.c", "\timage->seen.first_level += first_level;\n", "", "a view that starts at the first level")
mistake("image/pvr_image_view.c", "\t\tpvr_slot_give(&image->device->states, &state->slot);\n", "", "states of images that are gone")
mistake("image/pvr_image_new.c", "s->type == PVR_IMAGE_CUBE ? s->layers * PVR_CUBE_SIDES : s->layers", "s->layers", "a cube with one side")
mistake("image/pvr_image_new.c", "row != 0 ? PVR_IMAGE_LINEAR : s->type", "s->type", "an image in rows that is told as another")
# states
mistake("state/pvr_states.c", "out.most_level = 0.25f;", "", "levels although Metal said none")
mistake("state/pvr_states.c", "return !zero || out->border == PVR_BORDER_CLEAR;", "return true;", "two colours around one texture")
mistake("state/pvr_states.c", "c->write_mask >> (3 - i)", "c->write_mask >> i", "red's mask for alpha")
mistake("state/pvr_states.c", "pvr_stencil_acts(&out->front) || pvr_stencil_acts(&out->back)", "pvr_stencil_acts(&out->front)", "a stencil for back sides only")
# shaders
mistake("compile/pvr_compile.c", "n = MAX2(n, program->shared[i].index + 1);", "n = MAX2(n, program->shared[i].index);", "a table one too short")
mistake("compile/pvr_key.c", "{ t->format, state->target[i].at,", "{ 0, state->target[i].at,", "a shader for another format from the disk")
mistake("compile/pvr_key.c", "a->offset, a->stride,", "a->offset, 0,", "a shader for vertices closer together from the disk")
mistake("compile/pvr_kept.c", "util_dynarray_append_array(&arrays, uint8_t, p.shared,", "util_dynarray_append_array(&arrays, uint8_t, p.words,", "registers that are not those of the shader")
mistake("pipeline/pvr_render_state.c", "\t\tleft &= ~(1u << pipeline->slot_at[slot]);\n", "", "two vertex buffers that are one")
mistake("pipeline/pvr_render_state.c", "words == 0 || at + words > PVR_PASS_PIXEL_WORDS", "words == 0", "more than a pixel can have")
mistake("pipeline/pvr_render_state.c", "desc->blend[i].set ? desc->blend[i].color_mask : 0xf", "desc->blend[i].color_mask", "nothing written where nobody said a mask")
mistake("pipeline/pvr_render_state.c", "if (!blend->set || !blend->blends) {", "if (true) {", "a pipeline that does not blend")
mistake("pipeline/pvr_render_object.c", "\t\tpvr_shelf_drop(&p->device->shelf, &p->use);\n", "", "pipelines that stay for ever")
plain = ["-O1", "-w"]
objects = build(tmp + "/plain", plain)
def one(n):
    path, text, what = mistakes[n]
    d = "%s/m%d" % (tmp, n)
    os.mkdir(d)
    source = d + "/" + os.path.basename(path)
    open(source, "w").write(text)
    o = compiled(source, d, plain, ["-I" + os.path.dirname(path)])
    linked([o if os.path.basename(x) == os.path.basename(o) else x for x in objects], d + "/test", [])
    try:
        r = run(d, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except subprocess.TimeoutExpired:
        r = 1
    shutil.rmtree(d)
    return None if r else "NOT CAUGHT: " + what
missed = [m for m in pool.map(one, range(len(mistakes))) if m]
if missed:
    sys.exit("\n".join("pvr-driver-test: " + m for m in missed))
print("pvr-driver-test: %d mistakes, all caught" % len(mistakes))
PY
