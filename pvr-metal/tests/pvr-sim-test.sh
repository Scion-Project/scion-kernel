#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The simulated task of the Pixel 10's GPU (pvr-metal/compiler/sim) and the makers of instructions
# (compiler/isa/pvr_make.h, pvr_constants.h) on this machine, under the address and undefined-behaviour sanitizers;
# then with one mistake at a time, each of which has to be caught.
# usage: pvr-metal/tests/pvr-sim-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <directory with isa/ and sim/> <output>
	cc -std=c11 -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$1/isa" -I "$1/sim" -I state -I tests tests/pvr_sim_test*.c "$1"/isa/*.c "$1"/sim/*.c state/*.c -lm -o "$2"
}
build compiler "$tmp/pvr_sim_test"
"$tmp/pvr_sim_test"
python3 - "$tmp" <<'PY'
import concurrent.futures, os, shutil, subprocess, sys
tmp = sys.argv[1]
# file, text as it is, text with the mistake, what it is
mistakes = [
    ("isa/pvr_make.c", "in.field[PVR_S1_TYPE] = how > PVR_COMPARE_GE_ZERO ? type : 0;", "in.field[PVR_S1_TYPE] = 0;", "the other side of a comparison without its type"),
    ("isa/pvr_make.c", "PVR_TYPE_S64 : PVR_TYPE_U64;", "PVR_TYPE_U32 : PVR_TYPE_U32;", "the top of a product that is not wide"),
    ("isa/pvr_make.c", "with_sign ? PVR_SHIFT_RIGHT_SIGNED_FIELD : PVR_SHIFT_RIGHT", "PVR_SHIFT_RIGHT", "a field without its sign"),
    ("isa/pvr_make.c", "in.field[PVR_IF_TRUE] = 1;", "in.field[PVR_IF_TRUE] = 0;", "a choice of the wrong operand"),
    ("isa/pvr_make.c", "in.field[PVR_NO_MASK] = 1;", "in.field[PVR_NO_MASK] = 0;", "a mask where an operand belongs"),
    ("sim/pvr_sim_registers.c", "if (!reg->there) {", "if (0) {", "a register nobody wrote is read"),
    ("sim/pvr_sim_registers.c", "(reg->unit != unit || unit >= PVR_SIM_TEXTURE) && reg->made", "false && reg->made", "two results race for a register"),
    ("sim/pvr_sim_registers.c", "reg->read[unit - PVR_SIM_LATE] > sim->through[unit]", "0", "a register written before a store has read it"),
    ("sim/pvr_sim_registers.c", "(sim->temps != 0 ? sim->temps : PVR_SIM_TEMPS)", "PVR_SIM_TEMPS", "more registers than there are"),
    ("sim/pvr_sim_registers.c", "sim->predicate.made > sim->through[sim->predicate.unit]", "0", "a condition without a wait"),
    ("sim/pvr_sim_registers.c", "!(for_float && sim->predicate_of_float)", "!sim->predicate_of_float", "a float's condition is there for everybody at once"),
    ("sim/pvr_sim_registers.c", "(fine >> (i - 2u) & 1u) != 0", "false", "the waits on the slow counters do nothing"),
    ("sim/pvr_sim.c", "(unit == PVR_SIM_SLOW || unit >= PVR_SIM_TEXTURE) && issue < PVR_ISSUE_FINE0", "0", "a slow instruction may tell any counter"),
    ("sim/pvr_sim.c", "if (alone) {", "if (0) {", "a store's wait is one for everybody"),
    ("sim/pvr_sim.c", "(in->field[PVR_WAIT_FINE] >> (issue - PVR_ISSUE_FINE0) & 1u) == 0", "0", "a fragment's result with its wait behind it"),
    ("isa/pvr_constants.c", "i != PVR_CONSTANT_STOPS && ", "", "a constant that stops the core"),
    ("sim/pvr_sim.c", "sims[0].count >= most", "sims[0].count > most", "one instruction too many"),
    ("sim/pvr_sim.c", "runs = runs == (f[PVR_WHEN] == PVR_IF_SET);", "runs = runs != (f[PVR_WHEN] == PVR_IF_SET);", "conditions the wrong way round"),
    ("sim/pvr_sim_float.c", "f = positive != 0 ? fabsf(f) : f;\n\tf = negated != 0 ? -f : f;", "f = negated != 0 ? -f : f;\n\tf = positive != 0 ? fabsf(f) : f;", "a sign turned before it is taken off"),
    ("sim/pvr_sim_float.c", "raw[f[PVR_CHAIN_OP]]", "raw[0]", "the chain always gets the first operand"),
    ("sim/pvr_sim_float.c", "r = fmaf(s[0], s[1], s[2]);", "r = s[0] * s[1] + s[2] + 1.0f;", "a sum that is off"),
    ("sim/pvr_sim_half.c", "a >= 65520.0f", "a >= 65504.0f", "a half that is too large"),
    ("sim/pvr_sim_integer.c", "s[1] |= high << 32;", "s[1] += high;", "an upper word in the wrong place"),
    ("sim/pvr_sim_integer.c", "s[0] |= high << 32;", "s[0] += high;", "the other upper word in the wrong place"),
    ("sim/pvr_sim_integer.c", "pvr_sim_integer_cut(r, type)", "r", "a narrow result compared as a wide one"),
    ("sim/pvr_sim_integer.c", "f[PVR_DST] + 1u", "f[PVR_DST]", "the upper word on top of the lower one"),
    ("sim/pvr_sim_bits.c", "top = 15;", "top = 31;", "a half without its sign"),
    ("sim/pvr_sim_bits.c", "width -= f[PVR_SHIFT] == PVR_SHIFT_RIGHT_SIGNED_FIELD && f[PVR_NO_MASK] == 0;", "", "a sign one bit too high"),
    ("sim/pvr_sim_bits.c", "pvr_sim_set_predicate(sim, r == 0, false)", "pvr_sim_set_predicate(sim, r != 0, false)", "the condition of the logic the wrong way round"),
    ("sim/pvr_sim_bits.c", "n == 32 ? UINT32_MAX", "n == 32 ? 32", "the place of a bit that is not there"),
    ("sim/pvr_sim_convert.c", "double d = isnan(f) ? 0.0 : (double)f;", "double d = isnan(f) ? 1.0 : (double)f;", "what is no number becomes one"),
    ("sim/pvr_sim_convert.c", "i * bits >= 32", "0", "more packed than fits"),
    ("sim/pvr_sim_memory.c", "now = was == looked_for ? with : was;", "now = with;", "an exchange that does not compare"),
    ("sim/pvr_sim_memory.c", "* stride", "* 8u", "rows without their distance"),
    ("sim/pvr_sim_memory.c", "sim->fence > sim->through[PVR_SIM_MEMORY]", "0", "no fence where the group met"),
    ("sim/pvr_sim_task.c", "sims[i].stored > sims[i].drained", "false", "no fence before the group meets"),
    ("sim/pvr_sim.c", "(in->field[PVR_WAIT_SYNC] >> (issue - PVR_ISSUE_SYNC0) & 1u) != 0", "0", "a counter told and waited for at once"),
    ("sim/pvr_sim.c", "sims[0].levelled > sims[0].through[PVR_SIM_ARITHMETIC]", "0", "levels nobody waited for"),
    ("sim/pvr_sim.c", "sims[i].level == 0 && !pvr_sim_step", "!pvr_sim_step", "an instance that is held up works on"),
    ("sim/pvr_sim_task.c", "(uint32_t)!own << r", "0", "another instance's result without a wait"),
    ("sim/pvr_sim_task.c", "f[PVR_FIRST] == 0 && sim->levelled == 0", "0", "levels nobody set"),
    ("sim/pvr_sim_task.c", "any && one != *out", "0", "a branch some take and others do not"),
    ("sim/pvr_sim_task.c", "pvr_sim_going(sims, n) != n", "0", "the end with instances that are held up"),
    ("sim/pvr_sim_task.c", "!pvr_sim_quiet(&sims[i])", "0", "instances that come back too early"),
    ("sim/pvr_sim_task.c", "written && one->value != now.value && !move", "0", "several values for a register that is shared"),
    ("sim/pvr_sim_task.c", "now = written ? now : *one;", "now = *one;", "the last instance's value and not the first one's"),
    ("sim/pvr_sim_task.c", "over ? f[PVR_LEVELS] : 0", "0", "nobody comes out of a loop"),
    ("sim/pvr_sim_task.c", "*may = *may != (f[PVR_ASKS_NOT] != 0);", "", "a question the wrong way round"),
    ("sim/pvr_sim_registers.c", "unit != but && reg->read", "false && reg->read", "a coordinate written before a texture has read it"),
    ("sim/pvr_sim_image.c", "level += image->first_level;", "", "levels counted from the first in memory"),
    ("sim/pvr_sim_image.c", "layer * image->layout.layer", "0", "every layer the first"),
    ("sim/pvr_sim_texture.c", "- (linear ? 0.5f : 0.0f)", "", "a texel's middle at its corner"),
    ("sim/pvr_sim_texture.c", "+ l->offset[axis]", "", "no offsets"),
    ("sim/pvr_sim_texture.c", "? 42 : 40", "? 40 : 42", "the filter for near and the one for far exchanged"),
    ("sim/pvr_sim_texture.c", "- 4095.0f) / 256.0f", "- 4095.0f) / 512.0f", "half of the bias"),
    ("sim/pvr_sim_texture.c", "2u * axis + (at[axis] < 0.0f)", "2u * axis", "a cube with three sides"),
    ("sim/pvr_sim_texture.c", "pvr_sim_cube_place(side, next, there);", "pvr_sim_cube_place(pvr_sim_cube_side(next), next, there);", "slopes from one side of a cube to the next"),
    ("sim/pvr_sim_texture.c", "l->layer = layer - layer % PVR_SIM_SIDES + side;", "", "a filter that stays on its side of a cube"),
    ("sim/pvr_sim_texture.c", "if (beyond[0] && beyond[1]) {", "if (false) {", "a cube's corner with a side of its own"),
    ("sim/pvr_sim_texture.c", "log2f(most) / 2.0f", "log2f(most)", "the level of slopes doubled"),
    ("sim/pvr_sim_texture.c", "outside = l->layer >= l->image.layers", "outside = false", "a layer that is not there"),
    ("sim/pvr_sim_texture.c", "l->compared < texel", "l->compared > texel", "a comparison the wrong way round"),
    ("sim/pvr_sim_texture.c", "around < side ? around : 2 * side - 1 - around", "around % side", "a mirror that is none"),
    ("sim/pvr_sim_texture.c", "at < 0 ? -1 - at : at", "at", "a mirror at one end only"),
    ("sim/pvr_sim_texture.c", "pvr_sim_set_predicate(sim, outside, false)", "pvr_sim_set_predicate(sim, false, false)", "a texel stored beside the image"),
    ("sim/pvr_sim_graphics.c", "is / w)", "is)", "nothing over w"),
    ("sim/pvr_sim_graphics.c", "is[i | 1u] - is[i & 2u]", "is[1] - is[0]", "one slope for a quad"),
    ("sim/pvr_sim_graphics.c", "if (!on && !quad[0].loose) {", "if (false) {", "slopes of pixels that have gone another way, unasked"),
    ("sim/pvr_sim_graphics.c", "(on ? pvr_sim_get : pvr_sim_old)", "(pvr_sim_get)", "a pixel that has gone another way has to have something"),
    ("sim/pvr_sim_graphics.c", "is[i | 2u] - is[i & 1u]", "is[i | 2u] - is[0]", "a slope down that goes across"),
    ("sim/pvr_sim_graphics.c", "sim->kept = set != (f[PVR_ASKS_NOT] != 0);", "sim->kept = set;", "a fragment there when it is not"),
    ("sim/pvr_sim_graphics.c", "if (pvr_sim_seen(sim)) {", "{", "colours of one that is not there"),
    ("sim/pvr_sim_graphics.c", "(sim->ordered >> PVR_ORDER_PIXEL & 1u) == 0", "0", "colours before it is their turn"),
    ("sim/pvr_sim_graphics.c", "(sim->ordered >> PVR_ORDER_RESULT & 1u) == 0", "0", "a result before it is its turn"),
    ("sim/pvr_sim_graphics.c", "f[PVR_TO] != sim->results", "0", "results in any order"),
    ("sim/pvr_sim_graphics.c", "fminf(s[3], 1.0f - d[3])", "s[3]", "more alpha than is left"),
    ("sim/pvr_sim_graphics.c", "*out = d[i] * b - s[i] * a;", "*out = s[i] * a - d[i] * b;", "the old colour taken from the new one"),
    ("sim/pvr_sim_graphics.c", "r[i] = clamped ? pvr_sim_kept_to(r[i]) : r[i];", "", "a colour of sRGB below nothing"),
    ("sim/pvr_sim_graphics.c", "if (isnan(r[i]))", "if (0)", "an alpha that is not there"),
    ("sim/pvr_sim_graphics.c", "return sim->last || (sim->results == 0 && !sim->colored) ||", "return true ||", "an end nobody said"),
    ("sim/pvr_sim_pack.c", "from[which]", "from[i]", "a texel's components in the shader's order"),
    ("sim/pvr_sim_pack.c", "f = isnan(f) ? 0.0f : fminf(fmaxf(f, least), 1.0f);", "", "more than a texel can hold"),
]
def one(n):
    path, was, bad, what = mistakes[n]
    d = "%s/m%d" % (tmp, n)
    shutil.copytree("compiler", d)
    text = open(d + "/" + path).read()
    if text.count(was) < 1:
        return "the line of a mistake is not there: " + was
    open(d + "/" + path, "w").write(text.replace(was, bad))
    subprocess.run(["sh", "-c", 'cc -std=c11 -O1 -w -fsanitize=address,undefined -fno-sanitize-recover=all -I "$0/isa" -I "$0/sim" -I state -I tests '
        'tests/pvr_sim_test*.c "$0"/isa/*.c "$0"/sim/*.c state/*.c -lm -o "$0/test"', d], check=True)
    # what never ends is stopped by the processor time it takes: by the clock, a busy computer would seem to catch every mistake
    r = subprocess.run(["sh", "-c", 'ulimit -t 60 && exec "$0"', d + "/test"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
    shutil.rmtree(d)
    return None if r else "NOT CAUGHT: " + what
with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
    missed = [m for m in pool.map(one, range(len(mistakes))) if m]
if missed:
    sys.exit("\n".join("pvr-sim-test: " + m for m in missed))
print("pvr-sim-test: %d mistakes, all caught" % len(mistakes))
PY
