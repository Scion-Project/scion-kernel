#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Kernels in AIR for pvr-nir-test.sh and pvr-driver-test.sh whose buffers and textures come in an argument buffer or are chosen
while the shader runs, as make.py's: written here, after the shape of what Apple's compiler writes.
usage: pvr-metal/tests/air/sets.py TO        (TO/pvr_sets_cs.ll, pvr_unnamed_sets_cs.ll, pvr_arrays_cs.ll, pvr_set_tint_fs.ll,
       pvr_last_texture_cs.ll, pvr_past_texture_cs.ll)"""
import sys

from make import HEAD, OUT, TEXTURE, WHERE, Kernel

THERE = "ptr addrspace(1)"
SET = '''%"struct.metal::texture2d" = type { ptr addrspace(1) }
%"struct.metal::sampler" = type { ptr addrspace(2) }
%"struct.metal::array" = type { [2 x %"struct.metal::texture2d"] }
%struct.Inner = type { %"struct.metal::texture2d", float, [4 x i8] }
%struct.Set = type { ptr addrspace(2), float, %"struct.metal::array", %"struct.metal::sampler", %struct.Inner, i32 }
'''
# seven to a member: where it is, how large one is, how many there are (0: no array), its type, its name; nine to a struct
MEMBERS = '''!30 = !{i32 0, i32 8, i32 0, !"uint", !"numbers", !"air.indirect_argument", !31, i32 8, i32 4, i32 0, !"float", !"add", !"air.indirect_argument", !32, i32 16, i32 8, i32 2, !"texture2d<float, sample>", !"looks", !"air.indirect_argument", !33, i32 32, i32 8, i32 0, !"sampler", !"s", !"air.indirect_argument", !34, !"air.struct_type_info", !35, i32 40, i32 16, i32 0, !"Inner", !"inner", !"air.indirect_argument", i32 5, i32 56, i32 4, i32 0, !"uint", !"step", !"air.indirect_argument", !38}
!31 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"numbers"}
!32 = !{i32 1, !"air.indirect_constant", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"float", !"air.arg_name", !"add"}
!33 = !{i32 2, !"air.texture", !"air.location_index", i32 2, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"looks"}
!34 = !{i32 3, !"air.sampler", !"air.location_index", i32 4, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!35 = !{i32 0, i32 8, i32 0, !"texture2d<float, sample>", !"t", !"air.indirect_argument", !36, i32 8, i32 4, i32 0, !"float", !"scale", !"air.indirect_argument", !37}
!36 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!37 = !{i32 1, !"air.indirect_constant", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"float", !"air.arg_name", !"scale"}
!38 = !{i32 5, !"air.indirect_constant", !"air.location_index", i32 7, i32 1, !"air.arg_type_name", !"uint", !"air.arg_name", !"step"}
'''


def first(k, texel):
    return k.do("extractelement <4 x float> %s, i64 0" % k.do("extractvalue { <4 x float>, i8 } %s, 0" % texel))


def place(k):
    """the texel of an image 32 wide that a thread is for: as whole numbers, and its middle as part of 32 x 16"""
    x, y = k.do("and i32 %gid, 31"), k.do("lshr i32 %gid, 5")
    at = k.do("insertelement <2 x i32> %s, i32 %s, i64 1" % (k.do("insertelement <2 x i32> undef, i32 %s, i64 0" % x), y))
    middle = k.do("fadd <2 x float> %s, <float 5.0e-01, float 5.0e-01>" % k.do("uitofp <2 x i32> %s to <2 x float>" % at))
    return at, k.do("fmul <2 x float> %s, <float 3.125e-02, float 6.25e-02>" % middle)


def sample(k, texture, sampler, at):
    return first(k, k.call("{ <4 x float>, i8 }", "air.sample_texture_2d.v4f32", THERE + " " + texture, "ptr addrspace(2) " + sampler, "<2 x float> " + at,
                           "i1 true", "<2 x i32> zeroinitializer", "i1 true", "float 0.0", "float 0.0", "i32 0"))


def read(k, texture, at):
    return first(k, k.call("{ <4 x float>, i8 }", "air.read_texture_2d.v4f32", THERE + " " + texture, "<2 x i32> " + at, "i32 0", "i32 0"))


def sets(name, type):
    """a set with a buffer, numbers, two textures in a row, a sampler and a struct in it. Six results a thread: a texel of the one of
    the two its number names, of one or the other by `select`, of one the branch it took had, that one's width, two numbers of the
    set worked out, and another one"""
    k = Kernel(name, "ptr addrspace(1) %out, ptr addrspace(2) %set, i32 %gid", [
        OUT % (0, 0, 0), 'i32 1, !"air.indirect_buffer", !"air.buffer_size", i32 64, !"air.location_index", i32 1, i32 1, !"air.read", '
        '!"air.address_space", i32 2, !"air.struct_type_info", !30, !"air.arg_type_size", i32 64, !"air.arg_type_align_size", i32 8, '
        '!"air.arg_type_name", !"%s", !"air.arg_name", !"set"' % type, WHERE % (2, "uint")])

    def member(*way):
        return k.do("getelementptr inbounds %%struct.Set, ptr addrspace(2) %%set, i64 0, %s" % ", ".join(way))

    def pointer(space, *way):
        return k.do("load ptr addrspace(%d), ptr addrspace(2) %s, align 8" % (space, member(*way)))
    wide = k.do("zext i32 %gid to i64")
    numbers = pointer(2, "i32 0")
    number = k.do("load i32, ptr addrspace(2) %s, align 4" % k.do("getelementptr inbounds i32, ptr addrspace(2) %s, i64 %s" % (numbers, wide)))
    at, middle = place(k)
    sampler = pointer(2, "i32 3", "i32 0")
    results = [read(k, pointer(1, "i32 2", "i32 0", "i64 " + k.do("zext i32 %s to i64" % k.do("and i32 %s, 1" % number)), "i32 0"), at)]
    # as iOS 27's compiler has it where it chooses: the textures are loaded as whole numbers, and the one chosen is a pointer again
    inner = pointer(1, "i32 4", "i32 0", "i32 0")
    either = [k.do("load i64, ptr addrspace(2) %s, align 8" % member(*way)) for way in (("i32 4", "i32 0", "i32 0"), ("i32 2", "i32 0", "i64 1", "i32 0"))]
    bit = k.do("icmp ne i32 %s, 0" % k.do("and i32 %s, 2" % number))
    chosen = k.do("select i1 %s, i64 %s, i64 %s" % (bit, *either))
    results.append(sample(k, k.do("inttoptr i64 %s to ptr addrspace(1)" % chosen), sampler, middle))
    first_look = pointer(1, "i32 2", "i32 0", "i64 0", "i32 0")
    bit = k.do("icmp ne i32 %s, 0" % k.do("and i32 %s, 4" % number))
    k.lines.append("  br i1 %s, label %%then, label %%else\nthen:\n  br label %%after\nelse:\n  br label %%after\nafter:" % bit)
    came = k.do("phi ptr addrspace(1) [ %s, %%then ], [ %s, %%else ]" % (inner, first_look))
    results.append(read(k, came, at))
    results.append(k.do("uitofp i32 %s to float" % k.call("i32", "air.get_width_texture_2d", THERE + " " + came, "i32 0")))
    add, scale = (k.do("load float, ptr addrspace(2) %s, align 4" % member(*way)) for way in (("i32 1",), ("i32 4", "i32 1")))
    results.append(k.do("fadd float %s, %s" % (k.do("fmul float %s, %s" % (k.do("uitofp i32 %gid to float"), scale)), add)))
    results.append(k.do("uitofp i32 %s to float" % k.do("load i32, ptr addrspace(2) %s, align 4" % member("i32 5"))))
    row = k.do("mul i64 %s, %d" % (wide, len(results)))
    for i, r in enumerate(results):
        k.store("%out", k.do("add i64 %s, %d" % (row, i)), r, "float")
    return k.text(SET) + MEMBERS


def arrays():
    """three textures and two samplers given by value; each thread looks at the one its number names through the one it names"""
    given = '%s byval([%d x %s]) align 8 %%%s'
    several = 'i32 %d, !"air.%s", !"air.location_index", i32 %d, i32 %d, %s!"air.arg_type_name", !"array<%s, %d>", !"air.arg_name", !"%s"'
    k = Kernel("pvr_arrays_cs", ", ".join(("ptr addrspace(1) %out, ptr addrspace(1) %in", given % ("ptr", 3, "ptr addrspace(1)", "looks"),
                                           given % ("ptr", 2, "ptr addrspace(2)", "ways"), "i32 %gid")),
               [OUT % (0, 0, 0), OUT % (1, 1, 1), several % (2, "texture", 1, 3, '!"air.sample", ', "texture2d<float, sample>", 3, "looks"),
                several % (3, "sampler", 1, 2, "", "sampler", 2, "ways"), WHERE % (4, "uint")])
    wide = k.do("zext i32 %gid to i64")
    number = k.load("%in", wide)

    def one(name, many, space, which):
        p = k.do("getelementptr inbounds [%d x ptr addrspace(%d)], ptr %%%s, i64 0, i64 %s" % (many, space, name, which))
        return k.do("load ptr addrspace(%d), ptr %s, align 8" % (space, p))
    at, middle = place(k)
    texture = one("looks", 3, 1, k.do("zext i32 %s to i64" % k.do("and i32 %s, 3" % number)))
    sampler = one("ways", 2, 2, k.do("zext i32 %s to i64" % k.do("lshr i32 %s, 2" % number)))
    between = k.do("fadd <2 x float> %s, <float 7.8125e-03, float 0.0>" % middle)
    row = k.do("shl i64 %s, 1" % wide)
    k.store("%out", row, sample(k, texture, sampler, between), "float")
    k.store("%out", k.do("add i64 %s, 1" % row), sample(k, one("looks", 3, 1, "2"), one("ways", 2, 2, "1"), between), "float")
    return k.text()


# mali-metal/shaders/mm_tint_fs.ll with everything it has in a set: a texture, a sampler, and where the tint is
TINT_FS = HEAD % "pvr_set_tint_fs" + '''
%"struct.metal::texture2d" = type { ptr addrspace(1) }
%"struct.metal::sampler" = type { ptr addrspace(2) }
%struct.Tint = type { <4 x float>, %"struct.metal::texture2d", %"struct.metal::sampler", ptr addrspace(2), [8 x i8] }
declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)

define <4 x float> @pvr_set_tint_fs(<2 x float> %uv, ptr addrspace(2) %set) local_unnamed_addr {
  %tp = getelementptr inbounds %struct.Tint, ptr addrspace(2) %set, i64 0, i32 1
  %t = load ptr addrspace(1), ptr addrspace(2) %tp, align 8
  %sp = getelementptr inbounds %struct.Tint, ptr addrspace(2) %set, i64 0, i32 2
  %s = load ptr addrspace(2), ptr addrspace(2) %sp, align 8
  %kp = getelementptr inbounds %struct.Tint, ptr addrspace(2) %set, i64 0, i32 3
  %ka = load ptr addrspace(2), ptr addrspace(2) %kp, align 8
  %r = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %s, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  %k = load <4 x float>, ptr addrspace(2) %ka, align 16
  %o = fmul <4 x float> %v, %k
  ret <4 x float> %o
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!2}
!0 = !{i32 2, i32 8, i32 0}
!1 = !{!"Metal", i32 4, i32 0, i32 0}
!2 = !{ptr @pvr_set_tint_fs, !3, !5}
!3 = !{!4}
!4 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!5 = !{!6, !7}
!6 = !{i32 0, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!7 = !{i32 1, !"air.indirect_buffer", !"air.buffer_size", i32 48, !"air.location_index", i32 3, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !8, !"air.arg_type_size", i32 48, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"Tint", !"air.arg_name", !"set"}
!8 = !{i32 0, i32 16, i32 0, !"float4", !"unused", !"air.indirect_argument", !12, i32 16, i32 8, i32 0, !"texture2d<float, sample>", !"t", !"air.indirect_argument", !9, i32 24, i32 8, i32 0, !"sampler", !"s", !"air.indirect_argument", !10, i32 32, i32 8, i32 0, !"float4", !"tint", !"air.indirect_argument", !11}
!9 = !{i32 1, !"air.texture", !"air.location_index", i32 1, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!10 = !{i32 2, !"air.sampler", !"air.location_index", i32 2, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!11 = !{i32 3, !"air.buffer", !"air.location_index", i32 3, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}
!12 = !{i32 0, !"air.indirect_constant", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"unused"}
'''


def one_texture(name, index):
    """a kernel that reads one texture, and that is INDEX: the last a device has, or the one behind it"""
    k = Kernel(name, "ptr addrspace(1) %out, ptr addrspace(1) %t, i32 %gid",
               [OUT % (0, 0, 0), TEXTURE % (1, index, "read", "texture2d<float, read>", index), WHERE % (2, "uint")])
    k.store("%out", k.do("zext i32 %gid to i64"), read(k, "%t", place(k)[0]), "float")
    return k.text()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    # in the second one the metadata names a type the module has under another name
    for name, text in (("sets", sets("pvr_sets_cs", "Set")), ("unnamed_sets", sets("pvr_unnamed_sets_cs", "Kit")), ("arrays", arrays()),
                       ("last_texture", one_texture("pvr_last_texture_cs", 31)), ("past_texture", one_texture("pvr_past_texture_cs", 32))):
        with open("%s/pvr_%s_cs.ll" % (sys.argv[1], name), "w") as f:
            f.write(text)
    with open("%s/pvr_set_tint_fs.ll" % sys.argv[1], "w") as f:
        f.write(TINT_FS)
