# SPDX-License-Identifier: MIT-0
"""A GUID partition table on 4096-byte blocks: read with every check, and changed so that it is whole after each write.

Layout and checks: UEFI specification 2.10, chapter 5.3. The way a table is changed is this file's own: a flash writes one
4 KB block whole or not at all, but a table is an array of several blocks and a header whose CRC covers them, so writing them
in place leaves a moment with no valid primary table. Linux then finds no partitions at all unless it was started with "gpt"
(block/partitions/efi.c, find_valid_gpt). So the array goes to a place the current header does not cover, and one write of the
header moves from the old table to the new one.
"""
import struct
import zlib

BS = 4096
ENTRY = 128
ARRAY = 2               # the array's usual first block, right after the header
FULL = 128              # entries of the usual table: four blocks
HALF = 64               # entries of the table in between: two blocks, so that two arrays fit in the four
HEADER = struct.Struct('<8sIIIIQQQQ16sQIII')


class Refused(Exception):
    """Something is not as this tool knows it: nothing is written."""


def crc(b):
    return zlib.crc32(b) & 0xffffffff


def blocks_of(count):
    return (count * ENTRY + BS - 1) // BS


class Disk:
    """Whole blocks of an image or a device."""

    def __init__(self, f, blocks):
        self.f, self.blocks = f, blocks

    def read(self, lba, n=1):
        self.f.seek(lba * BS)
        b = self.f.read(n * BS)
        if len(b) != n * BS:
            raise Refused('block %d cannot be read' % lba)
        return b

    def write(self, lba, block):
        assert len(block) == BS
        self.f.seek(lba * BS)
        self.f.write(block)


class Copy:
    """A disk of which only the first blocks and the last five are known; its writes stay in memory, and in `log`."""
    HEAD, TAIL = 6, 5

    def __init__(self, blocks, ends):
        if len(ends) != (self.HEAD + self.TAIL) * BS or blocks < self.HEAD + self.TAIL:
            raise Refused('these are not the two ends of a disk')
        self.blocks, self.log = blocks, []
        self.at = [*range(self.HEAD), *range(blocks - self.TAIL, blocks)]
        self.b = {lba: ends[i * BS:(i + 1) * BS] for i, lba in enumerate(self.at)}

    def read(self, lba, n=1):
        if any(i not in self.b for i in range(lba, lba + n)):
            raise Refused('block %d is not one of the table\'s' % lba)
        return b''.join(self.b[i] for i in range(lba, lba + n))

    def write(self, lba, block):
        self.read(lba)
        self.b[lba] = block
        self.log.append((lba, block))

    def ends(self):
        return b''.join(self.b[i] for i in self.at)


class Header:
    def __init__(self, block):
        f = HEADER.unpack_from(block)
        self.magic, self.rev, self.size, self.crc, self.zero, self.my, self.alt, self.first, self.last, self.guid, \
            self.array, self.count, self.esize, self.arraycrc = f
        self.rest = block[92:]

    def pack(self):
        h = HEADER.pack(self.magic, self.rev, self.size, 0, self.zero, self.my, self.alt, self.first, self.last, self.guid,
                        self.array, self.count, self.esize, self.arraycrc)
        h = h[:16] + struct.pack('<I', crc(h)) + h[20:]
        return h + self.rest


def read_copy(disk, lba):
    """The header at lba and its array, or None when either is not whole."""
    b = disk.read(lba)
    if b[:8] != b'EFI PART':
        return None
    h = Header(b)
    if h.rev != 0x10000 or h.size != 92 or h.zero != 0 or h.esize != ENTRY or not 1 <= h.count <= FULL or h.my != lba:
        return None
    if crc(b[:16] + bytes(4) + b[20:92]) != h.crc or h.array < 2 or h.array + blocks_of(h.count) > disk.blocks:
        return None
    a = disk.read(h.array, blocks_of(h.count))[:h.count * ENTRY]
    return (h, a) if crc(a) == h.arraycrc else None


class Part:
    def __init__(self, raw):
        self.raw = bytes(raw)
        self.type, self.guid = self.raw[:16], self.raw[16:32]
        self.start, self.end, self.attr = struct.unpack_from('<QQQ', self.raw, 32)
        self.name = self.raw[56:].decode('utf-16le', 'replace').split('\0')[0]

    @property
    def blocks(self):
        return self.end - self.start + 1

    def but(self, **k):
        """This entry with some fields changed; every other byte as it was."""
        r = bytearray(self.raw)
        for name, v in k.items():
            if name in ('start', 'end'):
                struct.pack_into('<Q', r, 32 if name == 'start' else 40, v)
            elif name == 'name':
                r[56:] = v.encode('utf-16le').ljust(72, b'\0')
            elif name in ('type', 'guid'):
                at = 0 if name == 'type' else 16
                r[at:at + 16] = v
            else:
                raise KeyError(name)
        return Part(r)


class Table:
    def __init__(self, header, array):
        self.header = header
        self.parts = [Part(array[i:i + ENTRY]) for i in range(0, len(array), ENTRY) if any(array[i:i + 16])]
        n = len(self.parts)
        if any(any(array[i:i + ENTRY]) for i in range(n * ENTRY, len(array), ENTRY)):
            raise Refused('the table has holes, or something after its last entry')

    def find(self, name):
        p = [q for q in self.parts if q.name == name]
        if len(p) > 1:
            raise Refused('two partitions are called ' + name)
        return p[0] if p else None

    def array(self, count=FULL):
        return b''.join(p.raw for p in self.parts).ljust(count * ENTRY, b'\0')

    def but(self, parts):
        t = Table(self.header, b'')
        t.parts = list(parts)
        t.check()
        return t

    def check(self):
        h, at = self.header, None
        for p in sorted(self.parts, key=lambda q: q.start):
            if p.start > p.end or p.start < h.first or p.end > h.last:
                raise Refused('%s lies outside the usable blocks' % p.name)
            if at is not None and p.start <= at:
                raise Refused('%s overlaps the partition before it' % p.name)
            at = p.end
        for what in ('name', 'guid'):
            if len({getattr(p, what) for p in self.parts}) != len(self.parts):
                raise Refused('two partitions have the same ' + what)
        if len(self.parts) > HALF:
            raise Refused('more than %d partitions' % HALF)


def read(disk):
    """The disk's table, both copies whole, alike and in their usual places; anything else is refused."""
    a = read_copy(disk, 1)
    if a is None:
        raise Refused('the primary table is not whole')
    b = read_copy(disk, disk.blocks - 1)
    if b is None:
        raise Refused('the backup table is not whole')
    h, g = a[0], b[0]
    if h.array != ARRAY or h.count != FULL or h.first < ARRAY + blocks_of(FULL):
        raise Refused('the primary table is not laid out as this phone\'s is')
    if a[1] != b[1] or (h.guid, h.first, h.last, h.count) != (g.guid, g.first, g.last, g.count):
        raise Refused('the two copies of the table differ')
    if h.alt != disk.blocks - 1 or g.alt != 1 or not h.last < g.array <= disk.blocks - 1 - blocks_of(FULL):
        raise Refused('the backup table is not where it belongs')
    pmbr = disk.read(0)
    if pmbr[510:512] != b'\x55\xaa' or 0xEE not in (pmbr[446 + 16 * i + 4] for i in range(4)):
        raise Refused('no protective MBR')
    t = Table(h, a[1])
    t.check()
    return t


def primary_header(like, array_at, count, table):
    h = Header(like.pack())
    h.my, h.array, h.count, h.arraycrc = 1, array_at, count, crc(table.array(count))
    return h.pack()


def backup_place(disk):
    """The first block of the backup's array: where the disk's own backup header says, else right before that header."""
    raw = disk.read(disk.blocks - 1)
    usual = disk.blocks - 1 - blocks_of(FULL)
    at = Header(raw).array if raw[:8] == b'EFI PART' else usual
    return at if usual - 8 <= at <= usual else usual


def backup_header(disk, table):
    """The backup's header: the primary's, seen from the other end. What the disk keeps after its 92 bytes stays, unless it is the
    beginning of the array, as on the Pixel 10 Pro (seen by Anders Madsen, ios-on-pixel-10 tools/gpt_plan.py): then it follows."""
    raw = disk.read(disk.blocks - 1)
    h, array = Header(table.header.pack()), table.array()
    h.my, h.alt, h.array, h.count, h.arraycrc = disk.blocks - 1, 1, backup_place(disk), FULL, crc(array)
    h.rest = array[92:BS] if raw[92:512] == array[92:512] else raw[92:]
    return h.pack()


def _put(at, array):
    return [(at + i, array[i * BS:(i + 1) * BS]) for i in range(len(array) // BS)]


def step(disk, new):
    """The next few writes [(block, bytes, why)] from whatever whole primary table the disk has to `new`; [] when it is there.

    It looks at the disk each time and keeps no state, so after a cut the same call goes on, and a call with the old table goes
    back."""
    now = read_copy(disk, 1)
    if now is None:
        raise Refused('the primary table is not whole')
    h, a = now
    same = Table(h, a).array() == new.array()
    spare = ARRAY + blocks_of(HALF)
    w = _put(backup_place(disk), new.array()) + [(disk.blocks - 1, backup_header(disk, new))]
    w = [x for x in w if disk.read(x[0]) != x[1]]
    if w:                       # first, while the old primary table counts; from then on both the disk's ends know the new one
        return [(lba, b, 'the backup table') for lba, b in w]
    if (h.array, h.count) == (ARRAY, FULL) and same:
        return []
    if (h.array, h.count) == (ARRAY, FULL):
        return [(1, primary_header(h, ARRAY, HALF, Table(h, a)), 'the old table, said to be 64 entries long')]
    if h.array == ARRAY and h.count == HALF and not same:
        return [(x, b, 'the new entries, beside the old ones') for x, b in _put(spare, new.array(HALF)) if disk.read(x) != b] + \
               [(1, primary_header(h, spare, HALF, new), 'THE CHANGE: the header points at the new entries')]
    if h.array == spare and h.count == HALF:
        t = Table(h, a)         # old or new: whichever it is goes back to the usual place first
        return [(x, b, 'the entries in their usual place') for x, b in _put(ARRAY, t.array(HALF)) if disk.read(x) != b] + \
               [(1, primary_header(h, ARRAY, HALF, t), 'the header points at the usual place')]
    if h.array == ARRAY and h.count == HALF:
        return [(x, b, 'the spare place emptied') for x, b in _put(spare, bytes(blocks_of(HALF) * BS)) if disk.read(x) != b] + \
               [(1, primary_header(h, ARRAY, FULL, new), 'the header as it was: 128 entries')]
    raise Refused('the primary table is not laid out as this phone\'s is')


def change(disk, new):
    """Write until the disk has `new`, one block at a time."""
    new.check()
    for _ in range(12):
        w = step(disk, new)
        if not w:
            return
        for lba, block, _ in w:
            disk.write(lba, block)
    raise Refused('the table does not settle')


def restore_primary(disk):
    """Only when the primary table is not whole and the backup is: the primary, made again from it."""
    if read_copy(disk, 1) is not None:
        raise Refused('the primary table is whole')
    b = read_copy(disk, disk.blocks - 1)
    if b is None:
        raise Refused('neither copy of the table is whole')
    g, a = b
    g.my, g.alt, g.array = 1, disk.blocks - 1, ARRAY
    g.rest = bytes(len(g.rest))
    return [(lba, b, 'the primary table, from the backup') for lba, b in _put(ARRAY, a) + [(1, g.pack())]]
