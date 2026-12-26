#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""How far the pictures of pvr-compositor are apart.
usage: pvr-metal/tests/compositor/look.py FOLDER SCENE...     (FOLDER/SCENE.apple and FOLDER/SCENE.ours)
A line for each: how many pixels are the same, 1 or 2 of 255 apart, 3 to 8, and more, and where the worst one is. FOLDER/SCENE.png has
Apple's picture, ours, and what is between them eight times as strong. The end is 1 if a scene has more than ALLOWED pixels over 8."""
import os
import struct
import sys
import zlib

SIDE = 512
# Nobody's fault. rasterized: one texel where two borders meet, a few of 255 off and twice as large. glass, glassfull, images and
# sdfhighlight: steep refraction and edges of texels, where a colour changes completely from one pixel to the next and the last bits of a
# place decide which. tilted: an edge is a strip of triangles one pixel wide, and how soft it is comes from a slope (fwidth) between a
# pixel of the strip and one beside it. Apple's GPU shades such small triangles together, so the one beside it is the next triangle's;
# here, as Metal says it, it is the same triangle's, carried on beyond its edge.
ALLOWED = {"glass": 600, "glassfull": 100, "images": 300, "rasterized": 10, "sdfhighlight": 10, "tilted": 250}


def png(path, rows, width):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    head = struct.pack(">IIBBBBB", width, len(rows), 8, 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + chunk(b"IDAT", zlib.compress(b"".join(b"\0" + r for r in rows))) + chunk(b"IEND", b""))


def turned(row):
    """blue, green, red, alpha to red, green, blue"""
    out = bytearray(len(row) // 4 * 3)
    out[0::3], out[1::3], out[2::3] = row[2::4], row[1::4], row[0::4]
    return bytes(out)


def apart(a, b):
    """for each pixel the most any of its four parts is off by"""
    parts = [abs(x - y) for x, y in zip(a, b)]
    return [max(parts[i:i + 4]) for i in range(0, len(parts), 4)]


def look(folder, scene):
    pictures = []
    for who in ("apple", "ours"):
        try:
            with open(os.path.join(folder, scene + "." + who), "rb") as f:
                pictures.append(f.read())
        except OSError:
            pictures.append(b"")
        if len(pictures[-1]) != SIDE * SIDE * 4:
            print("%-13s no picture of %s" % (scene, who))
            return False
    a, b = pictures
    far = apart(a, b)
    worst = max(range(len(far)), key=far.__getitem__)
    count = [sum(low <= p <= high for p in far) for low, high in ((0, 0), (1, 2), (3, 8), (9, 255))]
    print("%-13s same %6d  1-2 %6d  3-8 %6d  more %6d  most %3d at %d,%d: %s, not %s"
          % (scene, *count, far[worst], worst % SIDE, worst // SIDE, tuple(b[4 * worst:4 * worst + 4]), tuple(a[4 * worst:4 * worst + 4])))
    rows = []
    for y in range(SIDE):
        here = slice(y * SIDE * 4, (y + 1) * SIDE * 4)
        between = b"".join(bytes([min(255, p * 8)]) * 3 for p in far[y * SIDE:(y + 1) * SIDE])
        rows.append(turned(a[here]) + turned(b[here]) + between)
    png(os.path.join(folder, scene + ".png"), rows, 3 * SIDE)
    return count[3] <= ALLOWED.get(scene, 0)


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    sys.exit(0 if all([look(sys.argv[1], s) for s in sys.argv[2:]]) else 1)
