#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""The shaders of pvr-driver-test.sh's pictures with several samples a pixel (driver_test_four.c), in AIR.
usage: pvr-metal/tests/air/four.py TO        (TO/pvr_four_vs.ll, and pvr_four_fs.ll, _number_, _mask_, _inside_)"""
import sys

from links import FOOT
from make import HEAD

# constant data of one kind: the argument, its place among the arguments, the buffer
DATA = 'i32 %d, !"air.buffer", !"air.location_index", i32 %d, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 %d, !"air.arg_type_align_size", i32 %d, !"air.arg_type_name", !"%s", !"air.arg_name", !"%s"'
POINTER = "ptr addrspace(2) nocapture noundef readonly %%%s"
PLACE = 'i32 %d, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"place"'
INSIDE = '!"generated(6insidef)"'
COLOR = '!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"'


def function(name, stage, result, arguments, lines, gives, takes):
    """a function whose result is what `gives` tells about, one after the other"""
    first = 10 + len(gives)
    return (HEAD % name + "define %s @%s(%s) local_unnamed_addr {\n" % (result, name, ", ".join(arguments)) + "\n".join("  " + line for line in lines) + "\n}\n" +
            FOOT % (stage, name, ", ".join("!%d" % (10 + i) for i in range(len(gives))), ", ".join("!%d" % (first + i) for i in range(len(takes)))) +
            "\n".join("!%d = !{%s}" % (10 + i, text) for i, text in enumerate(gives + takes)) + "\n")


def vertex():
    """corner k of a list: across, up, deep, and a value for the fragments"""
    result = "<{ <4 x float>, float }>"
    return function("pvr_four_vs", "vertex", result, ["i32 noundef %k", POINTER % "corners"],
                    ["%wide = zext i32 %k to i64", "%at = getelementptr inbounds <4 x float>, ptr addrspace(2) %corners, i64 %wide",
                     "%corner = load <4 x float>, ptr addrspace(2) %at, align 16", "%place = insertelement <4 x float> %corner, float 1.0, i64 3",
                     "%value = extractelement <4 x float> %corner, i64 3", "%some = insertvalue " + result + " undef, <4 x float> %place, 0",
                     "%all = insertvalue " + result + " %some, float %value, 1", "ret " + result + " %all"],
                    ['!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"place"',
                     '!"air.vertex_output", ' + INSIDE + ', !"air.arg_type_name", !"float", !"air.arg_name", !"inside"'],
                    ['i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"k"', DATA % (1, 0, 16, 16, "float4", "corners")])


def plain(name="pvr_four_fs", more=(), scale=None, arguments=(), takes=()):
    """a colour as it is given, or so much of it"""
    lines = ["%tint = load <4 x float>, ptr addrspace(2) %color, align 16", *more]
    if scale is not None:
        lines += ["%one = insertelement <4 x float> undef, float " + scale + ", i64 0",
                  "%four = shufflevector <4 x float> %one, <4 x float> undef, <4 x i32> zeroinitializer", "%out = fmul <4 x float> %tint, %four"]
    return function(name, "fragment", "<4 x float>", ["<4 x float> %place", POINTER % "color", *arguments],
                    lines + ["ret <4 x float> " + ("%tint" if scale is None else "%out")], [COLOR], [PLACE % 0, DATA % (1, 0, 16, 16, "float4", "color"), *takes])


def number():
    """a quarter of it for the first sample, two for the second, and so on"""
    return plain("pvr_four_number_fs", ["%next = add i32 %id, 1", "%parts = uitofp i32 %next to float", "%part = fmul float %parts, 2.5e-01"], "%part",
                 ["i32 noundef %id"], ['i32 2, !"air.sample_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"id"'])


def inside():
    """nothing of it where the value is below zero: outside of the triangle"""
    return plain("pvr_four_inside_fs", ["%out_of = fcmp olt float %inside, 0.0", "%part = select i1 %out_of, float 0.0, float 1.0"], "%part", ["float %inside"],
                 ['i32 2, !"air.fragment_input", ' + INSIDE + ', !"air.centroid", !"air.perspective", !"air.arg_type_name", !"float", !"air.arg_name", !"inside"'])


def mask():
    """the samples it is told to give"""
    result = "<{ <4 x float>, i32 }>"
    return function("pvr_four_mask_fs", "fragment", result, ["<4 x float> %place", POINTER % "color", POINTER % "samples"],
                    ["%tint = load <4 x float>, ptr addrspace(2) %color, align 16", "%which = load i32, ptr addrspace(2) %samples, align 4",
                     "%some = insertvalue " + result + " undef, <4 x float> %tint, 0", "%all = insertvalue " + result + " %some, i32 %which, 1", "ret " + result + " %all"],
                    [COLOR, '!"air.sample_mask", !"air.arg_type_name", !"uint", !"air.arg_name", !"samples"'],
                    [PLACE % 0, DATA % (1, 0, 16, 16, "float4", "color"), DATA % (2, 1, 4, 4, "uint", "samples")])


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    for file, text in ("vs", vertex()), ("fs", plain()), ("number_fs", number()), ("inside_fs", inside()), ("mask_fs", mask()):
        with open("%s/pvr_four_%s.ll" % (sys.argv[1], file), "w") as f:
            f.write(text)
