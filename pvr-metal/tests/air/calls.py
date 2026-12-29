#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""A kernel in AIR for pvr-nir-test.sh with functions called through pointers, and other things that iOS's posters and maps do:
written here, after the shape of what Apple's compiler writes.
usage: pvr-metal/tests/air/calls.py TO        (TO/pvr_calls_cs.ll)"""
import sys

from make import OUT, WHERE, Kernel

THERE = "ptr addrspace(1)"
RESULTS, WORDS = 9, 8           # of a thread, in the first two buffers
SMALL = 14                      # bytes of a struct of seven halves, one right behind the other

# what a call through a table returns; a struct with the bytes Metal's compiler fills up with; seven halves
TYPES = '''%struct.Got = type { float, i32 }
%struct.Stroke = type { float, float, [8 x i8] }
%struct.Small = type { [7 x half] }
@pvr_low = internal addrspace(2) constant [5 x i32] [i32 0, i32 11, i32 12, i32 13, i32 14], align 4
@pvr_high = internal addrspace(2) constant [4 x i32] [i32 901, i32 902, i32 903, i32 904], align 4
'''
FUNCTIONS = '''
define internal %struct.Got @pvr_more(float %x, i32 %n) noinline {
  %y = fadd float %x, 1.0
  %a = insertvalue %struct.Got undef, float %y, 0
  %b = insertvalue %struct.Got %a, i32 %n, 1
  ret %struct.Got %b
}
define internal %struct.Got @pvr_twice(float %x, i32 %n) noinline {
  %y = fmul float %x, 2.0
  %m = add i32 %n, 100
  %a = insertvalue %struct.Got undef, float %y, 0
  %b = insertvalue %struct.Got %a, i32 %m, 1
  ret %struct.Got %b
}
define internal %struct.Got @pvr_either(float %x, i32 %n) noinline {
  %far = fcmp ogt float %x, 500.0
  br i1 %far, label %one, label %other
one:
  %m = mul i32 %n, 3
  %a = insertvalue %struct.Got undef, float %x, 0
  %b = insertvalue %struct.Got %a, i32 %m, 1
  ret %struct.Got %b
other:
  %y = fneg float %x
  %c = insertvalue %struct.Got undef, float %y, 0
  %d = insertvalue %struct.Got %c, i32 7, 1
  ret %struct.Got %d
}
define internal %struct.Got @pvr_half(float %x, i32 %n) noinline {
  %m = xor i32 %n, 255
  %b = insertvalue %struct.Got { float 0.5, i32 undef }, i32 %m, 1
  ret %struct.Got %b
}
define internal void @pvr_put(ptr addrspace(1) %to, i32 %n) noinline {
  %m = add i32 %n, 5
  store i32 %m, ptr addrspace(1) %to, align 4
  ret void
}
define internal void @pvr_put_other(ptr addrspace(1) %to, i32 %n) noinline {
  %m = mul i32 %n, 9
  store i32 %m, ptr addrspace(1) %to, align 4
  ret void
}
define internal fastcc %struct.Got @pvr_pick(ptr addrspace(8) %table, float %x, i32 %n) noinline {
  %which = and i32 %n, 3
  %wide = zext i32 %which to i64
  %at = getelementptr inbounds ptr, ptr addrspace(8) %table, i64 %wide
  %f = load ptr, ptr addrspace(8) %at, align 8
  %got = tail call %struct.Got %f(float %x, i32 %n)
  ret %struct.Got %got
}
'''


def whole():
    """a struct as a function returns it that was handed one: member after member, and the bytes behind them as well"""
    lines, v = ["define internal fastcc %struct.Stroke @pvr_whole(ptr addrspace(1) %from) noinline {"], "undef"
    for i, (kind, at) in enumerate([("float", "0"), ("float", "1")] + [("i8", "2, %d" % n) for n in range(8)]):
        lines += ["  %%p%d = getelementptr inbounds i8, ptr addrspace(1) %%from, i64 %d" % (i, 4 * i if i < 2 else 6 + i),
                  "  %%m%d = load %s, ptr addrspace(1) %%p%d, align %d" % (i, kind, i, 4 if i < 2 else 1),
                  "  %%v%d = insertvalue %%struct.Stroke %s, %s %%m%d, %s" % (i, v, kind, i, at)]
        v = "%%v%d" % i
    return "\n".join(lines + ["  ret %struct.Stroke " + v, "}\n"])


def calls():
    """nine results a thread: what the function of a table its number names returns, a float and a number; a word of one of two
    tables; a float and two bytes of a struct a function loaded whole; what a function chosen like this wrote; and the number of
    one that is the same for all; its threadgroup's number. The third buffer: seven halves of the fourth, copied through a local, and behind all of those
    three bytes a thread."""
    k = Kernel("pvr_calls_cs", ", ".join("%s %%%s" % (THERE, b) for b in ("out", "in", "to", "from")) + ", i32 %gid",
               [OUT % (i, i, i) for i in range(4)] + [WHERE % (4, "uint")])

    def put(value, to):
        k.lines.append("  store ptr %s, ptr %s, align 8" % (value, to))
    k.lines += ["  %table = alloca [4 x ptr], align 8", "  %puts = alloca [2 x ptr], align 8", "  %one = alloca ptr, align 8",
                "  %small = alloca %struct.Small, align 2"]
    for i, f in enumerate(("more", "twice", "either", "half")):
        put("@pvr_" + f, k.do("getelementptr inbounds [4 x ptr], ptr %%table, i64 0, i64 %d" % i))
    for i, f in enumerate(("put", "put_other")):
        put("@pvr_" + f, k.do("getelementptr inbounds [2 x ptr], ptr %%puts, i64 0, i64 %d" % i))
    put("@pvr_half", "%one")
    wide = k.do("zext i32 %gid to i64")
    given, row = k.do("mul i64 %s, %d" % (wide, WORDS)), k.do("mul i64 %s, %d" % (wide, RESULTS))
    n, x = k.load("%in", given), k.load("%in", k.do("add i64 %s, 1" % given), "float")
    results = []

    def got(text):
        v = k.do(text)
        results.append(k.do("bitcast float %s to i32" % k.do("extractvalue %%struct.Got %s, 0" % v)))
        results.append(k.do("extractvalue %%struct.Got %s, 1" % v))
    got("call fastcc %%struct.Got @pvr_pick(ptr addrspace(8) %s, float %s, i32 %s)" % (k.do("addrspacecast ptr %table to ptr addrspace(8)"), x, n))
    bit = k.do("icmp ne i32 %s, 0" % k.do("and i32 %s, 4" % n))
    k.lines.append("  br i1 %s, label %%high, label %%low\nhigh:\n  br label %%on\nlow:\n  br label %%on\non:" % bit)
    words = k.do("phi ptr addrspace(2) [ @pvr_high, %high ], [ getelementptr inbounds ([5 x i32], ptr addrspace(2) @pvr_low, i64 0, i64 1), %low ]")
    where = k.do("getelementptr inbounds i32, ptr addrspace(2) %s, i64 %s" % (words, k.do("zext i32 %s to i64" % k.do("and i32 %s, 3" % n))))
    results.append(k.do("load i32, ptr addrspace(2) %s, align 4" % where))
    stroke = k.do("call fastcc %%struct.Stroke @pvr_whole(%s %s)" % (THERE, k.do("getelementptr inbounds i32, %s %%in, i64 %s" %
                                                                               (THERE, k.do("add i64 %s, 2" % given)))))
    results.append(k.do("bitcast float %s to i32" % k.do("extractvalue %%struct.Stroke %s, 1" % stroke)))
    for byte in (1, 6):
        results.append(k.do("zext i8 %s to i32" % k.do("extractvalue %%struct.Stroke %s, 2, %d" % (stroke, byte))))
    here = k.do("getelementptr inbounds i32, %s %%out, i64 %s" % (THERE, k.do("add i64 %s, 6" % row)))
    f = k.do("load ptr, ptr %s, align 8" % k.do("getelementptr inbounds ptr, ptr %%puts, i64 %s" % k.do(
        "zext i32 %s to i64" % k.do("lshr i32 %s, 2" % k.do("and i32 %s, 4" % n)))))
    k.lines.append("  tail call void %s(%s %s, i32 %s)" % (f, THERE, here, n))
    for i, r in enumerate(results):
        k.store("%out", k.do("add i64 %s, %d" % (row, i)), r)
    v = k.do("call %%struct.Got %s(float %s, i32 %s)" % (k.do("load ptr, ptr %one, align 8"), x, n))
    k.store("%out", k.do("add i64 %s, 7" % row), k.do("extractvalue %%struct.Got %s, 1" % v))
    k.store("%out", k.do("add i64 %s, 8" % row), k.do("zext i16 %s to i32" % k.call("i16", "air.get_group_id.i16", "i16 0")))
    places = [k.do("getelementptr inbounds %%struct.Small, %s %%%s, i64 %s" % (THERE, b, wide)) for b in ("to", "from")]
    k.declared["llvm.memcpy.p0.p1.i64"] = "declare void @llvm.memcpy.p0.p1.i64(ptr, ptr addrspace(1), i64, i1)"
    k.declared["llvm.memcpy.p1.p0.i64"] = "declare void @llvm.memcpy.p1.p0.i64(ptr addrspace(1), ptr, i64, i1)"
    k.declared["llvm.memcpy.p1.p1.i64"] = "declare void @llvm.memcpy.p1.p1.i64(ptr addrspace(1), ptr addrspace(1), i64, i1)"
    k.lines.append("  call void @llvm.memcpy.p0.p1.i64(ptr align 2 %%small, %s align 2 %s, i64 %d, i1 false)" % (THERE, places[1], SMALL))
    k.lines.append("  call void @llvm.memcpy.p1.p0.i64(%s align 2 %s, ptr align 2 %%small, i64 %d, i1 false)" % (THERE, places[0], SMALL))
    behind = k.do("add i64 %s, 8192" % k.do("mul i64 %s, 3" % wide))
    places = [k.do("getelementptr inbounds i8, %s %%%s, i64 %s" % (THERE, b, behind)) for b in ("to", "from")]
    k.lines.append("  call void @llvm.memcpy.p1.p1.i64(%s %s, %s %s, i64 3, i1 false)" % (THERE, places[0], THERE, places[1]))
    return k.text(TYPES + FUNCTIONS + whole())


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1] + "/pvr_calls_cs.ll", "w") as f:
        f.write(calls())
