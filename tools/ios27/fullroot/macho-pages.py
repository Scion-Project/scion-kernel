#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""macho-pages.py FILE : the architectures of a Mach-O and the page size its code signature was made for, e.g. "arm64e 16384".
The Pixel's kernel has 16 KB pages: a signature by 4 KB pages (what the S9 needs) covers a mapped page in pieces its checks do not take."""
import struct, sys

def one(d, o):
    magic, cpu, sub, _, ncmds = struct.unpack_from('<5I', d, o)
    if magic != 0xfeedfacf or cpu != 0x0100000c:
        raise ValueError('not a 64-bit arm Mach-O')
    arch = 'arm64e' if sub & 0xffffff == 2 else 'arm64'
    p = o + 32
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<2I', d, p)
        if cmd == 0x1d:                                     # LC_CODE_SIGNATURE
            cs = o + struct.unpack_from('<I', d, p + 8)[0]
            m, _, n = struct.unpack_from('>3I', d, cs)
            if m != 0xfade0cc0:
                raise ValueError('its signature is no blob')
            for i in range(n):
                t, off = struct.unpack_from('>2I', d, cs + 12 + 8 * i)
                if t == 0:                                  # the code directory: pageSize is a log2 at byte 39
                    if struct.unpack_from('>I', d, cs + off)[0] != 0xfade0c02:
                        raise ValueError('no code directory')
                    return arch, 1 << d[cs + off + 39]
            raise ValueError('no code directory')
        if size < 8:
            raise ValueError('a load command of %d bytes' % size)
        p += size
    raise ValueError(arch + ', not signed')

def main():
    d = open(sys.argv[1], 'rb').read()
    try:
        if d[:4] == b'\xca\xfe\xba\xbe':
            offs = [struct.unpack_from('>5I', d, 8 + 20 * i)[2] for i in range(struct.unpack_from('>I', d, 4)[0])]
        else:
            offs = [0]
        got = [one(d, o) for o in offs]
        print('+'.join(a for a, _ in got), min(p for _, p in got))
    except (ValueError, struct.error, IndexError) as e:
        sys.exit(str(e))

if __name__ == '__main__':
    main()
