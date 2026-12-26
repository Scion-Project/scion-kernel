#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""A kernel in AIR for pvr-driver-test.sh that says everything a thread is told of its place, and meets the others of its threadgroup.
usage: pvr-metal/tests/air/grid.py TO        (TO/pvr_grid_cs.ll)"""
import sys

from make import OUT, Kernel

TOLD = 'i32 %d, !"air.%s", !"air.arg_type_name", !"%s", !"air.arg_name", !"a%d"'
PLACES = ["thread_position_in_grid", "threads_per_grid", "threadgroup_position_in_grid", "thread_position_in_threadgroup", "threads_per_threadgroup",
          "threadgroups_per_grid"]
OWN = ('i32 %d, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 3, !"air.arg_type_size", i32 4, '
       '!"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"tally"')
WORDS = 24


def grid():
    """out: WORDS a thread, at its place in the grid: three each of PLACES, its number in the group, how many threads of the group met,
    and how often this thread ran (driver_test_grids.c)"""
    n = len(PLACES)
    k = Kernel("pvr_grid_cs", "ptr addrspace(1) %%out, %s, i32 %%index, ptr addrspace(3) %%tally" % ", ".join("<3 x i32> %%a%d" % i for i in range(n)),
               [OUT % (0, 0, 0)] + [TOLD % (i + 1, name, "uint3", i) for i, name in enumerate(PLACES)] +
               [TOLD % (n + 1, "thread_index_in_threadgroup", "uint", n), OWN % (n + 2)])

    def part(which, side):
        return k.do("extractelement <3 x i32> %%a%d, i64 %d" % (which, side))

    def add(space, to):
        return k.call("i32", "air.atomic.%s.add.u.i32" % ("global" if space == 1 else "local"), "ptr addrspace(%d) %s" % (space, to), "i32 1", "i32 0",
                      "i32 %d" % (2 if space == 1 else 1), "i1 true")
    row = k.do("add i32 %s, %s" % (k.do("mul i32 %s, %s" % (part(0, 2), part(1, 1))), part(0, 1)))
    row = k.do("add i32 %s, %s" % (k.do("mul i32 %s, %s" % (row, part(1, 0))), part(0, 0)))
    row = k.do("mul i64 %s, %d" % (k.do("zext i32 %s to i64" % row), WORDS))
    for i in range(3 * n):
        k.store("%out", k.do("add i64 %s, %d" % (row, i)), part(i // 3, i % 3))
    k.store("%out", k.do("add i64 %s, %d" % (row, 3 * n)), "%index")
    # one thread empties the tally, all of them count themselves, and all of them look
    k.lines.append("  br i1 %s, label %%first, label %%all\nfirst:\n  store i32 0, ptr addrspace(3) %%tally, align 4\n  br label %%all\nall:" %
                   k.do("icmp eq i32 %index, 0"))
    k.call("void", "air.wg.barrier", "i32 2", "i32 1")
    add(3, "%tally")
    # they meet as often as the grid has rows, twice at most: the same for all of them, which the compiler has to see
    rows = k.do("icmp ugt i32 %s, 1" % part(1, 1))
    k.lines.append("  br label %meet\nmeet:\n  %first_time = phi i1 [ true, %all ], [ false, %meet ]")
    k.call("void", "air.wg.barrier", "i32 2", "i32 1")
    k.lines.append("  br i1 %s, label %%meet, label %%met\nmet:" % k.do("and i1 %%first_time, %s" % rows))
    k.store("%out", k.do("add i64 %s, %d" % (row, 3 * n + 1)), k.do("load i32, ptr addrspace(3) %tally, align 4"))
    add(1, k.do("getelementptr inbounds i32, ptr addrspace(1) %%out, i64 %s" % k.do("add i64 %s, %d" % (row, 3 * n + 2))))
    return k.text()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1] + "/pvr_grid_cs.ll", "w") as f:
        f.write(grid())
