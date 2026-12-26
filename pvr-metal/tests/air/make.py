#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Kernels in AIR for pvr-nir-test.sh, one call after the other: what iOS 27.3's shaders ask the front end for and no kernel of
mali-metal/shaders does. Written here, with nothing of Apple's in it but the names of its functions and the shape of its metadata.
usage: pvr-metal/tests/air/make.py TO        (TO/pvr_more_cs.ll, pvr_slots_cs.ll, pvr_levels_cs.ll, pvr_depths_cs.ll, pvr_tallies_cs.ll,
       pvr_samplers_cs.ll, pvr_bicubic_cs.ll, pvr_returned_cs.ll, pvr_module_mm_tint_fs.ll)"""
import os
import re
import sys

HEAD = '''source_filename = "%s"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"
'''
TAIL = '''
!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}
!0 = !{i32 2, i32 8, i32 0}
!1 = !{!"Metal", i32 4, i32 0, i32 0}
!2 = !{ptr @%s, !3, !4}
!3 = !{}
!4 = !{%s}
'''
OUT = 'i32 %d, !"air.buffer", !"air.location_index", i32 %d, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"b%d"'
WHERE = 'i32 %d, !"air.thread_position_in_grid", !"air.arg_type_name", !"%s", !"air.arg_name", !"gid"'
TEXTURE = 'i32 %d, !"air.texture", !"air.location_index", i32 %d, i32 1, !"air.%s", !"air.arg_type_name", !"%s", !"air.arg_name", !"t%d"'


class Kernel:
    def __init__(self, name, arguments, texts):
        self.name, self.arguments, self.texts = name, arguments, texts
        self.lines, self.declared, self.n = [], {}, 0

    def do(self, text):
        self.n += 1
        self.lines.append("  %%v%d = %s" % (self.n, text))
        return "%%v%d" % self.n

    def call(self, to, name, *arguments):
        self.declared[name] = "declare %s @%s(%s)" % (to, name, ", ".join(re.sub(r" (<i32[^<>]*>|\S+)$", "", a) for a in arguments))
        text = "tail call %s @%s(%s)" % (to, name, ", ".join(arguments))
        if to == "void":
            self.lines.append("  " + text)
            return None
        return self.do(text)

    def text(self, before=""):
        notes = ["!%d = !{%s}" % (10 + i, t) for i, t in enumerate(self.texts)]
        return (HEAD % self.name + before + "\n".join(self.declared.values()) + "\ndefine void @%s(%s) local_unnamed_addr {\n" %
                (self.name, self.arguments) + "\n".join(self.lines) + "\n  ret void\n}\n" +
                TAIL % (self.name, ", ".join("!%d" % (10 + i) for i in range(len(self.texts)))) + "\n".join(notes) + "\n")

    def load(self, buffer, at, type="i32"):
        p = self.do("getelementptr inbounds i32, ptr addrspace(1) %s, i64 %s" % (buffer, at))
        return self.do("load %s, ptr addrspace(1) %s, align 4" % (type, p))

    def store(self, buffer, at, value, type="i32"):
        p = self.do("getelementptr inbounds i32, ptr addrspace(1) %s, i64 %s" % (buffer, at))
        self.lines.append("  store %s %s, ptr addrspace(1) %s, align 4" % (type, value, p))


BUFFERS = "ptr addrspace(1) %out, ptr addrspace(1) %in, i32 %gid"
BUFFER_TEXTS = [OUT % (0, 0, 0), OUT % (1, 1, 1), WHERE % (2, "uint")]


def more():
    """in: eight words a thread, a b c d whole numbers and x y z w floats. out: MORE_WORDS a thread (pvr_nir_test_more.c)"""
    k = Kernel("pvr_more_cs", BUFFERS, BUFFER_TEXTS)
    wide = k.do("zext i32 %gid to i64")
    row, given, results = k.do("shl i64 %s, 6" % wide), k.do("shl i64 %s, 3" % wide), []
    a, b, c, d = (k.load("%in", k.do("add i64 %s, %d" % (given, i))) for i in range(4))
    x, y, z, w = (k.load("%in", k.do("add i64 %s, %d" % (given, i + 4)), "float") for i in range(4))
    a16, b16, c16 = (k.do("trunc i32 %s to i16" % v) for v in (a, b, c))
    x16 = k.do("fptrunc float %s to half" % x)

    def whole(name, *arguments):
        results.append(k.call("i32", name, *arguments))

    def short(name, *arguments):
        results.append(k.do("zext i16 %s to i32" % k.call("i16", name, *arguments)))

    def real(name, *arguments):
        results.append(k.do("bitcast float %s to i32" % k.call("float", name, *arguments)))

    whole("llvm.fshl.i32", "i32 " + a, "i32 " + b, "i32 " + c)
    whole("llvm.fshr.i32", "i32 " + a, "i32 " + b, "i32 " + c)
    short("llvm.fshl.i16", "i16 " + a16, "i16 " + b16, "i16 " + c16)
    whole("llvm.bitreverse.i32", "i32 " + a)
    short("air.reverse_bits.i16", "i16 " + a16)
    whole("llvm.bswap.i32", "i32 " + a)
    whole("llvm.ctpop.i32", "i32 " + a)
    real("llvm.minnum.f32", "float " + x, "float " + y)
    real("llvm.maxnum.f32", "float " + x, "float " + y)
    whole("llvm.abs.i32", "i32 " + a, "i1 false")
    whole("llvm.usub.sat.i32", "i32 " + a, "i32 " + b)
    whole("llvm.uadd.sat.i32", "i32 " + a, "i32 " + b)
    whole("llvm.ssub.sat.i32", "i32 " + a, "i32 " + b)
    whole("llvm.sadd.sat.i32", "i32 " + a, "i32 " + b)
    real("air.asinh.f32", "float " + x)
    real("air.fast_acosh.f32", "float " + k.do("fadd float %s, 1.0" % k.call("float", "air.fabs.f32", "float " + x)))
    real("air.atanh.f32", "float " + y)
    real("air.tanpi.f32", "float " + x)
    results.append(k.do("bitcast float %s to i32" % k.do("fpext half %s to float" % k.call("half", "air.asinh.f16", "half " + x16))))
    whole("air.max3.s.i32", "i32 " + a, "i32 " + b, "i32 " + c)
    whole("air.min3.u.i32", "i32 " + a, "i32 " + b, "i32 " + c)
    whole("air.mad24.u.i32", *("i32 " + k.do("and i32 %s, 16777215" % v) for v in (a, b)), "i32 " + c)
    short("air.rhadd.u.i16", "i16 " + a16, "i16 " + b16)
    whole("air.hadd.s.i32", "i32 " + a, "i32 " + b)
    short("air.get_simdgroup_size.i16")
    short("air.get_local_size.i16", "i16 0")
    whole("air.get_thread_index_in_simdgroup.i32")
    short("air.get_simdgroup_index_in_threadgroup.i16")
    mask = k.do("trunc i32 %s to i16" % k.load("%in", "3"))
    whole("air.quad_shuffle_xor.i32", "i32 " + a, "i16 " + mask)
    for way in ("inclusive", "exclusive"):
        whole("air.quad_prefix_%s_sum.u.i32" % way, "i32 " + a)
        whole("air.quad_prefix_%s_product.u.i32" % way, "i32 " + a)
    short("air.quad_active_threads_mask")
    short("air.quad_ballot", "i1 " + k.do("trunc i32 %s to i1" % a))
    color = "<4 x float> undef"
    for i, v in enumerate((x, y, z, w)):
        color = "<4 x float> " + k.do("insertelement %s, float %s, i64 %d" % (color, v, i))
    whole("air.pack.unorm.rgb10a2.v4f32", color)
    whole("air.pack.snorm.rgb10a2.v4f32", color)
    whole("air.pack.unorm.rgb9e5.v3f32", "<3 x float> " + k.do("shufflevector %s, <4 x float> undef, <3 x i32> <i32 0, i32 1, i32 2>" % color))
    for name, parts in (("air.unpack.unorm.rgb10a2.v4f32", 4), ("air.unpack.snorm.rgb10a2.v4f32", 4), ("air.unpack.unorm.rgb9e5.v3f32", 3)):
        pixel = k.call("<%d x float>" % parts, name, "i32 " + a)
        for i in range(parts):
            results.append(k.do("bitcast float %s to i32" % k.do("extractelement <%d x float> %s, i64 %d" % (parts, pixel, i))))
    for i, r in enumerate(results):
        k.store("%out", k.do("add i64 %s, %d" % (row, i)), r)
    return k.text()


def slots():
    """a function that is given a place of its caller's, with the place of another one in it and a buffer's address in that"""
    k = Kernel("pvr_slots_cs", BUFFERS, BUFFER_TEXTS)
    before = '''
%inner = type { ptr addrspace(1), i32 }
%outer = type { ptr, i32 }
define internal i32 @deep(ptr nocapture readonly %o, i32 %i) noinline {
  %pp = getelementptr inbounds %outer, ptr %o, i64 0, i32 0
  %in = load ptr, ptr %pp, align 8
  %bp = getelementptr inbounds %inner, ptr %in, i64 0, i32 0
  %b = load ptr addrspace(1), ptr %bp, align 8
  %kp = getelementptr inbounds %inner, ptr %in, i64 0, i32 1
  %k = load i32, ptr %kp, align 8
  %at = add i32 %k, %i
  %wide = zext i32 %at to i64
  %ep = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %wide
  %e = load i32, ptr addrspace(1) %ep, align 4
  %mp = getelementptr inbounds %outer, ptr %o, i64 0, i32 1
  %m = load i32, ptr %mp, align 8
  %r = mul i32 %e, %m
  ret i32 %r
}
'''
    k.lines.append('''  %a = alloca %inner, align 8
  %b = alloca %outer, align 8
  %a0 = getelementptr inbounds %inner, ptr %a, i64 0, i32 0
  store ptr addrspace(1) %in, ptr %a0, align 8
  %a1 = getelementptr inbounds %inner, ptr %a, i64 0, i32 1
  %twice = shl i32 %gid, 1
  store i32 %twice, ptr %a1, align 8
  %b0 = getelementptr inbounds %outer, ptr %b, i64 0, i32 0
  store ptr %a, ptr %b0, align 8
  %b1 = getelementptr inbounds %outer, ptr %b, i64 0, i32 1
  %more = add i32 %gid, 3
  store i32 %more, ptr %b1, align 8
  %one = call i32 @deep(ptr %b, i32 0)
  store i32 7, ptr %b1, align 8
  %two = call i32 @deep(ptr %b, i32 1)''')
    wide = k.do("zext i32 %twice to i64")
    k.store("%out", wide, "%one")
    k.store("%out", k.do("add i64 %s, 1" % wide), "%two")
    return k.text(before)


def levels():
    """each thread of four stores to a level of its own, and one behind the last"""
    k = Kernel("pvr_levels_cs", "ptr addrspace(1) %to, <2 x i32> %gid", [TEXTURE % (0, 0, "write", "texture2d<float, write>", 0), WHERE % (1, "uint2")])
    gx, gy = (k.do("extractelement <2 x i32> %%gid, i64 %d" % i) for i in range(2))
    level, at = k.do("and i32 %s, 7" % gx), k.do("lshr i32 %s, 3" % gx)
    where = k.do("insertelement <2 x i32> %%gid, i32 %s, i64 0" % at)
    color = "<4 x float> <float 0.0, float 0.0, float 0.0, float 77.0>"
    for i, v in enumerate((at, gy, level)):
        color = "<4 x float> " + k.do("insertelement %s, float %s, i64 %d" % (color, k.do("uitofp i32 %s to float" % v), i))
    k.call("void", "air.write_texture_2d.v4f32", "ptr addrspace(1) %to", "<2 x i32> " + where, color, "i32 " + level, "i32 2")
    return k.text()


def depths():
    """a depth texture read with iOS 26's read sampler, and how large a level of it is"""
    k = Kernel("pvr_depths_cs", "ptr addrspace(1) %out, ptr addrspace(1) %from, <2 x i32> %gid",
               [OUT % (0, 0, 0), TEXTURE % (1, 0, "read", "depth2d<float, read>", 0), WHERE % (2, "uint2")])
    gx, gy = (k.do("extractelement <2 x i32> %%gid, i64 %d" % i) for i in range(2))
    row = k.do("shl i64 %s, 2" % k.do("zext i32 %s to i64" % k.do("add i32 %s, %s" % (gx, k.do("shl i32 %s, 5" % gy)))))
    sampler = k.call("ptr addrspace(2)", "air.get_read_sampler")
    near = k.do("trunc <2 x i32> %gid to <2 x i16>")
    texel = k.call("{ float, i8 }", "air.read_depth_2d.i16.f32", "ptr addrspace(1) %from", "ptr addrspace(2) " + sampler, "i32 1",
                   "<2 x i16> " + near, "<2 x i16> zeroinitializer", "i16 0", "i32 1")
    k.store("%out", row, k.do("extractvalue { float, i8 } %s, 0" % texel), "float")
    for i, (name, level) in enumerate((("width", 0), ("height", 0), ("width", 1))):
        k.store("%out", k.do("add i64 %s, %d" % (row, i + 1)), k.call("i32", "air.get_%s_depth_2d" % name, "ptr addrspace(1) %from", "i32 %d" % level))
    return k.text()


def tallies():
    """all threads add their float to four sums, take it from four more, and leave the greatest and the least of eight; then
    one of their own twice, with what the second one found"""
    k = Kernel("pvr_tallies_cs", BUFFERS, BUFFER_TEXTS)
    x = k.load("%in", k.do("zext i32 %gid to i64"), "float")
    mine = k.do("zext i32 %s to i64" % k.do("and i32 %gid, 3"))

    def tally(op, at):
        return k.call("float", "air.atomic.global.%s.f32" % op, "ptr addrspace(1) " + k.do("getelementptr inbounds i32, ptr addrspace(1) %%out, i64 %s" % at),
                      "float " + x, "i32 0", "i32 2", "i1 true")
    for i, op in enumerate(("add", "sub", "max", "min")):
        tally(op, k.do("add i64 %s, %d" % (mine, 4 * i)))
    own = k.do("add i64 %s, 64" % k.do("zext i32 %gid to i64"))
    tally("add", own)
    k.store("%out", k.do("add i64 %s, 64" % own), tally("add", own), "float")
    return k.text()


def samplers():
    """twenty looks at a texture, each through a sampler of its own in the shader: ten of them take the nearest, ten are linear"""
    k = Kernel("pvr_samplers_cs", "ptr addrspace(1) %out, ptr addrspace(1) %from, <2 x i32> %gid",
               [OUT % (0, 0, 0), TEXTURE % (1, 0, "sample", "texture2d<float, sample>", 0), WHERE % (2, "uint2")])
    nearest = 34901797601036873 - (1 << 9) - (1 << 11)          # clamped to the edge, linear between levels; the filters are these two
    gx, gy = (k.do("extractelement <2 x i32> %%gid, i64 %d" % i) for i in range(2))
    at = k.do("fmul <2 x float> %s, <float 0x3FA0000000000000, float 0x3FB0000000000000>" %
              k.do("fadd <2 x float> %s, <float 7.500000e-01, float 5.000000e-01>" % k.do("uitofp <2 x i32> %gid to <2 x float>")))
    row = k.do("mul i64 %s, 20" % k.do("zext i32 %s to i64" % k.do("add i32 %s, %s" % (gx, k.do("shl i32 %s, 3" % gy)))))
    before = ""
    for i in range(20):
        name = "@__air_sampler_state" + (".%d" % i if i else "")
        before += "%s = internal addrspace(2) constant i64 %d, align 8\n" % (name, nearest + (i % 2) * ((1 << 9) + (1 << 11)))
        texel = k.call("{ <4 x float>, i8 }", "air.sample_texture_2d.v4f32", "ptr addrspace(1) %from", "ptr addrspace(2) " + name, "<2 x float> " + at,
                       "i1 true", "<2 x i32> zeroinitializer", "i1 false", "float 0.0", "float 0.0", "i32 0")
        part = k.do("extractelement <4 x float> %s, i64 0" % k.do("extractvalue { <4 x float>, i8 } %s, 0" % texel))
        k.store("%out", k.do("add i64 %s, %d" % (row, i)), part, "float")
    return k.text(before)


def bicubic():
    """a texture through bicubic samplers of the shader's own: by its sides, and by pixels of a layer with an offset"""
    k = Kernel("pvr_bicubic_cs", "ptr addrspace(1) %out, ptr addrspace(1) %from, ptr addrspace(1) %layers, <2 x i32> %gid",
               [OUT % (0, 0, 0), TEXTURE % (1, 0, "sample", "texture2d<float, sample>", 0),
                TEXTURE % (2, 1, "sample", "texture2d_array<float, sample>", 0), WHERE % (3, "uint2")])
    clamped = 34901797601036873 - (1 << 9) - (1 << 11) - (2 << 13)
    curved = clamped + (2 << 9) + (2 << 11)
    names = ("@__air_sampler_state", "@__air_sampler_state.1")
    before = "%s = internal addrspace(2) constant i64 %d, align 8\n%s = internal addrspace(2) constant i64 %d, align 8\n" % (
        names[0], curved, names[1], curved + (1 << 15))
    gx, gy = (k.do("extractelement <2 x i32> %%gid, i64 %d" % i) for i in range(2))
    # places all over 32 x 16 texels and a little beyond, in eighths of a texel
    at = k.do("fmul <2 x float> %s, <float 1.125, float 5.625e-01>" % k.do("uitofp <2 x i32> %gid to <2 x float>"))
    at = k.do("fsub <2 x float> %s, <float 1.0, float 1.0>" % at)
    row = k.do("shl i64 %s, 1" % k.do("zext i32 %s to i64" % k.do("add i32 %s, %s" % (gx, k.do("shl i32 %s, 5" % gy)))))
    looks = (("air.sample_texture_2d.v4f32", "%from", names[0], "<2 x float> " + k.do("fmul <2 x float> %s, <float 3.125e-02, float 6.25e-02>" % at),
              "<2 x i32> zeroinitializer"),
             ("air.sample_texture_2d_array.v4f32", "%layers", names[1], "<2 x float> %s, i32 2" % at, "<2 x i32> <i32 3, i32 -2>"))
    for i, (op, texture, sampler, where, offset) in enumerate(looks):
        # the level asked for is another than 0: such a sampler takes 0 all the same
        texel = k.call("{ <4 x float>, i8 }", op, "ptr addrspace(1) " + texture, "ptr addrspace(2) " + sampler, where, "i1 true", offset,
                       "i1 true", "float 1.0", "float 0.0", "i32 0")
        part = k.do("extractelement <4 x float> %s, i64 0" % k.do("extractvalue { <4 x float>, i8 } %s, 0" % texel))
        k.store("%out", k.do("add i64 %s, %d" % (row, i)), part, "float")
    return k.text(before)


def returned():
    """a function of the module that gives back a matrix, as metal::matrix is one, a struct in the struct and the bytes that fill
    it up: nine floats, an integer and a float for each thread"""
    k = Kernel("pvr_returned_cs", BUFFERS, BUFFER_TEXTS)
    kind = "{ %\"struct.metal::matrix\", { i32, float }, [8 x i8] }"
    lines, last = [], "undef"
    for column in range(3):
        for row in range(3):
            v = "%%c%d%d" % (column, row)
            lines.append("  %s.x = fmul float %%x, %d.0" % (v, column * 3 + row + 1))
            lines.append("  %s = insertelement <3 x float> %s, float %s.x, i64 %d" % (v, "undef" if row == 0 else "%%c%d%d" % (column, row - 1), v, row))
        lines.append("  %%m%d = insertvalue %s %s, <3 x float> %%c%d2, 0, 0, %d" % (column, kind, last, column, column))
        last = "%%m%d" % column
    lines += ["  %%n = insertvalue %s %s, i32 %%i, 1, 0" % (kind, last), "  %nx = fneg float %x",
              "  %%all = insertvalue %s %%n, float %%nx, 1, 1" % kind, "  ret %s %%all" % kind]
    gid = k.do("zext i32 %gid to i64")
    got = k.do("tail call fastcc %s @pvr_turn(float %s, i32 %%gid)" % (kind, k.load("%in", gid, "float")))
    first = k.do("mul i64 %s, 11" % gid)
    for i in range(11):
        if i < 9:
            part, type = k.do("extractelement <3 x float> %s, i64 %d" % (k.do("extractvalue %s %s, 0, 0, %d" % (kind, got, i // 3)), i % 3)), "float"
        else:
            part, type = k.do("extractvalue %s %s, 1, %d" % (kind, got, i - 9)), ("i32", "float")[i - 9]
        k.store("%out", k.do("add i64 %s, %d" % (first, i)), part, type)
    return k.text('%%"struct.metal::matrix" = type { [3 x <3 x float>] }\ndefine internal fastcc %s @pvr_turn(float %%x, i32 %%i) noinline {\n%s\n}\n'
                  % (kind, "\n".join(lines)))


def module_bindings():
    """mm_tint_fs of mali-metal/shaders with its texture, its sampler and its buffer outside the function, as Metal's posters have theirs.
    The number of the viewport is added to its red: there is one, the first"""
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../mali-metal/shaders/mm_tint_fs.ll")) as f:
        text = f.read()
    kinds = {"t": ("ptr addrspace(1)", 7), "s": ("ptr addrspace(2)", 8), "tint": ("ptr addrspace(2)", 9)}
    head, body = text.split(") local_unnamed_addr {\n")
    head = head[:head.index(", ptr addrspace(1) %t, ")] + ", i32 %viewport"
    before, loads, named, notes = "", "", [], ""
    for i, (name, (kind, note)) in enumerate(kinds.items()):
        before += '%%"struct.%s" = type { %s }\n@%s = internal unnamed_addr addrspace(2) externally_initialized constant %%"struct.%s" undef, align 8\n' % (
            name, kind, name, name)
        loads += "  %%%s = load %s, ptr addrspace(2) @%s, align 8\n" % (name, kind, name)
        named.append("!%d" % (20 + i))
        notes += '!%d = !{!"air.global_binding", ptr addrspace(2) @%s, !%d}\n' % (20 + i, name, note)
        body = re.sub(r"^!%d = !{i32 \d+," % note, "!%d = !{i32 -1," % note, body, flags=re.M)
    body = body.replace("!5 = !{!6, !7, !8, !9}", '!5 = !{!6, !30}\n!30 = !{i32 1, !"air.viewport_array_index", !"air.arg_type_name", !"uint", !"air.arg_name", !"viewport"}')
    body = body.replace("  ret <4 x float> %o\n", """  %n = uitofp i32 %viewport to float
  %red = extractelement <4 x float> %o, i32 0
  %more = fadd float %red, %n
  %all = insertelement <4 x float> %o, float %more, i32 0
  ret <4 x float> %all
""")
    at = head.index("\ndeclare ")
    return head[:at] + "\n" + before + head[at:] + ") local_unnamed_addr {\n" + loads + body + "!air.global_bindings = !{%s}\n" % ", ".join(named) + notes


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    for name, make in (("more", more), ("slots", slots), ("levels", levels), ("depths", depths), ("tallies", tallies),
                       ("samplers", samplers), ("bicubic", bicubic), ("returned", returned)):
        with open("%s/pvr_%s_cs.ll" % (sys.argv[1], name), "w") as f:
            f.write(make())
    with open("%s/pvr_module_mm_tint_fs.ll" % sys.argv[1], "w") as f:
        f.write(module_bindings())
