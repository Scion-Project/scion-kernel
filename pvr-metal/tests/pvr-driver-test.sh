#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Metal driver for the Pixel 10's GPU (pvr-metal/driver) on a GPU of the test's own memory, under the address and
# undefined-behaviour sanitizers: memory used again, textures, states, pipelines from Apple's kind of shader (AIR), shaders
# kept on the disk, passes read back out of their command lists, what a job waits for, and Metal's own calls over all of it
# (native-metal). Then with one mistake at a time, each of which has to be caught.
# It needs the host build of Mesa that mali-metal's checks make (mali-metal/tools/mesa-host.sh) and LLVM's assembler.
# Without them it is skipped, saying so; PVR_METAL_REQUIRE_MESA=1 makes that a failure.
# usage: pvr-metal/tests/pvr-driver-test.sh           (MESA_OUT: where the Mesa build is, default mali-metal/out/mesa;
#        PVR_ONCE=1: no mistakes; PVR_ONLY=TEXT: only those in files with TEXT in their names)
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
mkdir "$tmp/ll"
python3 pvr-metal/tests/air/sets.py "$tmp/ll"
python3 pvr-metal/tests/air/grid.py "$tmp/ll"
python3 pvr-metal/tests/air/links.py "$tmp/ll"
python3 pvr-metal/tests/air/four.py "$tmp/ll"
for k in sets_cs set_tint_fs last_texture_cs past_texture_cs links_vs links_fs four_vs four_fs four_number_fs four_mask_fs four_inside_fs grid_cs; do
	"$LLVM_AS" "$tmp/ll/pvr_$k.ll" -o "$tmp/air/pvr_$k.bc"
done
# the core is software, and on a busy computer a job of it can take more than the five seconds the driver's watchdog gives a GPU
export MM_WATCHDOG_S=${MM_WATCHDOG_S:-120}
python3 - "$tmp" "$OUT" <<'PY'
import concurrent.futures, glob, os, platform, shlex, shutil, subprocess, sys
tmp, out = sys.argv[1:]
def folders(*patterns):
    return sorted({d for p in patterns for d in glob.glob(p) if os.path.isdir(d)})
mesa = shlex.split(open(out + "/mali-metal.cflags").read()) + ["-I" + out + "/build/src/compiler/nir"]
libs = shlex.split(open(out + "/mali-metal.libs").read())
warnings = ("-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare -Wno-type-limits").split()
apple = ["-framework", "CoreFoundation", "-framework", "IOKit"] if sys.platform == "darwin" else []
own = ["-I" + d for d in folders("pvr-metal/driver/*", "pvr-metal/stream", "pvr-metal/state", "pvr-metal/compiler", "pvr-metal/compiler/*",
    "pvr-metal/tests", "pvr-metal/tests/driver", "pvr-metal/tests/core", "drivers/gpu/pvr/program", "drivers/gpu/pvr/mmu", "drivers/gpu/pvr/user", "native-metal/include",
    "native-metal/src", "tools/ios27/metal2/bridge")]
sanitizers = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
# the driver and what is under it, all of native-metal with a refusing stub for each call it does not have, and the test
driver = sorted(glob.glob("pvr-metal/driver/*/*.c"))
under = sorted(sum((glob.glob(p) for p in ("pvr-metal/stream/*.c", "pvr-metal/state/*.c", "pvr-metal/compiler/isa/*.c", "pvr-metal/compiler/ir/*.c",
    "pvr-metal/compiler/back/*.c", "pvr-metal/compiler/nir/*.c", "pvr-metal/compiler/graphics/*.c",
    "native-metal/src/*/*.c", "pvr-metal/tests/driver/*.c")), []))
gen = tmp + "/gen"
os.mkdir(gen)
subprocess.run([sys.executable, "native-metal/tools/gen-stubs.py", "tools/ios27/metal2/bridge/NativeMetalObjects.h", gen,
    *glob.glob("native-metal/src/*/*.c")], check=True, stderr=subprocess.DEVNULL)
own += ["-I" + gen, "-DRUN_TEXELS=1310720u"]               # the tables of a conversion are one texture
under.append(gen + "/stubs.c")
# what reads a command list as the core does, and what runs a shader as it does
under += ["pvr-metal/tests/pvr_stream_walk.c", "pvr-metal/tests/pvr_fake_memory.c", "pvr-metal/tests/pvr_nir_run.c", "pvr-metal/tests/pvr_nir_run_draw.c", *glob.glob("pvr-metal/compiler/sim/*.c"),
    *sorted(glob.glob("pvr-metal/tests/core/*.c"))]
pool = concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JOBS", os.cpu_count())))

def compiled(source, to, extra, first=()):
    o = "%s/%s.o" % (to, os.path.basename(source))
    subprocess.run(["cc", "-std=gnu11", *extra, *first, *own, *mesa, "-c", source, "-o", o], check=True)
    return o
def build(to, extra):
    os.mkdir(to)
    return list(pool.map(lambda s: compiled(s, to, extra + (warnings + ["-Werror"] if "/driver/" in s or "/core/" in s else ["-w"])), driver + under))
def linked(objects, to, extra):
    r = subprocess.run(["cc", *extra, *objects, *libs, *apple, "-lm", "-lpthread", "-o", to], capture_output=True, text=True)
    if r.returncode:
        sys.exit("pvr-driver-test: does not link: " + r.stderr[-2000:])
def run(d, **more):
    # a large mmap randomisation can stop the sanitizers before main
    calm = ["setarch", platform.machine(), "-R"] if shutil.which("setarch") else []
    os.mkdir(d + "/cache")
    # what never ends is stopped by the processor time it takes: by the clock, a busy computer would seem to catch every mistake
    return subprocess.run(["sh", "-c", 'ulimit -t 300 && exec "$@"', "sh", *calm, d + "/test", tmp + "/air", d + "/cache"], timeout=1800, **more).returncode

checked = ["-O1", "-g"] + sanitizers
os.mkdir(tmp + "/c")
linked(build(tmp + "/checked", checked), tmp + "/c/test", checked)
if run(tmp + "/c"):
    sys.exit("pvr-driver-test: failed")
if os.environ.get("PVR_ONCE"):
    sys.exit(0)

mistakes = []
def mistake(name, was, bad, what, root="pvr-metal/driver/"):
    path = root + name
    text = open(path).read()
    if text.count(was) != 1:
        sys.exit("pvr-driver-test: the line of a mistake is not there exactly once: " + was)
    if os.environ.get("PVR_ONLY", "") in path:
        mistakes.append((path, text.replace(was, bad), what))
# memory
mistake("memory/pvr_turns.c", "turns->now < turn + 2 &&", "turns->now < turn + 1 &&", "a turn that is never over while passes come and go")
mistake("memory/pvr_turns.c", "alive[(turns->now + 1) % 2] == 0", "alive[turns->now % 2] == 0", "a turn that ends under a pass")
mistake("memory/pvr_turns.c", "over = turns->now >= turn + 2;", "over = turns->now >= turn + 1;", "what the pass before this one still reads")
mistake("memory/pvr_slots.c", "|| !pvr_turn_over(slots->turns, block->back[side].turn)", "", "a state written over while a pass reads it")
mistake("memory/pvr_slots.c", "starts &= starts >> 1;", "", "slots next to each other that somebody else has")
mistake("memory/pvr_slots.c", "|= pvr_slot_bits(at, slot->count);", "|= pvr_slot_bits(at, 1);", "a row of slots of which one comes back")
mistake("memory/pvr_slots.c", "block->used -= block->back[side].n;", "", "slots that never come back")
mistake("memory/pvr_slots.c", "\t\tblock->back[side].slots[word] = 0;\n", "", "a slot free for the second time")
mistake("memory/pvr_slots.c", "pvr_slot_block_sweep(slots, block, side);       /*", "/*", "slots of an old turn that wait for the new one")
mistake("memory/pvr_shelf.c", "if (all || pvr_turn_over(shelf->turns, block->turn)) {", "if (true) {", "a pipeline's memory gone under a pass")
mistake("memory/pvr_shelf.c", "\t\t\tblock->users++;\n", "", "a block that goes with the first of its pipelines")
mistake("memory/pvr_shelf.c", "\tpvr_shelf_leave(shelf, shelf->now[kind]);\n\tshelf->now[kind] = block;", "\tshelf->now[kind] = block;", "full blocks that stay for ever")
mistake("memory/pvr_shelf.c", "least + PVR_SHELF_MARGIN > PVR_SHELF_BLOCK ?", "false ?", "a shader larger than a block")
# the driver's own functions
mistake("compile/pvr_builtin.c", "nir_src_as_uint(in->src[0]) / 4)", "nir_src_as_uint(in->src[0]) / 8)", "a conversion that takes a row for a column")
mistake("compile/pvr_builtin.c", "is = nir_u2u16(b, nir_f2u32(b, nir_load_frag_coord_xy(b)));", "is = nir_u2u16(b, nir_f2u32(b, nir_fadd_imm(b, nir_load_frag_coord_xy(b), 0.5)));", "a conversion of the pixel beside this one")
mistake("compile/pvr_builtin.c", "*place = pvr_builtin_attribute(b, 1);", "*place = pvr_builtin_attribute(b, 0);", "a texture's place that is the corner's")
mistake("compile/pvr_builtin.c", "builtin->solid[0], builtin->solid[1], builtin->solid[2]", "builtin->solid[2], builtin->solid[1], builtin->solid[0]", "a colour the wrong way round")
mistake("pipeline/pvr_render_object.c", "if ((desc->vs_air == NULL) != (desc->fs_air == NULL)) {", "if (false) {", "half a pipeline of the driver's own")
mistake("compile/pvr_builtin.c", "_mesa_blake3_update(b, builtin->conv, sizeof(*builtin->conv));", "", "one conversion taken for another")
# images
mistake("stream/pvr_picture.c", "PVR_ROWS_ALIGN - 1", "255", "a surface that starts on 64 bytes and is not drawn to", "pvr-metal/")
mistake("image/pvr_image_new.c", ".stride = row / bytes }", ".stride = s->width }", "rows read as if they were as long as the picture is wide")
mistake("pass/pvr_pass_targets.c", ".width = pvr_pass_side(desc, false)", ".width = desc->width", "a pass that has to say how wide it is")
mistake("pass/pvr_pass_targets.c", "least == 0 ? side[down] : MIN2(least, side[down])", "MAX2(least, side[down])", "a pass as large as its largest attachment")
mistake("pass/pvr_pass_targets.c", ".stride = image->row / pvr_pixel_info(image->seen.pixel)->bytes }", ".stride = (image->seen.width + 1) & ~1u }", "rows drawn as long as the picture is wide")
mistake("tests/core/pvr_core_store.c", "PVR_ROWS_ALIGN - 1 : 3", "0xff : 3", "a core that wants 256 bytes of a surface", "pvr-metal/")
mistake("image/pvr_texels.c", "return (at - bits) & bits;", "return (at + 1) & bits;", "the next texel along one side")
mistake("image/pvr_texels.c", "uint64_t z = first & bits.z;", "uint64_t z = 0;", "a box that does not start at the first slice")
mistake("image/pvr_texels.c", "uint64_t y = first & bits.y;", "uint64_t y = 0;", "a box that does not start at the first row")
mistake("image/pvr_texels.c", "rows->at + k * rows->image + j * rows->row", "rows->at + j * rows->row", "every slice from the same rows")
mistake("image/pvr_image_facts.c", "(image->first_layer + box->layer) * image->layout.layer", "image->first_layer * image->layout.layer", "always the first layer")
mistake("image/pvr_image_facts.c", "(box->width + w - 1) / w", "box->width / w", "a block at the edge that is not whole")
mistake("image/pvr_image_view.c", "image->base + image->first_layer * image->layout.layer;", "image->base;", "a view of a layer that shows the first one")
mistake("image/pvr_image_view.c", "from[asks - MTL_SWIZZLE_RED]", "i", "a swizzle that is not looked at")
mistake("image/pvr_image_view.c", "\timage->seen.first_level += first_level;\n", "", "a view that starts at the first level")
mistake("image/pvr_image_view.c", "pvr_image_state_of(&image->seen, n, word[n])", "pvr_image_state_of(&image->seen, 0, word[n])", "a state of level 0 for every level")
mistake("image/pvr_image_view.c", "memcpy(state->slot.words, word, states * sizeof(word[0]));", "memcpy(state->slot.words, word, image->seen.level_count * sizeof(word[0]));", "the last state of a cube's sides missing")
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
mistake("compile/pvr_kept.c", "pvr_kept_add(&arrays, p.shared,", "pvr_kept_add(&arrays, p.words,", "registers that are not those of the shader")
mistake("pipeline/pvr_render_state.c", "\t\tleft &= ~(1u << pipeline->slot_at[slot]);\n", "", "two vertex buffers that are one")
mistake("pipeline/pvr_render_state.c", "words == 0 || at + words > PVR_PASS_PIXEL_WORDS", "words == 0", "more than a pixel can have")
mistake("pipeline/pvr_render_state.c", "desc->blend[i].set ? desc->blend[i].color_mask : 0xf", "desc->blend[i].color_mask", "nothing written where nobody said a mask")
mistake("pipeline/pvr_render_state.c", "if (!blend->set || !blend->blends) {", "if (true) {", "a pipeline that does not blend")
mistake("pipeline/pvr_render_object.c", "\t\tpvr_shelf_drop(&p->device->shelf, &p->use);\n", "", "pipelines that stay for ever")
# passes
mistake("memory/pvr_blocks.c", ".used = block->used };", ".used = 0 };", "code written over code that the core may still have")
mistake("memory/pvr_blocks.c", "if (!pvr_block_is_code(kind)) {", "if (true) {", "blocks for code that start again")
mistake("memory/pvr_blocks.c", "if (over && pvr_block_reset(", "if (pvr_block_reset(", "a failed pass's blocks given to the next")
mistake("memory/pvr_blocks.c", "own->started[kind] = block->used;", "", "what others wrote counted as the pass's")
mistake("device/pvr_common.c", "\t\tmemcpy(common->fetch.words, word, sizeof(word));\n", "", "a sampler of zeros")
mistake("pass/pvr_starts.c", "memcmp(&one->state, state, sizeof(*state)) != 0", "true", "a start shader for every pass")
mistake("pass/pvr_pass.c", "\t\tmm_bo_cache_disown(&dev->memory, pass->lent[i].gpu);\n", "", "memory lent once and never again")
mistake("pass/pvr_pass.c", "\t\tif (over) {\n\t\t\tmm_bo_cache_put", "\t\tif (true) {\n\t\t\tmm_bo_cache_put", "a failed pass's targets given to the next")
mistake("pass/pvr_pass.c", " && !pass->picture.pass.everywhere;", ";", "a clear without draws that is left out")
mistake("pass/pvr_pass.c", "\t\tmm_uses_add(&pass->uses, r->gpu, r->size, r->written, r->kind, r->slot);\n", "\t\t(void)r;\n", "vertices nobody knows of")
mistake("device/pvr_switches.c", "(count == 4 && mm_switch_msaa())", "count == 4", "several samples without being asked for")
mistake("device/pvr_switches.c", "count == 4 ? 2 : 0", "0", "one sample for four")
mistake("pass/pvr_pass_draw.c", "p->samples_log2 != pass->samples_log2", "false", "a pipeline for other samples")
mistake("pass/pvr_pass_targets.c", "pass->width, pass->height, pass->samples_log2);", "pass->width, pass->height, 0);", "memory for one sample of four")
mistake("pass/pvr_pass_targets.c", ".samples_log2 = pass->samples_log2, .address", ".address", "a tile that begins again with one sample")
mistake("pass/pvr_pass_targets.c", "image->base != 0 && many", "false", "a texture of one sample in a pass of four")
mistake("pass/pvr_pass_targets.c", "extent.gpu, extent.bytes, true, MM_USE_TARGET, i);", "extent.gpu, extent.bytes, false, MM_USE_TARGET, i);", "an average nobody waits for")
mistake("pass/pvr_pass_targets.c", "util_format_is_pure_integer(mm_pipe_format(from->format->mtl))", "false", "the average of whole numbers")
mistake("pass/pvr_pass_targets.c", "to->format->mtl != from->format->mtl", "false", "an average in another format")
mistake("pass/pvr_pass_targets.c", "\tif (zs->store == MM_STORE_RESOLVE) {", "\tif (false) {", "an average of depths")
mistake("pass/pvr_pass_targets.c", "\t\treturn extent;\n\t}\n\tpvr_target_order", "\t}\n\tpvr_target_order", "depth of one sample of four")
mistake("pass/pvr_pass_targets.c", "if (image->samples == 0) {", "if (true) {", "memory a texture has for its samples, and more")
mistake("pass/pvr_pass_targets.c", "mm_uses_add(&pass->uses, image->samples, *bytes, true", "mm_uses_add(&pass->uses, image->samples, *bytes, false", "two passes that write the same samples")
mistake("image/pvr_image_new.c", "if (samples <= 1 || !pvr_device_samples(samples, log2)) {", "if (!pvr_device_samples(samples, log2)) {", "a texture of several samples that has one")
mistake("pass/pvr_pass_targets.c", "? 1u << (log2->width - level) : 1", "? 1u << log2->width : 1", "a level in the order of its texture")
mistake("pass/pvr_pass_targets.c", "again || state->target[i].starts == PVR_START_IMAGE", "state->target[i].starts == PVR_START_IMAGE", "a tile cleared for the second time")
mistake("pass/pvr_pass_targets.c", "\tpvr_view_components((enum pvr_format_view)t->image->format->view, seen.swizzle);\n", "", "a target loaded through its swizzle")
mistake("pass/pvr_pass_targets.c", "target->stores, MM_USE_TARGET, i);", "false, MM_USE_TARGET, i);", "a target nobody waits for")
mistake("pass/pvr_pass_bind.c", "last->bytes == from->size && memcmp(last->data, from->cpu, from->size) == 0", "last->bytes == from->size", "bytes of the draw before")
mistake("pass/pvr_pass_bind.c", "\t\t*changed = *changed || other;\n", "", "a buffer the encoder is not told of")
mistake("pass/pvr_pass_bind.c", "(wants->written_textures & given->written) >> i & 1", "false", "a texture a kernel writes")
mistake("pass/pvr_pass_draw.c", "(uint16_t)MIN2((uint64_t)s[1] + s[3], pass->height)", "(uint16_t)(s[1] + s[3])", "a scissor past the target")
mistake("pass/pvr_pass_draw.c", "const bool depth = zs->set && pass->has_depth,", "const bool depth = zs->set,", "a depth test without depth")
mistake("pass/pvr_pass_draw.c", "from = MIN2((uint64_t)p->slot_stride[slot] * d->vertex_start, size);", "", "vertices before the first one")
mistake("pass/pvr_pass_draw.c", "\t\tpass->pipeline = NULL;\n\t\tpass->encoder.changed = PVR_CHANGED_ALL;\n", "", "a refused draw that takes the next one's changes with it")
mistake("pass/pvr_pass_compute.c", "pvr_pass_lend(pass, each * PVR_CDM_GROUPS)", "pvr_pass_lend(pass, each)", "memory for one group of many")
mistake("pass/pvr_pass_compute.c", "pass->drawn.draws != 0 ? pvr_grid_barrier", "false ? pvr_grid_barrier", "dispatches side by side")
mistake("pass/pvr_pass_compute.c", "pvr_dispatch_is_stale(&pass->wrote, d) ?", "false ?", "an image read in the job that wrote it")
mistake("pass/pvr_pass_compute.c", "\tpass->wrote = (struct pvr_wrote){ 0 };\n", "", "what an earlier job wrote taken for this one's")
mistake("pass/pvr_pass_compute.c", "if (i < MM_MAX_TEXTURES) {", "if (false) {", "images taken for buffers")
mistake("pass/pvr_pass_parts.c", "(reach->image || wrote->at[i].image) &&", "", "a job for each dispatch that reads a buffer")
mistake("pass/pvr_pass_parts.c", "(reach->image || wrote->at[i].image) &&", "reach->image &&", "a buffer over an image that was written")
mistake("pass/pvr_pass_parts.c", "(reach->image || wrote->at[i].image) &&", "wrote->at[i].image &&", "an image over a buffer that was written")
mistake("pass/pvr_pass_parts.c", "\t\twrote->more = true;\n", "", "more memory written than there is room to say")
mistake("pass/pvr_pass_parts.c", "return wrote->more_images || (", "return (", "a buffer over an image there was no room to write down")
mistake("pass/pvr_pass_parts.c", "(wrote->more && reach->image);", "wrote->more;", "a job for each buffer when much was written")
mistake("pass/pvr_pass.c", "pass->uses.nr = pass->early.nr = pass->parts.n = 0;", "pass->uses.nr = pass->early.nr = 0;", "the parts of the pass before")
mistake("gpu/pvr_submit.c", "i < work->n_before && taken;", "i < work->n_before;", "a part behind one that was not taken")
mistake("gpu/pvr_submit.c", "\t\twork->before[i] = part.job;\n", "", "parts whose numbers are lost")
mistake("gpu/pvr_submit.c", "taken = taken && pvr_submit_one(gpu, work, last);", "taken = pvr_submit_one(gpu, work, last);", "the last part of a pass whose first was not taken")
# numbers
mistake("gpu/pvr_submit.c", "if (gpu->ops->over(impl, (enum pvr_user_queue)queue) >= place) {", "if (queue != (number >> PVR_PLACE_BITS != 0 ? 0 : 1)) {", "a wait for one queue of two")
mistake("gpu/pvr_submit.c", "return last - (uint32_t)((uint32_t)last - low);", "return low;", "a place without its high bits")
mistake("gpu/pvr_submit.c", "if (gpu->ops->failures(gpu->gpu.impl) == work->failures) {", "if (true) {", "a failure nobody hears of")
mistake("gpu/pvr_submit.c", "|| state == PVR_USER_FAILED);", "|| state != PVR_USER_NOT_YET);", "all passes failed for one")
# what a job waits for
mistake("gpu/pvr_hazards.c", "(r->written || past->range[k].written) &&", "", "two that only read, one behind the other")
mistake("gpu/pvr_hazards.c", "(r->written || past->range[k].written) &&", "past->range[k].written &&", "what is written over while it is read")
mistake("gpu/pvr_hazards.c", "r->gpu < past->range[k].to &&", "r->gpu <= past->range[k].to &&", "neighbours that wait for each other")
mistake("gpu/pvr_hazards.c", "return place > over ? PVR_USER_JOB(queue, place) : 0;", "return 0;", "a job so long ago that it is forgotten")
mistake("gpu/pvr_hazards.c", "\t\thazards->last[work->job.queue] = place;\n", "", "nobody waits for anything")
mistake("gpu/pvr_hazards.c", "over[PVR_USER_COMPUTE], &work->uses);", "over[PVR_USER_COMPUTE], &work->early);", "a texture pixels need before a kernel has made it")
mistake("gpu/pvr_shares.c", "\t*each = share->each;\n", "", "jobs side by side with shares of different sizes")
mistake("gpu/pvr_shares.c", "\t\tshare->old = share->last;\n", "", "more scratch while others still have less")
mistake("gpu/pvr_shares.c", "if (share->old > over) {", "if (share->old >= over) {", "a wait for what is through")
mistake("gpu/pvr_shares.c", "&job->pass.fragment_scratch, job->queue, over[job->queue], &job->pixels);", "&job->pass.fragment_scratch, job->queue, over[job->queue], &job->vertices);", "vertices that wait for pixels")
mistake("gpu/pvr_shares.c", "= job->grid.scratch != 0 ? place :", "= 1 ? place :", "a job without scratch waited for")
# the kernel's side of memory and jobs
mistake("kernel/pvr_kernel.c", "(bytes + k->page - 1) & ~(k->page - 1)", "bytes", "sizes that are not whole pages")
mistake("kernel/pvr_kernel.c", ".pages = (uintptr_t)cpu - inside,", ".pages = (uintptr_t)cpu,", "half a page of the caller's")
mistake("kernel/pvr_kernel.c", ".gpu = is.gpu + inside,", ".gpu = is.gpu,", "the caller's memory at the start of its page")
mistake("kernel/pvr_kernel.c", "is.size = size != 0 && size <= UINT64_MAX - inside ? pvr_kernel_pages(k, inside + size) : 0;", "is.size = pvr_kernel_pages(k, size);", "the caller's last page left out")
mistake("kernel/pvr_kernel.c", ".flags = heap != PVR_USER_GENERAL ? PVR_USER_READ_ONLY : 0", ".flags = 0", "lists and code the core may write to")
mistake("kernel/pvr_kernel.c", "if (k->memory[middle].gpu + k->memory[middle].size <= gpu) {", "if (k->memory[middle].gpu + k->memory[middle].size < gpu) {", "the piece in front of the one that is meant")
mistake("kernel/pvr_kernel.c", "memmove(&k->memory[at + 1], &k->memory[at], (k->n++ - at) * sizeof(m));", "at = k->n++;", "memory by age and not by address")
mistake("kernel/pvr_kernel.c", "\tif (m.cpu == NULL || !pvr_kernel_add(k, m, name)) {\n\t\tpvr_kernel_give_back(k, &m);\n", "\tif (m.cpu == NULL || !pvr_kernel_add(k, m, name)) {\n", "memory that could not be mapped is kept")
mistake("kernel/pvr_kernel.c", "\t\tk->service.ops->unmap(k->service.ctx, m->handle, m->cpu);\n", "", "freed while it is mapped")
mistake("kernel/pvr_kernel.c", "\t\tif (m->cpu == NULL) {\n", "\t\tif (true) {\n", "syncs of memory without a cache")
mistake("kernel/pvr_kernel.c", "*from > m->gpu ? *from : m->gpu,", "m->gpu,", "syncs from the start of the memory on")
mistake("kernel/pvr_kernel.c", "m->gpu + m->size < to ? m->gpu + m->size : to;", "m->gpu + m->size;", "syncs to the end of the memory")
mistake("kernel/pvr_kernel.c", "!found && *from < to &&", "!found &&", "a sync that never ends")
mistake("kernel/pvr_kernel.c", "if (memcmp(info.core, core, sizeof(core)) != 0) {", "if (memcmp(info.core, core, 8) != 0) {", "shaders for another core")
mistake("kernel/pvr_kernel.c", "info.version != PVR_USER_VERSION ||", "", "another version of the interface")
mistake("kernel/pvr_kernel.c", "(info.page & (info.page - 1)) != 0", "false", "pages of no power of two")
mistake("kernel/pvr_kernel.c", "\tif (!pvr_kernel_known(k)) {\n\t\tpvr_kernel_close(k);\n", "\tif (!pvr_kernel_known(k)) {\n", "a refused connection left open")
mistake("kernel/pvr_kernel.c", "\twhile (k->n != 0) {\n\t\tpvr_kernel_give_back(k, &k->memory[--k->n]);\n\t}\n", "", "memory that stays when the GPU is closed")
mistake("gpu/pvr_open.c", " || strcmp(loader, \"starbite\") == 0", "", "the phone's GPU not known by the frontend's name")
mistake("kernel/pvr_kernel.c", "->status->over[queue]", "->status->over[0]", "one queue taken for the other")
mistake("kernel/pvr_kernel.c", "\t*state = wait.state;\n", "", "a wait that says nothing")
# surfaces others see
mistake("kernel/pvr_kernel_surfaces.c", "only_written && !range[i].written", "false", "a surface that is only read held back")
mistake("kernel/pvr_kernel_surfaces.c", "(next == 0 || surface < next)", "true", "surfaces left out")
mistake("kernel/pvr_kernel_surfaces.c", "&k->status->drawing, __ATOMIC_ACQUIRE) == 0", "&k->status->drawing, __ATOMIC_ACQUIRE) == 99", "questions when nobody else draws")
mistake("kernel/pvr_kernel_surfaces.c", "drawn.ns = late ? 0 : PVR_SURFACE_PATIENCE;", "drawn.ns = 0;", "a surface used while it is drawn")
mistake("kernel/pvr_kernel_surfaces.c", "late ? 0 : drawn.surface, __ATOMIC_RELAXED", "drawn.surface, __ATOMIC_RELAXED", "a surface that was late once is never waited for")
mistake("kernel/pvr_kernel_surfaces.c", "__atomic_load_n(&k->late, __ATOMIC_RELAXED);", "0;", "every job waits for one that hangs")
mistake("gpu/pvr_submit.c", "if (taken && gpu->ops->surfaces_behind", "if (gpu->ops->surfaces_behind", "a surface held back for a job that never was")
mistake("kernel/pvr_kernel.c", "\tk->surfaces -= gone.surface != 0;\n", "\tk->surfaces = 0;\n", "surfaces forgotten when one goes")
# argument buffers, whose half is in native-metal: any driver's
def shared(name, was, bad, what):
    mistake(name, was, bad, what, "native-metal/src/")
shared("encode/argument_buffers.c", "(const char *)set->cpu + m->offset", "(const char *)set->cpu", "every member of a set is its first")
shared("encode/argument_buffers.c", "mo_buffer_bound(b, at)", "mo_buffer_bound(b, 0)", "an address inside a buffer that is its start")
shared("encode/argument_buffers.c", "to->textures[m->index] = t ? t->image :", "to->textures[m->index] = t && m->index == 0 ? t->image :", "only the first texture of a set")
shared("encode/argument_buffers.c", "to->samplers[index] = s ? ((NmbSampler *)s)->s : filler;", "to->samplers[index] = NULL;", "samplers of a set that nobody binds")
shared("encode/draw.c", "if (!mo_argbuf_bind(e, s, mm_pipeline_argbuf(rp->p, s),", "if (s == 0 && !mo_argbuf_bind(e, s, mm_pipeline_argbuf(rp->p, s),", "a fragment function's sets left alone")
shared("mesa/argbuf.c", ".offset = r->argbuf_offset,", ".offset = 8 * r->argbuf_id,", "members eight bytes apart, whatever they are")
shared("memory/named.c", "n->all[at].from <= name", "n->all[at].from < name", "the name at the start of something is not found")
shared("memory/named.c", "if (name - one->from < one->bytes && ", "if (", "what is behind the end of a buffer is the buffer's")
shared("memory/named.c", "nm_ref_live(one->refs)", "(nm_ref(one->refs), true)", "what is found while another thread ends it")
shared("queue/holds.c", "h->all[h->count++] = (struct mo_hold){object, let_go};", "let_go(object);", "what a set names gone before the job that reads it")
shared("queue/holds.c", "h->all[i].let_go(h->all[i].object);", "(void)h->all[i];", "what a set names kept for ever")
shared("queue/threads.c", "mo_holds_end(&cb->holds);", "", "what a set names kept as long as the command buffer")
shared("queue/holds.c", "         let_go(object);\n         return true;\n", "         return true;\n", "what is found twice kept for ever")
shared("texture/texture.c", "      nm_ref(&on->refs);\n", "      (void)on;\n", "a texture in a set whose buffer is gone")
shared("memory/named.c", "         memmove(&n->all[at], &n->all[at + 1], (n->count - at - 1) * sizeof(n->all[0]));\n         n->count--;\n", "", "the name of what is gone")
# grids whose last threadgroups are smaller
shared("encode/pieces.c", "p.at.first_thread[i] = end ? (uint32_t)(whole * size[i]) : 0;", "p.at.first_thread[i] = end ? (uint32_t)whole : 0;", "threads of a smaller group told of another place")
shared("encode/pieces.c", "(uint32_t)(whole + (rest != 0))", "(uint32_t)whole", "smaller groups that are not counted")
shared("encode/pieces.c", "over < 8", "over < 7", "the group at the corner left out")
shared("encode/pieces.c", ".at.follows = n != 0", ".at.follows = true", "a grid that does not wait for the one before")
shared("encode/compute.c", "d->piece = &piece[i].at;", "", "parts of a grid that each take themselves for all of it")
mistake("pass/pvr_pass_compute.c", "if (d->piece != NULL && d->piece->follows) {", "if (false) {", "parts of a grid that wait for each other")
mistake("pass/pvr_pass_compute.c", "part->first_group, piece->first_group,", "part->first_group, piece->all_groups,", "a part's groups counted from the wrong one")
mistake("nir/pvr_nir_lower.c", "first = nir_load_base_workgroup_id(b, 32);", "first = nir_imm_ivec3(b, 0, 0, 0);", "groups counted from 0 in each part", "pvr-metal/compiler/")
mistake("nir/pvr_nir_lower.c", "first = nir_load_base_global_invocation_id(b, 32);", "first = nir_imm_ivec3(b, 0, 0, 0);", "threads counted from 0 in each part", "pvr-metal/compiler/")
mistake("nir/pvr_nir_lower.c", "in->intrinsic != nir_intrinsic_load_global_size", "true", "a grid's size the analysis has never heard of", "pvr-metal/compiler/")
mistake("nir/pvr_nir_intrinsic.c", "&in->def, PVR_SHARED_GRID, 0", "&in->def, PVR_SHARED_GROUPS, 0", "groups taken for the grid's threads", "pvr-metal/compiler/")
mistake("compile/pvr_compile.c", "buffers > MM_MAX_BUFFERS || textures > MM_MAX_TEXTURES || samplers > MM_MAX_SAMPLERS", "false", "a texture behind the last there can be")
# several samples a pixel, and pictures put aside: from the shader to the end of a tile
def under_it(name, was, bad, what):
    mistake(name, was, bad, what, "pvr-metal/")
under_it("compiler/graphics/pvr_fragment_colors.c", "program->each_sample |= state->samples_log2 != 0 &&", "program->each_sample |= false &&", "samples blended with the colour of one of them")
under_it("compiler/graphics/pvr_select_fragment.c", "nir_intrinsic_load_barycentric_centroid ? PVR_PLACE_CENTROID :", "nir_intrinsic_load_barycentric_centroid ? PVR_PLACE_MIDDLE :", "an input outside of its triangle")
under_it("compiler/graphics/pvr_start.c", "nir_load_sample_id(b)) :", "nir_imm_int(b, 0)) :", "all samples loaded from the first")
under_it("stream/pvr_pipeline.c", "many && (fragment->fragment.reads_pixel ||", "many && (false ||", "a shader that reads one of a pixel's samples")
under_it("stream/pvr_picture.c", "\t\tif (all || t->stores) {", "\t\tif (t->stores) {", "a picture put aside without what is not stored in the end")
under_it("stream/pvr_picture.c", "\t\t\tone.averages = true;\n", "", "samples where their average belongs")
under_it("stream/pvr_draw.c", "primitive == PVR_LINE_STRIP ? PVR_SHAPE_LINE", "primitive == PVR_LINE_STRIP ? PVR_SHAPE_TRIANGLE", "lines drawn as triangles")
under_it("tests/core/pvr_core_line.c", "place, part) && part[1] < 1", "place, part)", "a line with the pixel it ends in")
under_it("tests/core/pvr_core_line.c", "(1 - t->edge[1].at * w[1]) / w[0]", "1 / w[0]", "colours that do not go along a line")
under_it("stream/pvr_draw.c", "(1u << (1u << list->samples_log2)) - 1", "1", "only the first sample is drawn to")
under_it("state/pvr_pixel.c", "{ 2, 1, 0, 3 }, 0, 1, false, 0x04,", "{ 2, 1, 0, 3 }, 0, 1, false, 0x35,", "BGR5A1 read as A1BGR5")
under_it("state/pvr_pixel.c", "{ 3, 2, 1, 0 }, 0, 0, false, 0x02,", "{ 0, 1, 2, 3 }, 0, 0, false, 0x02,", "ABGR4 from the wrong end")
under_it("stream/pvr_pixel_store.c", "[PVR_PIXEL_A1B5G5R5_UNORM] = { PVR_PACK_1_5_5_5", "[PVR_PIXEL_A1B5G5R5_UNORM] = { PVR_PACK_5_5_5_1", "A1BGR5 stored as BGR5A1")
under_it("stream/pvr_pixel_store.c", "!pvr_pixel_packed[pixel].here && ", "", "what no shader stores is not drawn to")
mistake("pass/pvr_pass_targets.c", "\tstate.samples_log2 = pass->samples_log2;\n", "", "a start that takes a pixel for one sample")
mistake("pass/pvr_pass_targets.c", "pvr_layout_samples_bytes(image->seen.pixel, pass->width, pass->height, pass->samples_log2);", "pvr_layout_samples_bytes(image->seen.pixel, pass->width, pass->height, 0);", "memory for one of four samples")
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
        return "waits for ever, which is no answer: " + what
    shutil.rmtree(d)
    return None if r else "NOT CAUGHT: " + what
missed = [m for m in pool.map(one, range(len(mistakes))) if m]
if missed:
    sys.exit("\n".join("pvr-driver-test: " + m for m in missed))
print("pvr-driver-test: %d mistakes, all caught" % len(mistakes))
PY
