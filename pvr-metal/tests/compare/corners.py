#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Vertex functions for the fragment functions of a Metal library: a strip of four corners whose outputs are what the fragment
function reads, by name and type, with numbers from 0 to 1 over the picture. For reference.m, on the test machine only.
usage: corners.py LIBRARY TO.metal TO.list      (llvm-dis and opt in PATH. A line of the list: a fragment function, its vertex
                                                 function, the formats of what it draws to, "depth"
                                                 where it gives one, and rows of switches)"""
import os
import re
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # python3 -I leaves it out
import switches  # noqa: E402

FAT, AIR = b"\xca\xfe\xba\xbe", 0x01000017
HALVES = {"": 25, "2": 65, "3": 115, "4": 115}   # MTLPixelFormatR16Float, RG16Float, RGBA16Float: no more than a function gives
WHOLE = 123                                   # MTLPixelFormatRGBA32Uint
ROWS = 24                                     # so many of its thousands of ways to draw
TARGETS = 4                                   # of as many as a pixel can have here (MM_MAX_COLORS)
NUMBER = re.compile(r"^(float|half|int|uint|short|ushort|char|uchar|bool)([234]?)$")


def air_slice(data):
    """a library for one kind of GPU, out of one for several (tools/mesa/air/air_metallib.c has the layout, of all of this)"""
    if data[:4] != FAT:
        return data
    for i in range(struct.unpack_from(">I", data, 4)[0]):
        kind, _, at, size, _ = struct.unpack_from(">5I", data, 8 + 20 * i)
        if kind == AIR:
            return data[at:at + size]
    return b""


def fragments(data):
    """name and bitcode of each"""
    listed, _, _, _, _, _, code, _ = struct.unpack_from("<8Q", data, 24)
    at = listed + 4
    for _ in range(struct.unpack_from("<I", data, listed)[0]):
        end, tags = at + struct.unpack_from("<I", data, at)[0], {}
        at += 4
        while data[at:at + 4] != b"ENDT":
            size = struct.unpack_from("<H", data, at + 4)[0]
            tags[data[at:at + 4]] = data[at + 6:at + 6 + size]
            at += 6 + size
        at = end
        if tags.get(b"TYPE") == b"\x01":
            start = code + struct.unpack("<3Q", tags[b"OFFT"])[2]
            yield tags[b"NAME"].rstrip(b"\0").decode(), data[start:start + struct.unpack("<Q", tags[b"MDSZ"])[0]]


def nodes(text):
    """what the module says of its interface: a list of strings and numbers for each that is of an input or a target"""
    for line in text.splitlines():
        if line.startswith("!") and ('!"air.fragment_input"' in line or '!"air.render_target"' in line):
            yield re.findall(r'!"([^"]*)"|\b(?:i32|ptr addrspace\(2\)) ([^,}]+)', line), line


def after(words, key):
    return words[words.index(key) + 1] if key in words else None


def interface(text):
    """(type, name, attribute) of each input; the formats of the targets. None: something that a vertex function cannot write"""
    inputs, targets = {}, {}
    for found, _ in nodes(text):
        words = [a or b for a, b in found]
        kind = after(words, "air.arg_type_name")
        if "air.render_target" in words:
            where = after(words, "air.render_target")
            number = NUMBER.match(kind or "")
            if number is None:
                return None
            for i in [int(where)] if where.isdigit() else range(TARGETS):    # a function constant can say which
                targets.setdefault(i, []).append(HALVES[number.group(2)] if number.group(1) in ("float", "half") else WHOLE)
            continue
        said, name = after(words, "air.fragment_input"), after(words, "air.arg_name")
        if not NUMBER.match(kind or "") or name is None:
            return None
        user = re.match(r"user\((\w+)\)", said)
        inputs.setdefault(user.group(1) if user else name, (kind, name if not user else "u_" + user.group(1), " [[user(%s)]]" % user.group(1) if user else ""))
    if not targets or max(targets) >= TARGETS:
        return None
    return list(inputs.values()), [min(targets.get(i, [HALVES["4"]])) for i in range(max(targets) + 1)]


def value(kind, which):
    """across the picture, for each part in another direction"""
    base, parts = NUMBER.match(kind).groups()
    if base not in ("float", "half"):
        return "%s(%d)" % (kind, which % 3)
    ways = ["x", "y", "1 - x", "0.5 * (x + y)"]
    return "%s(%s)" % (kind, ", ".join(ways[(which + i) % 4] for i in range(int(parts or 1))))


def corner(n, inputs):
    """about the places reference_corner() has in reference_inputs.m"""
    lines = ["struct Out%d { float4 corner_place [[position]];" % n]
    lines += ["  %s%s %s%s;" % ("" if t.startswith(("float", "half")) else "[[flat]] ", t, name, user) for t, name, user in inputs]
    lines += ["};", "vertex Out%d corner%d(uint i [[vertex_id]]) {" % (n, n), "  const float x = i & 1, y = i >> 1;", "  Out%d o;" % n,
              # Crooked numbers, so that no pixel looks at the place exactly between two texels
              "  o.corner_place = float4(x * 1.813f - 0.907f, 0.889f - y * 1.787f, 0.25f, 1);"]
    lines += ["  o.%s = %s;" % (name, value(t, k)) for k, (t, name, _) in enumerate(inputs)]
    return "\n".join(lines + ["  return o;", "}", ""])


def main(library, metal, listed):
    with open(library, "rb") as f:
        data = air_slice(f.read())
    with open(metal, "w") as source, open(listed, "w") as names:
        source.write("#include <metal_stdlib>\nusing namespace metal;\n")
        for n, (name, code) in enumerate(fragments(data)):
            text = subprocess.run(["llvm-dis", "-", "-o", "-"], input=code, capture_output=True).stdout.decode(errors="replace")
            said = interface(text)
            if said is None:
                print("- %s: its inputs or targets are not for a vertex function of this kind" % name)
                continue
            source.write(corner(n, said[0]))
            words = [name, "corner%d" % n] + list(map(str, said[1])) + ["depth"] * ('!"air.depth"' in text)
            names.write(" ".join(words + switches.rows(text, name, ROWS, 40 * ROWS, n)) + "\n")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
