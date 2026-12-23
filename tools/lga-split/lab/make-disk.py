#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""usage: make-disk.py OUT full|GIB [AI]: a sparse image with a partition table like the Pixel 10's LUN 0 (README.md). AI: Google's
userdata_exp.ai.img out of the factory image (an Android sparse image, read from front to back), put into its partition."""
import os
import struct
import sys
import uuid
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import layout       # noqa: E402

BS, FIRST = 4096, 6
out, size, ai = (sys.argv[1:] + [None])[:3]
rows = [(name, last + 1 - first) for name, first, last in layout.STOCK]
if size != 'full':              # a small disk: the biggest partitions nothing here looks into are cut down
    rows = [(n, 131072 if n == 'userdata_exp.ai' else int(size) << 18 if n == 'userdata' else 64 if s > 65536 else s) for n, s in rows]
entries, at = b'', FIRST
for name, blocks in rows:
    entries += (uuid.UUID('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7').bytes_le + uuid.uuid5(uuid.NAMESPACE_URL, name).bytes_le +
                struct.pack('<QQQ', at, at + blocks - 1, 0) + name.encode('utf-16le').ljust(72, b'\0'))
    at += blocks
total, array = at + 5, entries.ljust(4 * BS, b'\0')


def header(my, alt, where, rest):
    h = struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, my, alt, FIRST, at - 1, b'made-up disk 01.', where, 128, 128,
                    zlib.crc32(array))
    return (h[:16] + struct.pack('<I', zlib.crc32(h)) + h[20:] + rest).ljust(BS, b'\0')


def unpack(s, f, start, blocks):
    """An Android sparse image (AOSP, system/core/libsparse/sparse_format.h) written out at block `start`."""
    magic, _, _, head, chunk, size, total, chunks, _ = struct.unpack('<IHHHHIIII', s.read(28))
    if (magic, head, chunk, size) != (0xed26ff3a, 28, 12, BS) or total > blocks:
        sys.exit('make-disk.py: not a sparse image of a partition of that size')
    at = 0
    for _ in range(chunks):
        kind, _, n, length = struct.unpack('<HHII', s.read(12))
        left = length - 12
        f.seek((start + at) * BS)
        if kind == 0xcac1:          # as it is
            while left:
                b = s.read(min(left, 1 << 22))
                f.write(b)
                left -= len(b)
        elif kind == 0xcac2:        # n blocks of these four bytes
            fill = s.read(4)
            if any(fill):
                f.write(fill * (n * BS // 4))
        elif kind == 0xcac4:        # a CRC, not a block
            s.read(4)
            continue
        elif kind != 0xcac3:        # n blocks nobody cares about
            sys.exit('make-disk.py: a piece of an unknown kind')
        at += n
    if at != total:
        sys.exit('make-disk.py: the image is not whole')


with open(out, 'wb') as f:
    f.truncate(total * BS)
    f.write(bytes(446) + struct.pack('<8B2I', 0, 0, 2, 0, 0xee, 255, 255, 255, 1, total - 1) + bytes(48) + b'\x55\xaa' + bytes(BS - 512))
    f.write(header(1, total - 1, 2, b'') + array)
    f.seek(at * BS)
    f.write(array + header(total - 1, 1, at, array[92:BS]))
    if ai:
        with open(ai, 'rb') as s:
            unpack(s, f, FIRST + sum(n for _, n in rows[:-2]), rows[-2][1])
print(total, 'blocks')
