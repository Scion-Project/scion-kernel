#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/lga-split: every state of the table that commands cut after any write, any number of times and in any order, can leave.

Three splits (32 GiB, 40 GiB, --drop-ai) and restore, begun again from each state until no new one appears. In each the primary table is
whole and is Google's or one of the three; every command either refuses or ends at its own table; restore always gets back to the
saved table to the byte. A write cut inside its block, at any 512 bytes, leaves a whole primary table too, and restore works from there.
The table is read here by the rules of the UEFI specification and Linux's is_gpt_valid, without gpt.py. In memory only.
usage: lga_split_closure_test.py LGA_SPLIT_DIRECTORY
"""
import argparse
import os
import struct
import sys
import tempfile
import uuid
import zlib

sys.dont_write_bytecode = True
sys.path.insert(0, sys.argv[1])
import gpt          # noqa: E402
import layout       # noqa: E402
import phone        # noqa: E402
import split        # noqa: E402

BS, N = 4096, layout.STOCK_BLOCKS
AT = (*range(6), *range(N - 5, N))              # the blocks a state holds
OPS = {'split 32': (32, False), 'split 40': (40, False), 'split --drop-ai': (32, True), 'restore': None}


def need(ok, what):
    if not ok:
        sys.exit('lga_split_closure_test: ' + what)


def google():
    """Google's table on a 128 GB phone, both copies."""
    a = b''.join((uuid.uuid5(uuid.NAMESPACE_URL, 'type').bytes_le if n == 'bl_data' else layout.BASIC) +
                 uuid.uuid5(uuid.NAMESPACE_URL, n).bytes_le + struct.pack('<QQQ', s, e, 0) + n.encode('utf-16le').ljust(72, b'\0')
                 for n, s, e in layout.STOCK).ljust(4 * BS, b'\0')

    def head(my, other, array):
        h = struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, my, other, 6, N - 6, b'made-up disk 02.', array, 128, 128,
                        zlib.crc32(a))
        return (h[:16] + struct.pack('<I', zlib.crc32(h)) + h[20:]).ljust(BS, b'\0')
    array = [a[i:i + BS] for i in range(0, len(a), BS)]
    mbr = (bytes(450) + b'\xee' + bytes(59) + b'\x55\xaa').ljust(BS, b'\0')
    return (mbr, head(1, N - 1, 2), *array, *array, head(N - 1, 1, N - 5))


def primary(state):
    """The entries in use, or None when Linux would not take the table."""
    d = dict(zip(AT, state))
    b = d[1]
    magic, _, size, own, _, my, _, first, last, _, at, count, each, crc = struct.unpack_from('<8sIIIIQQQQ16sQIII', b)
    if magic != b'EFI PART' or not 92 <= size <= BS or my != 1 or each != 128 or not first <= last < N:
        return None
    if zlib.crc32(b[:16] + bytes(4) + b[20:size]) != own:
        return None
    a = b''.join(d.get(at + i, b'') for i in range((count * each + BS - 1) // BS))[:count * each]
    if len(a) != count * each or zlib.crc32(a) != crc:
        return None
    return tuple(a[i:i + each] for i in range(0, len(a), each) if any(a[i:i + 16]))


class Memory(phone.Place):
    disk, blocks = 'memory', N

    def __init__(self, state):
        self.state = state

    def ends(self):
        return b''.join(self.state)


def writes(op, state, where):
    """What split.py would write, or None when it refuses."""
    ios, drop = OPS[op] or (32, False)
    a = argparse.Namespace(ios=ios, drop_ai=drop)
    try:
        return split.ways(op.split()[0], a, Memory(state), where)[0].log
    except gpt.Refused:
        return None


def after(state, write, cut=BS):
    at, block = write
    i = AT.index(at)
    return (*state[:i], block[:cut] + state[i][cut:], *state[i + 1:])


def main():
    first = google()
    with tempfile.TemporaryDirectory() as where:
        files = {split.ENDS: b''.join(first), split.USER: bytes(split.FIRST * BS), split.USER8: bytes(2 * BS)}
        files[split.SUMS] = ''.join('%s  %s\n' % (phone.sha(b), n) for n, b in files.items()).encode()
        for n, b in files.items():
            split.put(os.path.join(where, n), b)
        end = {'restore': first}
        for op in list(OPS)[:3]:
            s = first
            for w in writes(op, first, where):
                s = after(s, w)
            end[op] = s
        whole = {primary(s) for s in end.values()}
        need(len(whole) == 4 and None not in whole, 'the four tables')
        seen, todo, torn = {first}, [first], set()
        for s in todo:                          # (grows while it is gone through)
            need(primary(s) in whole, 'a state without a whole primary table')
            for op in OPS:
                w = writes(op, s, where)
                if w is None:
                    need(op != 'restore' or s == first, 'restore refuses a table that is not the saved one')
                    need(op == 'restore' or s == end[op] or primary(s) not in (primary(first), primary(end[op])), op + ' does not go on')
                    continue
                t = s
                for x in w:
                    for cut in range(512, BS, 512):
                        torn.add(after(t, x, cut))
                    t = after(t, x)
                    if t not in seen:
                        seen.add(t)
                        todo.append(t)
                need(t == end[op], op + ' ends at another table')
        need(len(seen) > 300, 'too few states to be true: %d' % len(seen))
        for s in torn - seen:
            need(primary(s) in whole, 'a write cut inside its block leaves no whole primary table')
            w = writes('restore', s, where)
            need(w is not None, 'restore refuses after a write cut inside its block')
            for x in w:
                s = after(s, x)
            need(s == first, 'restore after a write cut inside its block is not the saved table')
    print('lga_split_closure_test: %d states, and %d with a block cut inside: a whole table in each, and every way on ends right' %
          (len(seen), len(torn - seen)))


main()
