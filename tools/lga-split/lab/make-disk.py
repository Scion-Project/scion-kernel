#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""usage: make-disk.py OUT full|GIB TABLE: a sparse image with a partition table like the Pixel 10's LUN 0 (README.md)."""
import struct
import sys
import uuid
import zlib

BS, FIRST = 4096, 6
PHONE = 31147008                # blocks of LUN 0 on a 128 GB phone (Anders Madsen, ios-on-pixel-10, GOAL.md)
out, size, table = sys.argv[1:]
rows = [(name, int(n) // BS) for name, n in (line.split() for line in open(table) if line.strip())]
if size != 'full':              # a small disk: the biggest partitions nothing here looks into are cut down
    rows = [(n, 131072 if n == 'userdata_exp.ai' else int(size) << 18 if n == 'userdata' else 64 if s > 65536 else s) for n, s in rows]
entries, at = b'', FIRST
for name, blocks in rows:
    if name == 'userdata' and size == 'full':
        blocks = PHONE - 5 - at
    entries += (uuid.UUID('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7').bytes_le + uuid.uuid5(uuid.NAMESPACE_URL, name).bytes_le +
                struct.pack('<QQQ', at, at + blocks - 1, 0) + name.encode('utf-16le').ljust(72, b'\0'))
    at += blocks
total, array = at + 5, entries.ljust(4 * BS, b'\0')


def header(my, alt, where, rest):
    h = struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, my, alt, FIRST, at - 1, b'made-up disk 01.', where, 128, 128,
                    zlib.crc32(array))
    return (h[:16] + struct.pack('<I', zlib.crc32(h)) + h[20:] + rest).ljust(BS, b'\0')


with open(out, 'wb') as f:
    f.truncate(total * BS)
    f.write(bytes(446) + struct.pack('<8B2I', 0, 0, 2, 0, 0xee, 255, 255, 255, 1, total - 1) + bytes(48) + b'\x55\xaa' + bytes(BS - 512))
    f.write(header(1, total - 1, 2, b'') + array)
    f.seek(at * BS)
    f.write(array + header(total - 1, 1, at, array[92:BS]))
print(total, 'blocks')
