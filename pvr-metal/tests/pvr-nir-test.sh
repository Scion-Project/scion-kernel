#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The shader compiler for the Pixel 10's GPU (pvr-metal/compiler/nir, graphics, ir, back): shaders in NIR and some of Apple's kind
# (AIR) compiled, run on the simulated core and their results looked at, under the address and undefined-behaviour
# sanitizers; then with one mistake at a time, each of which has to be caught.
# It needs the host build of Mesa that mali-metal's checks make (mali-metal/tools/mesa-host.sh) and LLVM's assembler.
# Without them it is skipped, saying so; PVR_METAL_REQUIRE_MESA=1 makes that a failure.
# usage: pvr-metal/tests/pvr-nir-test.sh           (MESA_OUT: where the Mesa build is, default mali-metal/out/mesa;
#                                                   PVR_ONCE=1: without the mistakes; PVR_ONLY=TEXT: only those
#                                                   in files with TEXT in their name; JOBS: how many at once)
set -e
cd "$(dirname "$0")/.."
OUT=${MESA_OUT:-$(cd .. && pwd)/mali-metal/out/mesa}
skip() {
	echo "pvr-nir-test: SKIPPED: $1"
	[ -z "$PVR_METAL_REQUIRE_MESA" ] || exit 1
	exit 0
}
[ ! -x "$OUT/venv/bin/meson" ] || PATH=$OUT/venv/bin:$PATH
# always through mesa-host.sh where it can run: it builds what changed in tools/mesa/air since, and nothing otherwise. A build
# taken as it was found kept the CI's Macs on an old reader: mali-metal's own test, which builds it again, is run on Linux only
if command -v meson >/dev/null && command -v ninja >/dev/null; then
	rc=0
	../mali-metal/tools/mesa-host.sh "$OUT" || rc=$?
	[ "$rc" -ne 2 ] || skip "the Mesa 26.2.6 tarball is not available"
	[ "$rc" -eq 0 ] || exit "$rc"
elif [ ! -f "$OUT/mali-metal.libs" ]; then
	skip "no build of Mesa and no meson to make one: tools/mali-metal-test.sh gets both"
fi
for t in ${LLVM_AS:-llvm-as llvm-as-19 llvm-as-18 llvm-as-17 llvm-as-16 llvm-as-15}; do
	command -v "$t" >/dev/null && LLVM_AS=$t && break
	LLVM_AS=
done
[ -n "$LLVM_AS" ] || skip "no llvm-as"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for k in ../mali-metal/shaders/mm_tg_cs ../mali-metal/shaders/mm_scratch_cs ../mali-metal/shaders/mm_ballot_cs \
	../mali-metal/shaders/mm_sample_cs ../mali-metal/shaders/mm_sample1d_cs ../mali-metal/shaders/mm_texw_cs ../mali-metal/shaders/mm_texsz_cs \
	tests/pvr_simd_cs; do
	"$LLVM_AS" $k.ll -o "$tmp/$(basename $k).bc"
done
python3 tests/air/make.py "$tmp"
python3 tests/air/sets.py "$tmp"
python3 tests/air/locals.py "$tmp"
python3 tests/air/calls.py "$tmp"
python3 tests/air/sides.py "$tmp"
for k in more slots levels depths tallies samplers bicubic returned sets unnamed_sets arrays locals branches calls sides; do
	"$LLVM_AS" "$tmp/pvr_${k}_cs.ll" -o "$tmp/pvr_${k}_cs.bc"
done
"$LLVM_AS" "$tmp/pvr_module_mm_tint_fs.ll" -o "$tmp/pvr_module_mm_tint_fs.bc"
for k in tri_vs tint_vs ptint_vs hole_vs ahole_vs psiz_vs clip_vs vid_vs devbuf_vs vtex_vs \
	tri_fs tint_fs ptint_fs ctex_fs tex3d_fs txs_fs sm_fs np_fs mrt_fs fetch_fs devbuf_fs; do
	"$LLVM_AS" ../mali-metal/shaders/mm_$k.ll -o "$tmp/mm_$k.bc"
done
python3 - "$tmp" "$OUT" <<'PY'
import concurrent.futures, glob, os, platform, shlex, shutil, subprocess, sys
tmp, out = sys.argv[1:]
flags = shlex.split(open(out + "/mali-metal.cflags").read())
libs = shlex.split(open(out + "/mali-metal.libs").read())
flags = ["-std=gnu11", "-Wall"] + flags + ["-I" + out + "/build/src/compiler/nir", "-Istate", "-Istream", "-I../drivers/gpu/pvr/program", "-Itests"]
parts = ["isa", "sim", "ir", "back", "nir", "graphics"]
sanitizers = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
sources = sorted(sum((glob.glob("compiler/%s/*.c" % p) for p in parts), []) + glob.glob("state/*.c") + ["stream/pvr_pixel_store.c"] + glob.glob("tests/pvr_nir_*.c"))
pool = concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JOBS", os.cpu_count())))

def compile_one(source, to, extra, root="compiler"):
    subprocess.run(["cc"] + extra + ["-I%s/%s" % (root, p) for p in parts] + flags + ["-c", source, "-o", to], check=True)
    return to
def build(to, extra):
    os.mkdir(to)
    return list(pool.map(lambda s: compile_one(s, "%s/%s.o" % (to, os.path.basename(s)), extra), sources))
def link(objects, to, extra):
    subprocess.run(["cc"] + extra + objects + libs + ["-lm", "-o", to], check=True)
def run(test, programs, **more):
    # a large mmap randomisation can stop the sanitizers before main
    calm = ["setarch", platform.machine(), "-R"] if shutil.which("setarch") else []
    # a mistake that never ends is stopped by the processor time it takes: by the clock, a busy computer would seem to catch them all
    calm = ["sh", "-c", 'ulimit -t "$0" && exec "$@"', "600" if programs == 400 else "120"] + calm
    return subprocess.run(calm + [test, str(programs)] + sorted(glob.glob(tmp + "/*.bc")), **more).returncode

checked = ["-O1", "-g", "-Werror"] + sanitizers
link(build(tmp + "/checked", checked), tmp + "/test", checked)
if run(tmp + "/test", 400):
    sys.exit("pvr-nir-test: failed")
if os.environ.get("PVR_ONCE"):
    sys.exit(0)

AIR = "../../tools/mesa/air/"     # the front end is a library of Mesa's: what is linked in front of it is taken instead
# file, text as it is, text with the mistake, what it is
mistakes = [
    ("nir/pvr_nir_alu.c", "a.neg ^= b.neg;", "", "the sign of the second factor"),
    ("nir/pvr_nir_alu.c", "\t\tfirst = 1;", "\t\tfirst = 0;", "the upper half of 64 bits"),
    ("nir/pvr_nir_alu.c", "if (pvr_nir_can_change(alu->src[i].src.ssa)) {", "if (0) {", "a register's value read after it changed"),
    ("nir/pvr_nir_alu.c", "in.field[PVR_S1_FMT] = s1.format;", "", "a second factor that is a half taken for a float"),
    ("nir/pvr_nir_alu.c", "half != NULL ? PVR_FORMAT_HALF : PVR_FORMAT_FLOAT", "PVR_FORMAT_FLOAT", "a float where a half belongs"),
    ("nir/pvr_nir_half.c", "alu->fp_math_ctrl |= nir_fp_exact;", "", "halves that keep the bits of a float"),
    ("nir/pvr_nir_half.c", "|| !list_is_singular(&alu->def.uses)", "", "a float others read, too, made a half only"),
    ("nir/pvr_nir_half.c", " && !pvr_nir_can_change(alu->src[0].src.ssa) ? alu", " ? alu", "a half read where it is another one already"),
    ("nir/pvr_nir_compare.c", "|| pvr_nir_can_change(alu->src[0].src.ssa)", "", "a comparison made again with what is there now"),
    ("nir/pvr_nir_compare.c", "PVR_ZERO, no, yes)", "PVR_ZERO, yes, no)", "a choice the wrong way round"),
    ("nir/pvr_nir_compare.c", "least ? PVR_COMPARE_LT : PVR_COMPARE_GT", "PVR_COMPARE_LT", "the most of two is the least"),
    ("nir/pvr_nir_integer.c", "with_sign ? PVR_TYPE_S8 : PVR_TYPE_U8", "PVR_TYPE_U8", "a byte without its sign"),
    ("nir/pvr_nir_integer.c", "in.field[PVR_S0_PART] = part;", "", "always the lowest part of a word"),
    ("nir/pvr_nir_integer.c", "if (bits != 32) {", "if (0) {", "a float made of what is above a byte"),
    ("nir/pvr_nir_lower_convert.c", "\tif (half_in) {", "\tif (false) {", "a half taken for a float where it becomes a whole number"),
    ("nir/pvr_nir_lower.c", "\tNIR_PASS(_, nir, pvr_nir_lower_convert);", "", "a whole number from or into a half"),
    ("nir/pvr_nir_memory.c", "\t\tpvr_nir_move(c, both, pvr_nir_src(c, in->src[data + 1]));\n\t\tpvr_nir_move(c, pvr_ir_word(both, 1), from);",
     "\t\tpvr_nir_move(c, both, from);\n\t\tpvr_nir_move(c, pvr_ir_word(both, 1), pvr_nir_src(c, in->src[data + 1]));", "the two values of an exchange"),
    ("nir/pvr_nir_memory.c", "in.field[PVR_BYTES] = def->bit_size / 8;", "", "a load wider than what is loaded"),
    ("nir/pvr_nir_memory.c", "store.field[PVR_BYTES] = data->bit_size / 8;", "", "a store over its neighbours"),
    ("nir/pvr_nir_memory.c", "PVR_GROUP_OWN + (uint32_t)nir_intrinsic_base(in)", "(uint32_t)nir_intrinsic_base(in)", "threadgroup memory on top of the group's number"),
    ("nir/pvr_nir_memory.c", "in.field[PVR_S0_PART] = 2;", "in.field[PVR_S0_PART] = 3;", "another cluster's memory"),
    ("nir/pvr_nir_intrinsic.c", "in.field[PVR_S0_PART] = i - 1;", "in.field[PVR_S0_PART] = 0;", "z is y"),
    ("nir/pvr_nir_intrinsic.c", "pvr_ir_put(&c->ir, pvr_make_flow(PVR_FLOW_GROUP));", "", "a barrier nobody waits at"),
    ("nir/pvr_nir_flow.c", "pvr_make_levels_if(PVR_MASK_IN, 1, set)", "pvr_make_levels_if(PVR_MASK_IN, 1, !set)", "the other side"),
    ("nir/pvr_nir_flow.c", "c->depth + 2u);", "2u);", "out of a loop from inside an if"),
    ("nir/pvr_nir_flow.c", "\tc->depth = 0;\n", "", "ifs counted that are around the loop"),
    ("nir/pvr_nir_flow.c", "\t\tpvr_nir_levels(c, pvr_make_levels(PVR_MASK_ELSE, 1), behind);\n", "", "both sides for the same instances"),
    ("nir/pvr_nir_flow.c", "leave.field[PVR_ASKS_NOT] = !set;", "leave.field[PVR_ASKS_NOT] = set;", "those leave that should stay"),
    ("nir/pvr_nir_intrinsic.c", "pvr_ir_put(&c->ir, pvr_make_fence());", "", "a barrier that is none for memory"),
    ("nir/pvr_nir_intrinsic.c", "\t\t\tpvr_nir_fence(c);\n\t\t\tpvr_ir_put", "\t\t\tpvr_ir_put", "a group that meets while its stores are on their way"),
    ("nir/pvr_nir_lower.c", "\tNIR_PASS(_, nir, nir_lower_returns);\n", "", "a shader that ends early"),
    ("nir/pvr_nir_flow.c", "c->loop_end = was_end;", "", "out of the inner loop again and not the outer one"),
    ("nir/pvr_nir_lower.c", "\tNIR_PASS(_, nir, nir_lower_continue_constructs);\n", "", "what a loop does before it goes round"),
    ("ir/pvr_ir.c", "ir->shared[i].kind == kind && ", "", "a number for an address"),
    ("back/pvr_dead.c", "condition = (condition && !(makes && in->field[PVR_WHEN] == PVR_ALWAYS)) || pvr_reads_condition(in);", "condition = false;", "a comparison somebody reads goes"),
    ("back/pvr_dead.c", "|| in->kind == PVR_PIXEL ||\n\t    (in->kind == PVR_MEMORY && in->field[PVR_OP] != PVR_MEMORY_LOAD)", "|| in->kind == PVR_PIXEL", "stores make nothing"),
    ("back/pvr_dead.c", "|| in->kind == PVR_RESULT || in->kind == PVR_PIXEL", "|| in->kind == PVR_RESULT", "colours make nothing"),
    ("back/pvr_stretch.c", "pvr_stretch_reach(&r->stretch[v], at, at + 1u);", "", "a value that is not kept to the end of a loop"),
    ("back/pvr_stretch.c", "s->most = room != 0 && room < s->most ? room : s->most;", "", "a register an operand cannot name"),
    ("back/pvr_registers.c", "|| r->temp[index] > s->from", "", "a copy's register although it is taken"),
    ("back/pvr_registers.c", "r->ir->temps = s->index + words >", "r->ir->temps = s->index >", "fewer registers than are used"),
    ("back/pvr_waits.c", "pvr_waits_need(w, i + 1u, pvr_waits_unit_of(&w->block->list[i]));", "", "a block that starts before the one in front is through"),
    ("back/pvr_waits.c", "pvr_waits_readers(w, reg, unit);", "", "a register written before a store has read it"),
    ("back/pvr_waits.c", "if (pvr_waits_alone(&list[at])) {", "if (0) {", "a texture's wait taken for everybody's"),
    ("back/pvr_waits.c", "in->field[PVR_WAIT_FINE] |= 1u << (in->field[PVR_ISSUE] - PVR_ISSUE_FINE0);", "", "a fragment's result with its wait behind it"),
    ("back/pvr_waits.c", "w->through[unit] = tells;", "w->through[unit] = at + 1u;", "a wait that is taken for more than it is"),
    ("back/pvr_waits.c", "in->field[PVR_WAIT_SYNC] == 1 ? PVR_ISSUE_SYNC1", "in->field[PVR_WAIT_SYNC] == 1 ? PVR_ISSUE_SYNC0", "a counter told and waited for at once"),
    ("ir/pvr_scratch.c", "PVR_SCRATCH_APART, near));", "PVR_SCRATCH_APART, 0));", "another value's place in scratch"),
    ("ir/pvr_scratch.c", "PVR_SPECIAL_SCRATCH_SLOT)", "PVR_SPECIAL_INSTANCE)", "another task's scratch"),
    ("nir/pvr_nir_scratch.c", "PVR_SCRATCH_APART / 4u", "1", "another instance's scratch"),
    ("nir/pvr_nir_scratch.c", "nir_iand_imm(b, offset->ssa, 3) :", "nir_imm_int(b, 0) :", "the first byte of a word for all four"),
    ("nir/pvr_nir_lower.c", "wrong = pvr_nir_lower_meetings(nir);", "wrong = NULL;", "tasks that do not come to a meeting"),
    ("nir/pvr_nir_meet.c", "	nir_cf_reinsert(&other, nir_before_cf_list(then ? &second->else_list : &second->then_list));\n", "", "the other side of an if with a meeting"),
    ("nir/pvr_nir_meet.c", "nir_before_cf_list(then ? &second->then_list : &second->else_list)", "nir_before_cf_list(&second->then_list)", "a meeting behind else"),
    ("nir/pvr_nir_meet.c", "nir_src_is_divergent(&nir_cf_node_as_if(n)->condition)", "false", "a loop with a meeting that not all go into"),
    ("nir/pvr_nir_meet.c", "nir_loop_is_divergent(nir_cf_node_as_loop(n))", "false", "a meeting some of them come to more often"),
    ("nir/pvr_nir_numbers.c", "nir_umin(b, whole, pvr_numbers_all(b, whole, u_uintN_max(bits)))", "whole", "a colour over 1 that starts again at 0"),
    ("nir/pvr_nir_numbers.c", "whole = nir_imin(b, whole, pvr_numbers_all(b, whole, (uint32_t)u_intN_max(bits)));", "", "a number too big for its half"),
    ("nir/pvr_nir_numbers.c", "nir_imax(b, whole, pvr_numbers_all(b, whole, (uint32_t)u_intN_min(bits)))", "whole", "a number too small for its half"),
    ("nir/pvr_nir_numbers.c", "nir_bcsel(b, nir_ior(b, whole, pvr_numbers_unsigned(b, y)), nir_fabs(b, x), x)", "x", "no powers of what is below 0"),
    ("nir/pvr_nir_numbers.c", "nir_bcsel(b, nir_ior(b, whole, pvr_numbers_unsigned(b, y)), nir_fabs(b, x), x)", "nir_fabs(b, x)", "a root of what is below 0"),
    ("nir/pvr_nir_numbers.c", "nir_ior(b, whole, pvr_numbers_unsigned(b, y))", "whole", "black behind a gamma curve"),
    ("nir/pvr_nir_numbers.c", "size != 0.5 && size != 0.25 && ", "", "a square root of what is below 0"),
    ("nir/pvr_nir_numbers.c", " && fmod(trunc(size), 2.0) == 0.0", "", "a power of 1.5 of what is below 0"),
    ("nir/pvr_nir_numbers.c", "nir_iand(b, odd, nir_flt_imm(b, x, 0))", "odd", "every odd power below 0"),
    ("nir/pvr_nir_numbers.c", "nir_iand(b, odd, nir_flt_imm(b, x, 0))", "nir_flt_imm(b, x, 0)", "even powers below 0 too"),
    ("nir/pvr_nir_lower.c", "\tNIR_PASS(_, nir, pvr_nir_lower_align);\n", "", "halves taken for words"),
    ("nir/pvr_nir_align.c", "*offset += (uint32_t)nir_scalar_as_uint(s);", ";", "what is constant in an address"),
    ("nir/pvr_nir_align.c", "return MIN2(pvr_nir_zeros(nir_scalar_chase_alu_src(s, 0), deep - 1), pvr", "return MAX2(pvr_nir_zeros(nir_scalar_chase_alu_src(s, 0), deep - 1), pvr", "a sum as even as its evener part"),
    ("nir/pvr_nir_subgroup.c", "nir_store_var(b, mine, nir_vec(b, words, n), nir_component_mask(n));", "nir_store_var(b, mine, nir_imm_zero(b, n, 32), nir_component_mask(n));", "nothing for those that are moved in"),
    ("nir/pvr_nir_subgroup.c", "nir_iadd_imm(b, number, g * PVR_SIMD_WIDTH)", "number", "all groups read the first one"),
    ("nir/pvr_nir_subgroup.c", "nir_ieq_imm(b, s->group, g);", "nir_imm_true(b);", "the first of the task for all its groups"),
    ("nir/pvr_nir_subgroup.c", "nir_ieq_imm(b, s->group, g), one, mine", "nir_ine_imm(b, s->group, g), one, mine", "what another group read"),
    ("nir/pvr_nir_subgroup.c", "	value = nir_ixor(b, value, none);", "", "instances that are somewhere else count as 0"),
    ("nir/pvr_nir_subgroup.c", "nir_uge(b, s->lane, turn)", "nir_ult(b, turn, s->lane)", "a scan without the instance itself"),
    ("nir/pvr_nir_subgroup.c", "turn), cluster)", "turn), 2 * cluster)", "a quad of eight"),
    ("nir/pvr_nir_subgroup.c", "nir_uge_imm(&s->b, next, s->width)", "nir_uge_imm(&s->b, next, s->width - 1u)", "the last of a SIMD-group has no turn"),
    ("nir/pvr_nir_subgroup.c", "nir_iand(&s->b, s->seen, is) : is", "is : is", "fragments nobody sees have a vote"),
    ("nir/pvr_nir_subgroup.c", "value = nir_bcsel(b, s->seen, value, none);", ";", "... and are added up"),
    ("nir/pvr_nir_subgroup.c", "nir_intrinsic_cluster_size(in) == PVR_QUAD)", "false)", "a quad without those that are only there for it"),
    ("nir/pvr_nir_subgroup.c", "nir->info.stage != MESA_SHADER_COMPUTE || ", "", "one instance in a task of vertices"),
    ("graphics/pvr_stage.c", "\tNIR_PASS(_, nir, pvr_nir_lower_simd);\n", "", "SIMD-groups in kernels only"),
    ("nir/pvr_nir_intrinsic.c", "	pvr_ir_put(&c->ir, pvr_make_move(shared, PVR_ZERO));\n", "", "nobody's word is what was there before"),
    ("nir/pvr_nir_intrinsic.c", "? PVR_IF_SET : PVR_IF_CLEAR;", "? PVR_IF_CLEAR : PVR_IF_SET;", "the word of one that was not asked"),
    ("back/pvr_waits.c", "bank == PVR_BANK_CHAIN;", "bank != PVR_BANK_TEMP;", "another instance's word without a wait"),
    ("nir/pvr_nir_lower.c", "bytes = MIN2(bytes, 4);", "", "two words of scratch at once"),
    ("back/pvr_registers.c", "s->bank = PVR_BANK_CHAIN;", "s->bank = PVR_BANK_LOCAL;", "a register all instances share"),
    ("back/pvr_words.c", "pvr_make_flow(PVR_FLOW_WAIT)", "pvr_make_flow(PVR_FLOW_END)", "the end where a branch got shorter"),
    ("back/pvr_waits.c", "pvr_waits_readers(w, reg, PVR_UNITS);", "", "a condition made again while a store looks at it"),
    ("isa/pvr_operands.c", "+ f[PVR_OFFSETS]", "", "the offsets of a texture are nobody's"),
    ("nir/pvr_nir_memory.c", "pvr_nir_move(c, to, PVR_ZERO);", "", "an atomic beside an image gives what was there"),
    ("nir/pvr_nir_memory.c", "in.field[PVR_WHEN] = PVR_IF_CLEAR;", "", "an atomic beside an image"),
    ("nir/pvr_nir_memory.c", "\tc->program->atomics = true;\n", "", "atomics nobody hears of"),
    ("nir/pvr_nir_intrinsic.c", "\t\tpvr_nir_fence(c);\n\t\tpvr_nir_fence(c);\n", "\t\tpvr_nir_fence(c);\n", "one fence between a texel stored and a look at it"),
    ("nir/pvr_nir_lower_texture.c", "nir_ushr(b, nir_channel(b, words, i), level)", "nir_channel(b, words, i)", "every level as large as the first"),
    ("nir/pvr_nir_lower_texture.c", "nir_channel(b, words, 2);", "nir_channel(b, words, 3);", "levels for layers"),
    ("nir/pvr_nir_lower_texture.c", "6 * i", "8 * i", "offsets of eight bits"),
    ("nir/pvr_nir_lower_texture.c", "bias != NULL ? bias :", "", "a bias that is lost"),
    ("nir/pvr_nir_lower_texture.c", "least != NULL ? nir_fmax(b, level, pvr_texture_wide(b, least, nir_type_float)) :", "", "no least level"),
    ("nir/pvr_nir_lower_texture.c", ".lower_txd_clamp = true,", "", "gradients that do not stop at a level"),
    ("nir/pvr_nir_lower_texture.c", "nir_pop_if(b, NULL);\n\treturn nir_if_phi(b, curved, color);", "nir_pop_if(b, NULL);\n\treturn color;", "sRGB stored as it is"),
    ("nir/pvr_nir_lower_texture.c", "nir_bcsel(b, there, level, nir_imm_int(b, 0))", "level", "a texel of a level that is not there"),
    ("nir/pvr_nir_lower_texture.c", "nir_bcsel(b, there, &tex->def, nir_imm_zero(b, tex->def.num_components, tex->def.bit_size))", "&tex->def", "... and what it is"),
    ("nir/pvr_nir_lower.c", "nir_isub_imm(b, 31,", "nir_isub_imm(b, 32,", "one zero more in front"),
    ("nir/pvr_nir_lower_texture.c", "shared ? PVR_TEXTURE_SHARED : 0", "0", "an image read as if nobody wrote it"),
    ("nir/pvr_nir_texture.c", "pvr_nir_row_add(c, row, nir_get_tex_src(tex, nir_tex_src_ddx), i, 1);\n\t\tpvr_nir_row_add(c, row, nir_get_tex_src(tex, nir_tex_src_ddy), i, 1);",
     "pvr_nir_row_add(c, row, nir_get_tex_src(tex, nir_tex_src_ddx), i, 1);\n\t}\n\tfor (unsigned i = 0; i < axes; i++) {\n\t\tpvr_nir_row_add(c, row, nir_get_tex_src(tex, nir_tex_src_ddy), i, 1);", "gradients one after the other"),
    ("nir/pvr_nir_texture.c", "pvr_ir_word(from, 2), pvr_ir_word(from, 3), pvr_ir_word(from, 1), from", "from, pvr_ir_word(from, 1), pvr_ir_word(from, 2), pvr_ir_word(from, 3)", "four texels in the core's order"),
    ("nir/pvr_nir_texture.c", "in.field[PVR_AS_FLOAT] = nir_alu_type_get_base_type(tex->dest_type) == nir_type_float;", "in.field[PVR_AS_FLOAT] = 1;", "whole numbers made floats"),
    ("nir/pvr_nir_texture.c", "PVR_TEXTURE_GATHER ? tex->component : parts - 1u", "PVR_TEXTURE_GATHER ? 0 : parts - 1u", "always the first component gathered"),
    ("nir/pvr_nir_texture.c", "store.field[PVR_WHEN] = PVR_IF_CLEAR;", "", "a texel stored beside the image"),
    ("nir/pvr_nir_texture.c", "PVR_SHARED_TEXTURE, tex->texture_index)", "PVR_SHARED_TEXTURE, 0)", "always the first texture"),
    ("nir/pvr_nir_texture.c", "PVR_SHARED_SAMPLER, tex->sampler_index)", "PVR_SHARED_SAMPLER, 0)", "always the first sampler"),
    ("nir/pvr_nir_texture.c", "(uint32_t)(deep || array) << 2", "(uint32_t)deep << 2", "always the first layer"),
    ("graphics/pvr_vertex_fetch.c", "nir_iadd(b, instance, nir_load_base_instance(b))", "instance", "an instance's attribute without the draw's first one"),
    ("graphics/pvr_vertex_fetch.c", "a->rate <= 1", "true", "an attribute that goes on with every instance"),
    ("graphics/pvr_vertex_fetch.c", "a->stride), a->offset)", "a->stride), 0)", "an attribute's offset"),
    ("graphics/pvr_vertex_lower.c", "<< nir_intrinsic_component(in));", "<< 0);", "always the first parts of an attribute"),
    ("graphics/pvr_vertex_lower.c", "VARYING_SLOT_PSIZ, VARYING_SLOT_VIEWPORT, VARYING_SLOT_LAYER", "VARYING_SLOT_PSIZ, VARYING_SLOT_LAYER, VARYING_SLOT_VIEWPORT", "results in another order than the core's"),
    ("graphics/pvr_vertex_lower.c", "{ PVR_INPUT_FLAT, &program->flat }, { PVR_INPUT_LINEAR, &program->linear }", "{ PVR_INPUT_LINEAR, &program->linear }, { PVR_INPUT_FLAT, &program->flat }", "what is not over w in front of what is flat"),
    ("graphics/pvr_vertex_lower.c", "to->input[i].slot, to->input[i].parts,", "to->input[i].slot, 4,", "a fragment shader given more than it reads"),
    ("graphics/pvr_vertex_lower.c", "slot++) {\n\t\tall->parts[slot] = 0;\n\t}\n\treturn true;", "slot++) {\n\t}\n\treturn true;", "outputs nobody reads behind those that are read"),
    ("graphics/pvr_vertex_lower.c", "- 1u) << 4);", "- 1u) << 3);", "the fifth clip distance taken for the fourth"),
    ("graphics/pvr_fragment_colors.c", "(all.color[i] == NULL || all.target[i].how != PVR_STORES_OVER)", "all.color[i] == NULL", "blending over what the core has thrown away"),
    ("graphics/pvr_fragment_colors.c", "all.targets > 1 || program->reads_pixel;", "all.targets > 1;", "a pixel read that the core has thrown away"),
    ("graphics/pvr_vertex_lower.c", "nir_imm_int(b, 0);\n\n\t\tnir_store_output", "nir_imm_int(b, 0);\n\n\t\tif (all->word[slot][i] != NULL) nir_store_output", "a word nobody stores is left out"),
    ("graphics/pvr_select_vertex.c", "less.field[PVR_S1_NEG] = 1;", "", "an instance's number with the draw's first one"),
    ("graphics/pvr_select_vertex.c", "+ 1u == c->program->vertex.words", "== c->program->vertex.words", "nobody says which result is the last"),
    ("graphics/pvr_fragment_kill.c", "gone = nir_ior(b, nir_load_var(b, all->gone), nir_load_helper_invocation(b, 1));", "gone = nir_load_helper_invocation(b, 1);", "one that is gone goes on storing"),
    ("graphics/pvr_fragment_kill.c", "nir_ior(b, nir_load_var(b, all->gone), in->src[0].ssa)", "in->src[0].ssa", "one that is gone comes back"),
    ("graphics/pvr_fragment_kill.c", "nir_lower_helper_writes, true", "nir_lower_helper_writes, false", "neighbours that load less"),
    ("graphics/pvr_fragment_lower.c", "program->stores && !program->early", "false", "the core is not told how deep a fragment is that stores"),
    ("graphics/pvr_fragment_inputs.c", "INTERP_MODE_NOPERSPECTIVE ? PVR_INPUT_LINEAR", "INTERP_MODE_NOPERSPECTIVE ? PVR_INPUT_SMOOTH", "everything over w"),
    ("nir/pvr_nir_lower_texture.c", "nir_bcsel(b, there, texel, nir_imm_int(b, -1))", "texel", "what is behind a texture buffer"),
    ("nir/pvr_nir_lower_texture.c", "nir_push_if(b, nir_ieq(b, turn, level));", "nir_push_if(b, nir_imm_true(b));", "one level for all instances"),
    ("nir/pvr_nir_lower_texture.c", "nir_push_if(b, there);", "nir_push_if(b, nir_imm_true(b));", "a texel stored to a level there is none of"),
    ("nir/pvr_nir_texture.c", "PVR_TYPE_U32, whole, states, half, PVR_ZERO", "PVR_TYPE_U32, whole, PVR_ZERO, half, PVR_ZERO", "states half as far apart"),
    ("nir/pvr_nir_texture.c", "PVR_TYPE_U32, states, pvr_nir_word(c, level, 0), sides, PVR_ZERO", "PVR_TYPE_U32, states, PVR_ZERO, sides, PVR_ZERO", "every level of a cube stored to the first"),
    ("nir/pvr_nir_texture.c", "return pvr_nir_handle_behind(c, image, sides);", "return image;", "a texel of a cube, not of its sides"),
    ("nir/pvr_nir_lower_texture.c", "tex->backend_flags |= PVR_TEXTURE_SIDES;", "", "... and with nobody told"),
    (AIR + "air_more.c", "nir_imul_imm(&c->b, part[1], 6)", "nir_imul_imm(&c->b, part[1], 4)", "cubes of four sides"),
    (AIR + "air_more.c", "part[0] = nir_iadd(&c->b, nir_imul_imm", "part[1] = nir_iadd(&c->b, nir_imul_imm", "always the first of the cubes"),
    (AIR + "air_intrinsics.c", "read_with_sampler && !t.is_ms && !t.no_offset", "read_with_sampler && !t.is_ms", "a cube's level taken for an offset"),
    (AIR + "air_to_nir.c", "sv == AIR_SV_AMPLIFICATION_COUNT)", "sv != AIR_SV_AMPLIFICATION_ID)", "a second viewport"),
    (AIR + "air_more.c", "nir_ushr(b, nir_ushr_imm(b, lo, 1), rest)", "nir_ushr(b, lo, rest)", "a funnel shift one place short"),
    (AIR + "air_more.c", "nir_u2u32(b, x)), 32 - bits), bits)", "nir_u2u32(b, x)), 0), bits)", "sixteen bits turned round in a word"),
    (AIR + "air_more.c", "op[0] == 'r'", "false", "a mean that is rounded the other way"),
    (AIR + "air_more.c", "nir_flt_imm(b, x, 0.0), nir_fneg(b, r), r)", "nir_imm_false(b), r, r)", "asinh without its sign"),
    (AIR + "air_atomics.c", "aop = nir_atomic_op_fadd", "aop = nir_atomic_op_iadd", "floats added in memory as whole numbers"),
    (AIR + "air_atomics.c", "is_float ? nir_fneg(&c->b, v) : nir_ineg", "is_float ? v : nir_ineg", "a float added instead of taken away"),
    (AIR + "air_atomics.c", "aop = nir_atomic_op_fmin", "aop = nir_atomic_op_fmax", "the greatest float for the least"),
    (AIR + "air_samplers.c", "there = r->inline_sampler && r->sampler_state == word;", "there = false;", "a slot for each of a shader's own samplers"),
    (AIR + "air_samplers.c", "there = r->inline_sampler && r->sampler_state == word;", "there = r->inline_sampler;", "one slot for all of a shader's own samplers"),
    (AIR + "air_to_nir.c", "pl->binding = (unsigned)slot;", "pl->binding = c->global_bindings[0].slot;", "one binding for all of a module's"),
    (AIR + "air_to_nir.c", "nir_store_deref(&c->b, c->ret_fields[i], d[i],", "nir_store_deref(&c->b, c->ret_fields[i], d[i < 3 ? 2 - i : i],", "the columns of a returned matrix the wrong way round"),
    (AIR + "air_to_nir.c", "if (!air_type_holds_pointer(rt->members[i])) {\n            agg", "if (rt->members[i]->kind != AIR_TYPE_ARRAY && !air_type_holds_pointer(rt->members[i])) {\n            agg", "a returned matrix nobody hears of"),
    (AIR + "air_to_nir.c", "const bool constant = in->operands[k]->kind == AIR_VALUE_CONSTANT;", "const bool constant = false;", "a table of the shader's own nobody chose"),
    (AIR + "air_choice.c", "nir_goto_if(&c->b, a, nir_i2b(&c->b, v->def), b);", "nir_goto_if(&c->b, b, nir_i2b(&c->b, v->def), a);", "the function that was not chosen"),
    (AIR + "air_choice.c", "   if (after)\n      nir_goto(&c->b, after);\n", "", "the next function of a table called as well"),
    (AIR + "air_intrinsics.c", "bytes % 2 ? 0 : bytes % 4 ? 1 : 2;", "2;", "a struct of halves copied in words"),
    (AIR + "air_intrinsics.c", "bytes % 2 ? 0 : bytes % 4 ? 1 : 2;", "bytes % 4 ? 1 : 2;", "a byte too many copied"),
    (AIR + "air_more.c", "return nir_load_subgroup_id(b);", "return nir_load_num_subgroups(b);", "how many SIMD-groups there are for which one it is"),
    (AIR + "air_to_nir.c", "p.binding = index + i;", "p.binding = index;", "an array of textures that is one"),
    (AIR + "air_slots.c", "nir_ieq_imm(&c->b, p->ptr.offset, at)", "nir_ieq_imm(&c->b, p->ptr.offset, at + 8)", "the texture before the one chosen"),
    (AIR + "air_choice.c", "p.offset, air_table_index(c, &b->ptr));", "air_table_index(c, &b->ptr), p.offset);", "the texture that is not chosen"),
    (AIR + "air_slots.c", "      c->locals->crossed = true;", "      ;", "a local's number as the last branch wrote it, taken or not"),
    (AIR + "air_locals.c", "locals.in_memory ? nir && locals.again :", "locals.in_memory ? false :", "a texture of a local that is always the first one put there"),
    (AIR + "air_locals.c", "   if (known_run_time(c, at) && p.class != AIR_PTR_NONE)\n      constant = false;\n", "", "a texture's number nobody put in memory"),
    (AIR + "air_locals.c", "l->run_time ? air_load_ptr(c, from, &u32, 4) :", "false ? NULL :", "a pointer of a local that never moves"),
    (AIR + "air_locals.c", "store_pointer(c, air_ptr_add(c, to, further), dst + (at - src), v)", "true", "a struct copied without its pointers"),
    (AIR + "air_locals.c", "*offset = air_struct_member_offset(c->m, t, i);", "*offset = 4 * i;", "the members of a struct closer together than they are"),
    (AIR + "air_argbuf.c", "nir_ieq_imm(&c->b, off, m->offset)", "nir_ine_imm(&c->b, off, m->offset)", "a texture of a set that is not the one chosen"),
    (AIR + "air_argbuf.c", "ptr->binding = ab->metal_index;", "ptr->binding = ab->metal_index + 1;", "the numbers of a set out of another buffer"),
    ("nir/pvr_nir_lower_chosen.c", "nir_push_if(b, mine);", "nir_push_if(b, nir_imm_true(b));", "every instance the texture of the first"),
    ("nir/pvr_nir_lower_chosen.c", "nir_ieq_imm(b, which, i)", "nir_ine_imm(b, which, i)", "the width of another texture"),
    ("nir/pvr_nir_lower_chosen.c", "PVR_SAMPLERS_MOST, pvr_chosen_sampler)", "PVR_SAMPLERS_MOST, pvr_chosen_texture)", "a texture taken for a sampler"),
    ("nir/pvr_nir_lower_texture.c", "nir_tex_src_min_lod) < 0 && !pvr_texture_is_chosen(tex))", "nir_tex_src_min_lod) < 0)", "the level of a chosen texture from whoever has a turn"),
    ("nir/pvr_nir_lower_chosen.c", "nir_iadd_imm(b, more, tex->texture_index)", "more", "a texture's number without its first part"),
    (AIR + "air_bicubic.c", "nir_fmul_imm(b, nir_fsub(b, f3, f2), 0.5)", "nir_fmul_imm(b, nir_fsub(b, f3, f2), 0.75)", "a bicubic filter of another curve"),
    (AIR + "air_bicubic.c", "nir_fdiv(b, w2, middle)", "w2", "two texels in one look, not in their shares"),
    (AIR + "air_bicubic.c", ".lod = nir_imm_float(b, 0)", ".lod = nir_imm_float(b, 1)", "a bicubic look at a smaller level"),
    (AIR + "air_bicubic.c", "nir_channel(b, given, 2)", "nir_imm_float(b, 0)", "a bicubic look at the first layer"),
    (AIR + "air_bicubic.c", "if (offset >= 0)", "if (false)", "a bicubic look without its offset"),
    (AIR + "air_samplers.c", ".sampler = state, .bicubic = bicubic,", ".sampler = state,", "a bicubic sampler taken for a linear one"),
    (AIR + "air_pack.c", "shift += f->width[i];", "shift += 8;", "fields of a pixel in the wrong place"),
    (AIR + "air_pack.c", "x = nir_fround_even(b, nir_fmul_imm(b, x, most));", "x = nir_fmul_imm(b, x, most);", "a pixel cut off and not rounded"),
    (AIR + "air_groups.c", "strstr(op, \"_inclusive_\") != NULL", "false", "a quad's sum without its own lane"),
    (AIR + "air_slots.c", " || (a && b && a->kind == AIR_TYPE_POINTER && b->kind == AIR_TYPE_POINTER && a->addrspace == b->addrspace)", "", "the place of a place not stored"),
    (AIR + "air_intrinsics.c", "if (t.depth && strcmp(t.op, \"get\")) {", "if (t.depth) {", "a level taken for an aspect"),
    (AIR + "air_intrinsics.c", "nir_pad_vector(&c->b, value, 4), lod,", "nir_pad_vector(&c->b, value, 4), nir_imm_int(&c->b, 0),", "every level the first"),
    ("nir/pvr_nir_lower_texture.c", "nir_udiv_imm(b, texel, PVR_TEXTURE_BUFFER_ROW)", "nir_imm_int(b, 0)", "a texture buffer of one row"),
    ("graphics/pvr_fragment_inputs.c", "nir_channel(b, apart, 0), nir_channel(b, slope, 2)", "nir_channel(b, apart, 0), nir_channel(b, slope, 1)", "beside the middle by the wrong slope"),
    ("graphics/pvr_fragment_inputs.c", "return over_w ? nir_fmul(b, is, nir_frcp(b, pvr_fragment_beside(b, 1, rows->at[PVR_INPUT_OVER_W][0], apart))) : is;", "return is;", "beside the middle, and still over w"),
    ("graphics/pvr_fragment_inputs.c", "const nir_scalar from = rounded ?", "const nir_scalar from = false ?", "a slope of what was rounded"),
    ("graphics/pvr_fragment_inputs.c", "of = pvr_fragment_whole(b, of);", "of = pvr_fragment_whole(b, nir_fneg(b, of));", "a half's slope the other way"),
    ("graphics/pvr_fragment_inputs.c", "+ nir_intrinsic_component(in);\n\tnir_def *is;", ";\n\tnir_def *is;", "always the first parts of an input"),
    ("graphics/pvr_select_fragment.c", "PVR_PERSPECTIVE_ONE : PVR_PERSPECTIVE_NONE", "PVR_PERSPECTIVE_NONE : PVR_PERSPECTIVE_NONE", "nothing over w"),
    ("graphics/pvr_select_fragment.c", "? PVR_PLANE_X : PVR_PLANE_AT", "? PVR_PLANE_AT : PVR_PLANE_AT", "a triangle's number where a flat input is"),
    ("graphics/pvr_select_fragment.c", "PVR_SPECIAL_FRONT, true", "PVR_SPECIAL_FRONT, false", "the back for the front"),
    ("graphics/pvr_select_fragment.c", "pvr_select_order(c, PVR_ORDER_RESULT);\n\tset", "set", "a result before it is the fragment's turn"),
    ("graphics/pvr_select_fragment.c", "\tpvr_select_order(c, PVR_ORDER_PIXEL);\n\tfor", "\tfor", "colours before it is the fragment's turn"),
    ("graphics/pvr_select_fragment.c", "in.field[PVR_LAST] = last && i + n == words->num_components;", "in.field[PVR_LAST] = last;", "two colours that are the last"),
    ("graphics/pvr_fragment_inputs.c", "rows->many ? nir_iand_imm(b, nir_load_sample_id(b), PVR_SAMPLE_BITS)", "rows->many ? nir_load_sample_id(b)", "a sample's number with what is above it"),
    ("graphics/pvr_fragment_inputs.c", "case nir_intrinsic_load_sample_id:\n\t\trows->program->each_sample |= rows->many;", "case nir_intrinsic_load_sample_id:", "nobody hears that a shader has to run for each sample"),
    ("graphics/pvr_fragment_inputs.c", "case nir_intrinsic_load_barycentric_sample:\n\t\trows->program->each_sample |= rows->many;", "case nir_intrinsic_load_barycentric_sample:", "an input for each sample, worked out once"),
    ("graphics/pvr_fragment_inputs.c", "each_sample |= rows->many", "each_sample |= true", "a run for each of one sample"),
    ("graphics/pvr_fragment_inputs.c", "rows->many ? where->intrinsic : nir_intrinsic_load_barycentric_pixel", "nir_intrinsic_load_barycentric_pixel", "every input in the middle of the pixel"),
    ("graphics/pvr_select_fragment.c", "nir_intrinsic_load_barycentric_sample ? PVR_PLACE_SAMPLE", "nir_intrinsic_load_barycentric_sample ? PVR_PLACE_CENTROID", "an input not where its sample is"),
    ("graphics/pvr_fragment_lower.c", "state->samples_log2 != 0 && own.covered", "false && own.covered", "the covered samples as if all ran at once"),
    ("graphics/pvr_start.c", "nir_tex_src_ms_index, nir_load_sample_id(b)", "nir_tex_src_ms_index, nir_imm_int(b, 0)", "every sample loaded from the first"),
    ("isa/pvr_operands.c", "+ f[PVR_SAMPLE_NUMBER]", "", "the number of a sample is nobody's"),
    ("nir/pvr_nir_texture.c", "\tin->field[PVR_SAMPLE_NUMBER] = sample != NULL;\n", "", "a sample's number taken for something else"),
    ("nir/pvr_nir_texture.c", "\tin->field[PVR_OF_FRAGMENT] = c->nir->info.stage == MESA_SHADER_FRAGMENT;\n", "", "a fragment's texel asked for as a kernel would"),
    ("graphics/pvr_fragment_colors.c", "return nir_f2f32(b, i % 2u != 0", "return nir_f2f32(b, i % 2u == 0", "red for green"),
    ("graphics/pvr_fragment_colors.c", "color = nir_fsat(b, color);", "", "more than white"),
    ("graphics/pvr_fragment_colors.c", "nir_vec4(b, one, one, one, one)", "nir_vec4(b, one, one, one, nir_imm_float(b, 1.0f))", "a target of alpha alone blended as if it were opaque"),
    ("graphics/pvr_fragment_colors.c", "nir_vec4(b, none, none, none, nir_channel(b, is, 0))", "is", "alpha read as red"),
    ("graphics/pvr_storage_blend.c", "return factor == PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE ? PIPE_BLENDFACTOR_ZERO : util_blend_dst_alpha_to_one(factor);", "return factor;", "the alpha of an image without one"),
    ("graphics/pvr_storage_blend.c", "util_format_is_float(rt->format) &&", "false &&", "an alpha below nothing"),
    ("graphics/pvr_storage_blend.c", "how->color_src = how->color_dst = PVR_BLEND_ONE;", "", "the least of two colours with factors"),
    ("graphics/pvr_storage_blend.c", "\t\thow->alpha_dst = PVR_ALPHA_ONE;\n\t\treturn true;", "\t\treturn true;", "an alpha that is not written becomes 0"),
    ("graphics/pvr_storage_blend.c", "case PIPE_BLEND_SUBTRACT: *op = PVR_BLEND_SUBTRACT;", "case PIPE_BLEND_SUBTRACT: *op = PVR_BLEND_FROM;", "the new colour taken from the old one"),
    ("graphics/pvr_storage.c", "first->size == 10) {\n\t\tpvr_storage_halves(s, 4, false);", "first->size == 10) {\n\t\tpvr_storage_halves(s, 4, true);\n\t\ts->format = PVR_PIXEL_UNORM8;", "ten bits stored as eight"),
    ("nir/pvr_nir_memory.c", "pvr_ir_number(&c->ir, (uint32_t)nir_intrinsic_base(in)), PVR_ZERO));\n\t}\n\treturn place;", "PVR_ZERO, PVR_ZERO));\n\t}\n\treturn place;", "always the first table"),
    ("back/pvr_words.c", "(w->starts[one.field[PVR_OFF]] - w->count)", "(w->starts[one.field[PVR_OFF]] - w->count + 1u)", "every branch a word too far"),
    ("graphics/pvr_start.c", "(int)rt * 16)", "0)", "every target cleared to the first one's colour"),
    ("graphics/pvr_start.c", "tex->texture_index = rt;", "tex->texture_index = 0;", "every target loaded from the first image"),
    ("graphics/pvr_start.c", "== PVR_BEGINS_COLOR ?", "!= PVR_BEGINS_COLOR ?", "loading and clearing mixed up"),
    ("graphics/pvr_start.c", " || state->target[rt].begins == PVR_BEGINS_ANYHOW", "", "a target that may begin anyhow started all the same"),
    ("../stream/pvr_pixel_store.c", "[PVR_PIXEL_RG8_SRGB] = { PVR_PACK_8_8, true, true, true }", "[PVR_PIXEL_RG8_SRGB] = { PVR_PACK_8_8, true, true, false }", "the end of a tile reads bytes where the shader left halves"),
    ("../stream/pvr_pixel_store.c", "store->swizzle[0] = 0;", ";", "a lone alpha looked for where alpha is"),
    ("../stream/pvr_pixel_store.c", "swizzle[i] = (uint8_t)k;", "swizzle[i] = (uint8_t)i;", "red and blue the wrong way round"),
]
plain = ["-O1", "-w"]
objects = build(tmp + "/plain", plain)
def one(n):
    path, was, bad, what = mistakes[n]
    d = "%s/m%d" % (tmp, n)
    text = open("compiler/" + path).read()
    if text.count(was) < 1:
        return "the line of a mistake is not there: " + was
    os.mkdir(d)
    source = d + "/" + os.path.basename(path)
    open(source, "w").write(text.replace(was, bad))
    o = compile_one(source, d + "/changed.o", plain + ["-Icompiler/" + path.split("/")[0], "-Icompiler/" + AIR])
    link([o] + [x for x in objects if not x.endswith("/" + os.path.basename(path) + ".o")], d + "/test", [])
    r = run(d + "/test", 150, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env={**os.environ, "PVR_FIRST": "1"})
    shutil.rmtree(d)
    return None if r else "NOT CAUGHT: " + what
mistakes = [m for m in mistakes if os.environ.get("PVR_ONLY", "") in m[0] + m[3]]
missed = [m for m in pool.map(one, range(len(mistakes))) if m]
if missed:
    sys.exit("\n".join("pvr-nir-test: " + m for m in missed))
print("pvr-nir-test: %d mistakes, all caught" % len(mistakes))
PY
