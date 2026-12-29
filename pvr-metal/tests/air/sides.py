#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""A kernel in AIR for pvr-nir-test.sh that reads and writes texels of cubes by their numbers, as SceneKit's do that fill a cube:
written here, with nothing of Apple's in it but the names of its functions.
usage: pvr-metal/tests/air/sides.py TO        (TO/pvr_sides_cs.ll)"""
import sys

from make import OUT, TEXTURE, WHERE, Kernel

WORDS = 5               # of a thread in the second buffer: x, y, side, cube, level
HANDLE = "ptr addrspace(1) "


def sides():
    """three texels a thread go into the first buffer: of a cube, of it again with iOS 26's read sampler and 16-bit numbers, of an
    array of cubes. The first and the last are written to the same places of another cube and another array"""
    names = (("read", "texturecube<float, read>"), ("read", "texturecube_array<float, read>"),
             ("write", "texturecube<half, write>"), ("write", "texturecube_array<float, write>"))
    k = Kernel("pvr_sides_cs", "ptr addrspace(1) %out, ptr addrspace(1) %in, " + ", ".join(HANDLE + "%%t%d" % i for i in range(4)) + ", i32 %gid",
               [OUT % (0, 0, 0), OUT % (1, 1, 1)] + [TEXTURE % (2 + i, i, n[0], n[1], i) for i, n in enumerate(names)] + [WHERE % (6, "uint")])
    wide = k.do("zext i32 %gid to i64")
    first, row = k.do("mul i64 %s, %d" % (wide, WORDS)), k.do("mul i64 %s, 3" % wide)
    x, y, side, cube, level = (k.load("%in", k.do("add i64 %s, %d" % (first, i))) for i in range(WORDS))
    at = "undef"
    for i, v in enumerate((x, y)):
        at = k.do("insertelement <2 x i32> %s, i32 %s, i64 %d" % (at, v, i))
    short = ["<2 x i16> " + k.do("trunc <2 x i32> %s to <2 x i16>" % at)] + ["i16 " + k.do("trunc i32 %s to i16" % v) for v in (side, level)]
    at, side, cube, level = "<2 x i32> " + at, "i32 " + side, "i32 " + cube, "i32 " + level
    sampler = "ptr addrspace(2) " + k.call("ptr addrspace(2)", "air.get_read_sampler")
    looks = (("air.read_texture_cube.v4f32", "%t0", at, side, level), ("air.read_texture_cube.i16.v4f32", "%t0", sampler, *short),
             ("air.read_texture_cube_array.v4f32", "%t1", at, side, cube, level))
    texels = [k.do("extractvalue { <4 x float>, i8 } %s, 0" % k.call("{ <4 x float>, i8 }", op, HANDLE + t, *rest, "i32 1")) for op, t, *rest in looks]
    for i, texel in enumerate(texels):
        k.store("%out", k.do("add i64 %s, %d" % (row, i)), k.do("extractelement <4 x float> %s, i64 0" % texel), "float")
    half = "<4 x half> " + k.do("fptrunc <4 x float> %s to <4 x half>" % texels[0])
    k.call("void", "air.write_texture_cube.v4f16", HANDLE + "%t2", at, side, half, level, "i32 2")
    k.call("void", "air.write_texture_cube_array.v4f32", HANDLE + "%t3", at, side, cube, "<4 x float> " + texels[2], level, "i32 2")
    return k.text()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1] + "/pvr_sides_cs.ll", "w") as f:
        f.write(sides())
