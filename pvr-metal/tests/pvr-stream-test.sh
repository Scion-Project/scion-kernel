#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What draws, dispatches and passes become on the Pixel 10's GPU (pvr-metal/stream), on this machine, under the address and
# undefined-behaviour sanitizers: read back by a reader of the test's own. Then with one mistake at a time, each of which has
# to be caught.
# usage: pvr-metal/tests/pvr-stream-test.sh
set -e
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 - "$tmp" <<'PY'
import concurrent.futures, glob, os, shutil, subprocess, sys
tmp = sys.argv[1]
flags = ("-std=c11 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all "
    "-Idrivers/gpu/pvr/program -Idrivers/gpu/pvr/mmu -Idrivers/gpu/pvr/user -Ipvr-metal/compiler -Ipvr-metal/compiler/isa "
    "-Ipvr-metal/compiler/sim -Ipvr-metal/state -Ipvr-metal/tests").split()
stream = sorted(glob.glob("pvr-metal/stream/*.c"))
others = sorted(glob.glob("pvr-metal/tests/pvr_stream_*.c") + glob.glob("pvr-metal/state/*.c") +
    glob.glob("pvr-metal/compiler/isa/*.c") + glob.glob("pvr-metal/compiler/sim/*.c"))
pool = concurrent.futures.ThreadPoolExecutor(os.cpu_count())
def compiled(source, to, extra):
    out = os.path.join(to, os.path.basename(source)[:-2] + ".o")
    subprocess.run(["cc", *flags, *extra, "-c", source, "-o", out], check=True)
    return out
def linked(objects, to):
    subprocess.run(["cc", *flags, *objects, "-lm", "-o", to], check=True)
    # what never ends is stopped by the processor time it takes: by the clock, a busy computer would seem to catch every mistake
    return subprocess.run(["sh", "-c", 'ulimit -t 60 && exec "$0"', to], capture_output=True, text=True)

os.mkdir(tmp + "/o")
objects = dict(zip(stream + others, pool.map(lambda s: compiled(s, tmp + "/o", ["-Ipvr-metal/stream", "-Werror"]), stream + others)))
first = linked(objects.values(), tmp + "/test")
if first.returncode != 0:
    sys.exit(first.stdout + first.stderr)
print(first.stdout.strip())

mistakes = []
def mistake(name, was, bad, what):
    path = "pvr-metal/stream/pvr_%s.c" % name
    text = open(path).read()
    if text.count(was) != 1:
        sys.exit("pvr-stream-test: the line of a mistake is not there exactly once: " + was)
    mistakes.append((path, text.replace(was, bad), what))
# rooms
mistake("room", "(n + align - 1) & ~(align - 1)", "n & ~(align - 1)", "one thing written over another")
mistake("room", "bytes + align - 1", "bytes", "what an alignment loses not counted")
mistake("room", "need->bytes[kind] + behind", "need->bytes[kind]", "nothing kept free behind the last shader")
mistake("room", "room->used = at + bytes;", "room->used += bytes;", "what an alignment lost taken again")
# registers
mistake("bindings", "half += rest > 1u << (cut - 1) || (rest == 1u << (cut - 1) && (half & 1) != 0);", "half += rest >= 1u << (cut - 1);", "halves rounded up")
mistake("bindings", "e < 113 ? 126u - e : 13u", "13u", "small halves")
mistake("bindings", "if (e < 102) {", "if (e < 113) {", "small halves lost")
mistake("bindings", "e >= 143", "e > 143", "halves that are too large")
mistake("bindings", "(m != 0 ? 0x200u : 0)", "0", "no number taken for infinity")
mistake("bindings", "s->index < PVR_SAMPLERS_MOST ? b->sampler[s->index] : 0", "b->sampler[s->index]", "a sampler nobody has")
mistake("bindings", "buffer ? b->buffer[s->index] : 0", "b->buffer[s->index]", "a buffer nobody has")
mistake("bindings", "word[0] = grid->group_bytes;", "", "groups not told how much memory they have")
mistake("bindings", "PVR_ROOM_STATES, gpu) >> 4", "PVR_ROOM_STATES, gpu) >> 3", "another state")
# shaders and pipelines
mistake("pipeline", "(program->shared_words + PVR_LOAD_REGISTERS - 1) / PVR_LOAD_REGISTERS", "program->shared_words / PVR_LOAD_REGISTERS + 1", "a load of nothing")
mistake("pipeline", "end - first < PVR_LOAD_REGISTERS ? end - first : PVR_LOAD_REGISTERS", "PVR_LOAD_REGISTERS", "more registers loaded than there are")
mistake("pipeline", "gpu + first * 4, first,", "gpu, first,", "the first registers again and again")
mistake("pipeline", "program->shared_words > PVR_SHAREDS_MOST", "false", "too many shared registers")
mistake("pipeline", "program->scratch_bytes > PVR71_SCRATCH_MOST", "false", "too much scratch")
mistake("pipeline", "out->at - PVR_POSITION_WORDS;", "out->at;", "the position taken for what is behind it")
mistake("pipeline", "out == NULL || out->parts < in->parts", "false", "two shaders that do not fit")
mistake("pipeline", "vertex->vertex.output[k].slot == in->slot", "k == i", "outputs taken in their order")
mistake("pipeline", "last->from + last->count == next->from && ", "", "coefficients joined that are not neighbours in the vertex")
mistake("pipeline", "last->what == next->what && ", "", "coefficients of two kinds made in one step")
mistake("pipeline", "last->count + next->count <= 4", "last->count + next->count <= 5", "a step of more words than there are")
mistake("pipeline", "\t\tlast->count += next->count;\n", "", "a coefficient that no step makes")
mistake("pipeline", "r.decides = fragment->fragment.gives_result;", "r.decides = fragment->fragment.kills || fragment->fragment.gives_samples;", "a shader that says how deep a fragment is, and a record that does not say so")
mistake("pipeline", "v->gives_viewport || v->gives_layer", "v->gives_layer", "a viewport from a shader")
mistake("pipeline", "vertex->temps, vertex->vertex.bases", "vertex->temps, false", "a vertex shader without the draw's first numbers")
mistake("pipeline", "r.shared_registers = fragment->shared_words;", "r.shared_registers = vertex->shared_words;", "the other shader's registers")
mistake("pipeline", "gpu) / PVR_RECORD_BYTES", "gpu)", "a record's place for its number")
# draws
mistake("draw", "PVR_END_PAIRS > PVR_VDM_PIECE_PAIRS", "PVR_END_PAIRS > PVR_VDM_PIECE_PAIRS + 16", "a piece of the list too long")
mistake("draw", "\t\tlist->table[PVR_VDM_ENTRY_WORDS * (list->pieces - 1) + 1] = pvr_list_pairs(list);\n\t}", "\t}", "a piece without its length")
mistake("draw", "(double)v->x + v->width : v->x, x1", "v->x : v->x, x1", "a viewport from right to left")
mistake("draw", "r.x1 > list->width ? (uint16_t)list->width : r.x1", "r.x1", "a scissor wider than the picture")
mistake("draw", "r.x0 >= r.x1 || r.y0 >= r.y1", "r.x0 >= r.x1", "a scissor with no height")
mistake("draw", "f->gives_depth || (f->stores && !f->early)", "f->gives_depth", "what stores to memory left out early")
mistake("draw", "e->keeps_depth || e->stencil)", "e->keeps_depth)", "a stencil changed by a fragment that gave itself up")
mistake("draw", "return keeps ? PVR_SEEN_HOLES : PVR_SEEN_THROUGH;", "return PVR_SEEN_THROUGH;", "depth kept where there is a hole")
mistake("draw", "f->through || f->reads_pixel", "f->through", "what is behind one that reads it left out")
mistake("draw", "pipeline->nothing || scissor.x1 == 0", "pipeline->nothing", "an empty scissor drawn")
mistake("draw", "none ? 0 : (scissor.x1 - 1) / PVR_VDM_TILE", "none ? 0 : scissor.x1 / PVR_VDM_TILE", "a tile too many")
mistake("draw", "next->n != last->n || memcmp", "memcmp", "registers of another number taken for the same")
mistake("draw", " || fragment || shape != list->shape", " || shape != list->shape", "a fragment shader with the last one's registers")
mistake("draw", " || shape != list->shape ||", " ||", "lines drawn as triangles")
mistake("draw", "PVR_CHANGED_PLACE | PVR_CHANGED_BIAS)) != 0) {\n\t\tpvr_draw_place", "PVR_CHANGED_PLACE)) != 0) {\n\t\tpvr_draw_place", "a new bias not said")
mistake("draw", "PVR_CHANGED_PLACE | PVR_CHANGED_BIAS | PVR_CHANGED_STATE", "PVR_CHANGED_PLACE | PVR_CHANGED_BIAS", "a new state not said")
mistake("draw", "if (other || (e->changed & PVR_CHANGED_VERTEX) != 0) {", "if (first || (e->changed & PVR_CHANGED_VERTEX) != 0) {", "a pipeline with the last one's registers")
mistake("draw", "\te->changed = 0;\n", "", "what is said once said for ever")
mistake("draw", "d->indices.wide ? 0xffffffffu : 0xffffu", "0xffffu", "a strip that starts again at the wrong index")
mistake("draw", "d->primitive != PVR_LINE_STRIP && d->primitive", "d->primitive", "lines that never start again")
mistake("draw", "d->arguments == 0 && (d->numbers.count", "(d->numbers.count", "a draw left out whose numbers are in memory")
mistake("draw", "list->pieces == PVR_PIECES_MOST", "false", "more pieces than the table has")
mistake("pipeline", "fragment->fragment.reads_pixel || fragment->fragment.each_sample", "fragment->fragment.reads_pixel", "a shader for each sample that runs once a pixel")
mistake("pipeline", "many && (fragment", "(fragment", "a shader for each sample of one")
mistake("draw", "e->pipeline->samples_log2 != list->samples_log2", "false", "a pipeline for other samples")
mistake("draw", "(e->pipeline->vertex->scratch != 0 && e->vertex.scratch == 0) ||", "", "vertices without their scratch")
mistake("draw", "pvr_draw_most(list->fragment_scratch, pipeline->fragment->scratch)", "pipeline->fragment->scratch", "the last shader's scratch for all")
mistake("draw", "pvr_draw_most(list->vertex_shared, next.n)", "next.n", "the last shader's registers for all")
# passes
mistake("picture", "at[i] = (uint8_t)words;", "at[i] = (uint8_t)i;", "targets over each other")
mistake("picture", "if (all || t->stores) {", "if (t->stores) {", "a target forgotten when the lists are full")
mistake("picture", "!all && t->resolved.address != 0", "t->resolved.address != 0", "samples averaged in the middle of a picture")
mistake("picture", "one.averages = true;", "", "one sample taken for all")
mistake("picture", "store->stride = place->stride;", "", "rows as if in the core's order")
mistake("picture", "pvr_picture_ends(&pass->spill, s, true, rooms);", "pvr_picture_ends(&pass->spill, s, false, rooms);", "nothing stored when the lists are full")
mistake("picture", "pvr_picture_start_put(&pass->again, &s->again,", "pvr_picture_start_put(&pass->again, &s->start,", "a picture cleared again in the middle")
mistake("picture", "(1u << pixel_words) - 1", "1u << pixel_words", "the wrong words of a pixel given")
mistake("picture", "((t->stores && t->starts == PVR_START_CLEAR) || t->resolved.address != 0)", "t->resolved.address != 0", "a cleared tile that never gets to memory")
mistake("picture", "(pass->depth.depth.stores && s->depth.starts == PVR_START_CLEAR)", "false", "... a cleared depth")
mistake("picture", "clear >= 1 ? (uint32_t)most", "clear > 1 ? (uint32_t)most + 1", "a depth over 1")
mistake("picture", "(double)clear * most + 0.5", "(double)clear * most", "a depth rounded down")
mistake("picture", "stores > PVR_STORES_MOST", "stores > PVR_STORES_MOST + 1", "one image too many")
mistake("picture", "(place->stride != 0 ? PVR_ROWS_ALIGN - 1 : 3)", "3", "rows where none can start")
mistake("picture", "store->width = place->width;", "", "the order of a level taken for the picture's")
mistake("picture", "place->width < width", "false", "a picture wider than its image")
mistake("picture", "s->depth_height < s->height", "false", "... higher than its depth")
mistake("picture", "u->depth_width = p->depth.width;", "", "a depth in the picture's order")
mistake("picture", "u->again = pvr_picture_user(&p->again);", "u->again = pvr_picture_user(&p->background);", "the first start of a tile again")
# dispatches
mistake("grid", "own.instances[i] = s->groups[i] * s->size[i];", "own.instances[i] = s->groups[i];", "groups taken for instances")
mistake("grid", "memcpy(own.groups, s->part->groups, sizeof(own.groups));", "", "a part that takes its own groups for all")
mistake("grid", "memcpy(own.instances, s->part->instances, sizeof(own.instances));", "", "a part that takes its own instances for all")
mistake("grid", "s->part != NULL || pvr_kernel_shared", "pvr_kernel_shared", "a part whose size only the core knows")
mistake("grid", "(s->part != NULL || pvr_kernel_shared(shader->program, PVR_SHARED_GRID) != NULL)", "s->part != NULL", "a grid nobody knows the size of")
mistake("bindings", "memcpy(word, grid->first_group, sizeof(grid->first_group));", "memcpy(word, grid->first_instance, sizeof(grid->first_group));", "a group's number for an instance's")
mistake("grid", "words + PVR_CDM_LINK_WORDS > PVR_GRID_PIECE_WORDS", "words > PVR_GRID_PIECE_WORDS + 8", "a list that runs over its piece")
mistake("grid", "pvr_cdm_link(grid->at, gpu);", "", "a list that ends in the middle")
mistake("grid", "arguments != 0 ? arguments : gpu + at * 4", "gpu + at * 4", "groups counted by the program that does not know")
mistake("grid", "pvr_shared_split(&load[n], gpu, at + 3, end)", "pvr_shared_split(&load[n], gpu, at, end)", "a register loaded twice")
mistake("grid", "(s->group_bytes & 15) != 0", "false", "groups' memory that is not aligned")
mistake("grid", "s->group_bytes < shader->program->group_bytes", "false", "groups with too little memory")
mistake("grid", "grid->scratch = kernel->shader->scratch > grid->scratch ? kernel->shader->scratch : grid->scratch;", "grid->scratch = kernel->shader->scratch;", "the last shader's scratch for all")
mistake("grid", "\t\tgrid->running = false;\n", "", "a fence for nothing")
mistake("grid", "\tgrid->running = true;\n", "", "a barrier that does nothing")
mistake("grid", "if (kernel->loads != 0) {", "if (true) {", "registers filled that nobody has")
mistake("grid", ".meets = program->meets };\n\tuint32_t block", ".meets = false };\n\tuint32_t block", "tasks that wait for each other not kept together")
mistake("grid", "pvr_tiny_group(w, pvr_kernel_shared(program, PVR_SHARED_GROUP_MEMORY)->at", "pvr_tiny_group(w, pvr_kernel_shared(program, PVR_SHARED_GROUP_MEMORY)->at + 1", "groups' numbers put elsewhere")
mistake("grid", "kernel->shared_code = pvr_grid_program(rooms, code, pvr_shared_code(code, kernel->loads));", "", "the code for one load fewer")
mistake("grid", "program->atomics ? PVR_USER_GRID_ATOMICS : 0", "0", "atomics the kernel does not hear of")
mistake("grid", "program->meets && several", "program->meets", "a small group said to wait")
mistake("grid", ".temps = program->temps, .arguments", ".arguments", "groups that wait for each other for ever")
mistake("grid", "grid->flags |= pvr_grid_flags(s);", "grid->flags = pvr_grid_flags(s);", "the last shader's flags for all")
mistake("draw", "list->fragment_atomics |= pipeline->fragment->program->atomics;", "list->fragment_atomics = pipeline->fragment->program->atomics;", "the last fragment shader's atomics for all")
mistake("draw", "list->fragment_atomics |= pipeline->fragment->program->atomics;", "list->fragment_atomics |= pipeline->vertex->program->atomics;", "a vertex shader's atomics")
mistake("picture", "(picture->list.fragment_atomics ? PVR_USER_PASS_ATOMICS : 0)", "0", "a pass that does not say so")
# the driver's own shaders
mistake("tiny", "in.field[PVR_S0_PART] = 2;", "in.field[PVR_S0_PART] = 0;", "groups of all clusters in one place")
mistake("tiny", "pvr_make_store(3,", "pvr_make_store(2,", "a group that does not know its z")
mistake("tiny", "\tpvr_tiny_end(&s, 1);\n", "\tpvr_tiny_end(&s, 0);\n", "an end before the store")
mistake("tiny", "pvr_tiny_timed(in, PVR_ISSUE_SYNC0, 2)", "pvr_tiny_timed(in, PVR_ISSUE_SYNC0, 0)", "a place used before it is worked out")
mistake("tiny", "pvr_tiny_branch_to(w, over, s.n,", "pvr_tiny_branch_to(w, over, ask,", "a flush without an end")
# formats
mistake("pixel_store", "if (from[k] == PVR_COMPONENT_0 + i) {", "if (k == i) {", "red for blue")
mistake("pixel_store", "packed->halves && info->from[2]", "info->from[2]", "a pixel twice as large")

def caught(number, path, text):
    mine = "%s/m%d" % (tmp, number)
    os.mkdir(mine)
    source = os.path.join(mine, os.path.basename(path))
    open(source, "w").write(text)
    try:
        ran = linked([o for s, o in objects.items() if s != path] + [compiled(source, mine, ["-Ipvr-metal/stream", "-w"])], mine + "/test")
        return ran.returncode != 0
    finally:
        shutil.rmtree(mine)
missed = 0
for (path, text, what), ok in zip(mistakes, pool.map(lambda i: caught(i, *mistakes[i][:2]), range(len(mistakes)))):
    if not ok:
        missed += 1
        print("pvr-stream-test: NOT CAUGHT: " + what, file=sys.stderr)
if missed:
    sys.exit(1)
print("pvr-stream-test: %d mistakes, all caught" % len(mistakes))
PY
