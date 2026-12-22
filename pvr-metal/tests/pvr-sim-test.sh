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
		-I "$1/isa" -I "$1/sim" -I tests tests/pvr_sim_test*.c "$1"/isa/*.c "$1"/sim/*.c -lm -o "$2"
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
    ("sim/pvr_sim_registers.c", "reg->unit != unit && reg->made > sim->through[reg->unit]", "0", "two results race for a register"),
    ("sim/pvr_sim_registers.c", "reg->read > sim->through[PVR_SIM_MEMORY]", "0", "a register written before a store has read it"),
    ("sim/pvr_sim_registers.c", "(sim->temps != 0 ? sim->temps : PVR_SIM_TEMPS)", "PVR_SIM_TEMPS", "more registers than there are"),
    ("sim/pvr_sim_registers.c", "sim->predicate.made > sim->through[PVR_SIM_ARITHMETIC]", "0", "a condition without a wait"),
    ("sim/pvr_sim_registers.c", "!(for_float && sim->predicate_of_float)", "!sim->predicate_of_float", "a float's condition is there for everybody at once"),
    ("sim/pvr_sim_registers.c", "(fine >> (i - 2u) & 1u) != 0", "false", "the waits on the slow counters do nothing"),
    ("sim/pvr_sim.c", "unit == PVR_SIM_SLOW && issue < PVR_ISSUE_FINE0", "0", "a slow instruction may tell any counter"),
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
    ("sim/pvr_sim_bits.c", "pvr_sim_set_predicate(sim, r == 0, false);", "pvr_sim_set_predicate(sim, r != 0, false);", "the condition of the logic the wrong way round"),
    ("sim/pvr_sim_bits.c", "n == 32 ? UINT32_MAX", "n == 32 ? 32", "the place of a bit that is not there"),
    ("sim/pvr_sim_convert.c", "double d = isnan(f) ? 0.0 : (double)f;", "double d = isnan(f) ? 1.0 : (double)f;", "what is no number becomes one"),
    ("sim/pvr_sim_convert.c", "i * bits >= 32", "0", "more packed than fits"),
    ("sim/pvr_sim_memory.c", "now = was == looked_for ? with : was;", "now = with;", "an exchange that does not compare"),
    ("sim/pvr_sim_memory.c", "* stride", "* 8u", "rows without their distance"),
    ("sim/pvr_sim_memory.c", "sim->fence > sim->through[PVR_SIM_MEMORY]", "0", "no fence where the group met"),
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
]
def one(n):
    path, was, bad, what = mistakes[n]
    d = "%s/m%d" % (tmp, n)
    shutil.copytree("compiler", d)
    text = open(d + "/" + path).read()
    if text.count(was) < 1:
        return "the line of a mistake is not there: " + was
    open(d + "/" + path, "w").write(text.replace(was, bad))
    subprocess.run(["sh", "-c", 'cc -std=c11 -O1 -w -fsanitize=address,undefined -fno-sanitize-recover=all -I "$0/isa" -I "$0/sim" -I tests '
        'tests/pvr_sim_test*.c "$0"/isa/*.c "$0"/sim/*.c -lm -o "$0/test"', d], check=True)
    try:
        r = subprocess.run([d + "/test"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode
    except subprocess.TimeoutExpired:
        r = 1
    shutil.rmtree(d)
    return None if r else "NOT CAUGHT: " + what
with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
    missed = [m for m in pool.map(one, range(len(mistakes))) if m]
if missed:
    sys.exit("\n".join("pvr-sim-test: " + m for m in missed))
print("pvr-sim-test: %d mistakes, all caught" % len(mistakes))
PY
