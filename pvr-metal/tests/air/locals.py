#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Kernels in AIR for pvr-nir-test.sh whose locals hold textures and buffers next to numbers (tools/mesa/air/air_locals.c), after
the shape of what Apple's compiler writes of a struct that every function of a shader is handed and changes.
usage: pvr-metal/tests/air/locals.py TO        (TO/pvr_locals_cs.ll, pvr_branches_cs.ll)"""
import sys

from make import OUT, TEXTURE, WHERE, Kernel
from sets import THERE, place, read

GIVEN = "ptr addrspace(1) %out, ptr addrspace(1) %in, ptr addrspace(1) %a, ptr addrspace(1) %b, i32 %gid"
TEXTS = [OUT % (0, 0, 0), OUT % (1, 1, 1), TEXTURE % (2, 0, "read", "texture2d<float, read>", 0),
         TEXTURE % (3, 1, "read", "texture2d<float, read>", 1), WHERE % (4, "uint")]
WORDS = 8           # of numbers in the buffer for each thread: a whole one, and floats

THINGS = "%struct.Things = type { float, i32, ptr addrspace(1), ptr addrspace(1), ptr addrspace(1), ptr, [4 x float], %struct.Inner }\n" \
         "%struct.Inner = type { float, ptr addrspace(1) }\n"


def member(n, *more):
    return "getelementptr inbounds %struct.Things, ptr %t, i64 0, i32 " + ", i64 ".join([str(n)] + [str(m) for m in more])


# it reads what is in the struct, and for an odd number puts another texture and a place further on in the buffer there
CHANGE = '''
define internal fastcc void @pvr_change(ptr %%t) noinline {
  %%np = %s
  %%xp = %s
  %%from = %s
  %%look = %s
  %%other = %s
  %%place = load ptr addrspace(1), ptr %%from, align 8
  %%n = load i32, ptr addrspace(1) %%place, align 4
  store i32 %%n, ptr %%np, align 4
  %%first = getelementptr inbounds i32, ptr addrspace(1) %%place, i64 1
  store ptr addrspace(1) %%first, ptr %%from, align 8
  store float 1.0, ptr %%xp, align 8
  %%bit = and i32 %%n, 1
  %%odd = icmp ne i32 %%bit, 0
  br i1 %%odd, label %%swap, label %%on
swap:
  %%b = load ptr addrspace(1), ptr %%other, align 8
  store ptr addrspace(1) %%b, ptr %%look, align 8
  %%second = getelementptr inbounds i32, ptr addrspace(1) %%place, i64 2
  store ptr addrspace(1) %%second, ptr %%from, align 8
  store float 2.0, ptr %%xp, align 8
  br label %%on
on:
  %%backp = %s
  %%back = load ptr, ptr %%backp, align 8
  %%third = getelementptr inbounds float, ptr %%back, i64 1
  %%x = load float, ptr %%xp, align 8
  %%y = fmul float %%x, 3.0
  store float %%y, ptr %%third, align 4
  ret void
}
''' % tuple(member(n) for n in (1, 0, 4, 2, 3, 5))


def locals_():
    """eight results a thread: a texel of the texture in a copy of the struct, one of the texture in the struct itself, put back
    since; the float after a loop that walks the buffer by the pointer in the struct, and the copy's from before it; what a
    function stored through the pointer into the struct that the struct has; the buffer where the pointer has got to; a number
    of a struct in the struct, stored and loaded whole, and the texel of the texture it holds"""
    k = Kernel("pvr_locals_cs", GIVEN, TEXTS)

    def of(which, n, *more):
        return k.do(member(n, *more).replace("%t,", "%%%s," % which))

    def put(kind, value, to):
        k.lines.append("  store %s %s, ptr %s, align 8" % (kind, value, to))

    def get(kind, at, align=8):
        return k.do("load %s, ptr %s, align %d" % (kind, at, align))
    k.lines += ["  %t = alloca %struct.Things, align 8", "  %copy = alloca %struct.Things, align 8"]
    wide = k.do("zext i32 %gid to i64")
    start = k.do("getelementptr inbounds i32, ptr addrspace(1) %%in, i64 %s" % k.do("mul i64 %s, %d" % (wide, WORDS)))
    put(THERE, "%a", of("t", 2))
    put("i64", k.do("ptrtoint ptr addrspace(1) %b to i64"), of("t", 3))       # as AvatarKit's fill in some of theirs
    put(THERE, start, of("t", 4))
    put("ptr", of("t", 6, 0), of("t", 5))
    k.declared["pvr_change"] = "declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)"
    k.lines.append("  tail call fastcc void @pvr_change(ptr %t)")
    # a whole struct, a number and a texture, into the struct and out of it again
    inner = k.do("insertvalue %%struct.Inner { float undef, ptr addrspace(1) undef }, float %s, 0" % k.do("uitofp i32 %gid to float"))
    k.lines.append("  store %%struct.Inner %s, ptr %s, align 8" % (k.do("insertvalue %%struct.Inner %s, ptr addrspace(1) %%b, 1" % inner), of("t", 7)))
    k.lines.append("  call void @llvm.memcpy.p0.p0.i64(ptr %copy, ptr %t, i64 72, i1 false)")
    put(THERE, "%a", of("t", 2))
    # as many turns as bits 1 and 2 of the number say
    turns = k.do("and i32 %s, 3" % k.do("lshr i32 %s, 1" % get("i32", of("t", 1), 4)))
    k.lines.append("  br label %head\nhead:")
    k.lines.append("  %i = phi i32 [ 0, %0 ], [ %next, %body ]".replace("%0", "%entry"))
    k.lines.append("  %%more = icmp ult i32 %%i, %s\n  br i1 %%more, label %%body, label %%done\nbody:" % turns)
    here = get(THERE, of("t", 4))
    x = k.do("fadd float %s, %s" % (get("float", of("t", 0)), k.do("load float, %s %s, align 4" % (THERE, here))))
    put("float", x, of("t", 0))
    put(THERE, k.do("getelementptr inbounds i32, %s %s, i64 1" % (THERE, here)), of("t", 4))
    k.lines.append("  %next = add i32 %i, 1\n  br label %head\ndone:")
    at, _ = place(k)
    inside = k.do("getelementptr inbounds %%struct.Inner, ptr %s, i64 0, i32 1" % of("copy", 7))
    whole = k.do("load %%struct.Inner, ptr %s, align 8" % of("copy", 7))
    results = [read(k, get(THERE, of("copy", 2)), at), read(k, get(THERE, of("t", 2)), at), get("float", of("t", 0)), get("float", of("copy", 0)),
               get("float", of("copy", 6, 1), 4), k.do("load float, %s %s, align 4" % (THERE, get(THERE, of("t", 4)))),
               k.do("extractvalue %%struct.Inner %s, 0" % whole), read(k, get(THERE, inside), at)]
    row = k.do("mul i64 %s, %d" % (wide, len(results)))
    for i, r in enumerate(results):
        k.store("%out", k.do("add i64 %s, %d" % (row, i)), r, "float")
    return k.text(THINGS + CHANGE).replace("{\n  %t =", "{\nentry:\n  %t =")


def branches():
    """no function called and nothing refused: a local with a texture and a float, whose float the odd numbers write a second time"""
    k = Kernel("pvr_branches_cs", GIVEN, TEXTS)
    k.lines += ["  %t = alloca %struct.Inner, align 8", "  %tp = getelementptr inbounds %struct.Inner, ptr %t, i64 0, i32 1",
                "  store ptr addrspace(1) %a, ptr %tp, align 8", "  store float 1.0, ptr %t, align 8"]
    wide = k.do("zext i32 %gid to i64")
    n = k.load("%in", k.do("mul i64 %s, %d" % (wide, WORDS)))
    k.lines.append("  br i1 %s, label %%odd, label %%on\nodd:\n  store float 2.0, ptr %%t, align 8\n  br label %%on\non:" %
                   k.do("icmp ne i32 %s, 0" % k.do("and i32 %s, 1" % n)))
    row = k.do("shl i64 %s, 1" % wide)
    k.store("%out", row, k.do("load float, ptr %t, align 8"), "float")
    k.store("%out", k.do("add i64 %s, 1" % row), read(k, k.do("load ptr addrspace(1), ptr %tp, align 8"), place(k)[0]), "float")
    return k.text(THINGS)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    for name, text in (("locals", locals_()), ("branches", branches())):
        with open("%s/pvr_%s_cs.ll" % (sys.argv[1], name), "w") as f:
            f.write(text)
