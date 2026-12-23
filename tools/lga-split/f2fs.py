# SPDX-License-Identifier: MIT-0
"""The few parts of an f2fs volume this tool needs: its size, its two checkpoints, and making it larger again.

On-disk layout: the kernel's include/linux/f2fs_fs.h (the numbers below are offsets of its structures' fields).

Shrinking is the kernel's (F2FS_IOC_RESIZE_FS, on the mounted volume). It has a fault: the last checkpoint it writes may keep, in
the short list of changed segments the checkpoint carries (the "SIT journal"), a segment that no longer exists, and then the next
mount fails with "Wrong journal entry on segno" (seen with Android's 6.12.81 on an image). stale() finds that.

Growing: the kernel cannot, and resize.f2fs rewrites the volume's own tables in place, with no way back from a cut. A volume that
was made at the full size and shrunk by the kernel still has tables for the full size (the kernel leaves them), so growing is only
saying the larger size: grow() does that, in an order where each write leaves a volume the kernel mounts.
"""
import struct
import zlib

from gpt import BS, Refused

MAGIC = 0xF2F52010
SEG = 512
PER_SIT = 55                    # segments a block of the segment table holds
UMOUNT, COMPACT, FSCK, ERROR, NAT_BITS, LARGE_NAT, DISABLED = 1, 4, 0x10, 8, 0x80, 0x400, 0x1000


def fcrc(b, seed=MAGIC):
    """f2fs's CRC-32: no inversion at either end."""
    return zlib.crc32(b, seed ^ 0xffffffff) ^ 0xffffffff


def u32(b, o):
    return struct.unpack_from('<I', b, o)[0]


def u64(b, o):
    return struct.unpack_from('<Q', b, o)[0]


class Super:
    def __init__(self, block):
        self.block = bytes(block)
        s = self.raw = self.block[1024:]
        if u32(s, 0) != MAGIC:
            raise Refused('no f2fs superblock (the data is encrypted, or it is another filesystem)')
        if (u32(s, 16), u32(s, 20), u32(s, 24), u32(s, 28)) != (12, 9, 1, 1):
            raise Refused('not 4 KB blocks in 2 MB segments, one to a section and to a zone')
        self.blocks, self.sections, self.segments = u64(s, 36), u32(s, 44), u32(s, 48)
        self.ckpt, self.sit, self.nat, self.ssa, self.main = struct.unpack_from('<5I', s, 52)
        self.seg0, self.cp_at, self.sit_at, self.nat_at, self.ssa_at, self.main_at = struct.unpack_from('<6I', s, 72)
        self.payload, self.features = u32(s, 1664), u32(s, 2180)
        self.devices = sum(1 for i in range(8) if s[2201 + 68 * i])
        if self.features & 0x800 and fcrc(s[:3068]) != u32(s, 3068):
            raise Refused('the superblock\'s CRC')
        if self.segments != self.ckpt + self.sit + self.nat + self.ssa + self.main or self.sections != self.main:
            raise Refused('the superblock\'s sizes do not add up')

    def room(self):
        """Segments of the main area its segment and summary tables have places for."""
        return min(self.sit // 2 * SEG * PER_SIT, self.ssa * SEG)

    def resized(self, blocks):
        d = blocks // SEG - 1 - self.segments           # one segment is lost before the first (the superblocks lie in it)
        s = bytearray(self.raw)
        struct.pack_into('<Q', s, 36, blocks)
        struct.pack_into('<II', s, 44, self.sections + d, self.segments + d)
        struct.pack_into('<I', s, 68, self.main + d)
        if self.features & 0x800:
            struct.pack_into('<I', s, 3068, fcrc(bytes(s[:3068])))
        return Super(self.block[:1024] + bytes(s))


class Checkpoint:
    """One of the two checkpoint packs, or why it does not count."""

    def __init__(self, disk, at):
        self.at, self.head = at, disk.read(at)
        c = self.head
        self.version, self.user, self.valid = struct.unpack_from('<QQQ', c, 0)
        self.reserved, self.over, self.free = struct.unpack_from('<3I', c, 24)
        self.open = {*struct.unpack_from('<8I', c, 36), *struct.unpack_from('<8I', c, 84)}      # nodes, data
        self.flags, self.total, self.sum_at = struct.unpack_from('<3I', c, 132)
        self.whole = u32(c, 164) == BS - 4 and fcrc(c[:BS - 4]) == u32(c, BS - 4) and 2 <= self.total <= SEG
        if self.whole:
            last = disk.read(at + self.total - 1)
            self.whole = last[:8] == c[:8] and fcrc(last[:BS - 4]) == u32(last, BS - 4)
        if self.whole:
            j = disk.read(at + self.sum_at + (0 if self.flags & COMPACT else 2))
            j = j[507:1014] if self.flags & COMPACT else j[7 * SEG:]
            n = struct.unpack_from('<H', j)[0]
            if n > 6:
                raise Refused('a checkpoint\'s list of changed segments is too long')
            self.journal = {u32(j, 2 + 78 * i): struct.unpack_from('<H', j, 6 + 78 * i)[0] & 0x3ff for i in range(n)}


def read_super(disk):
    return Super(disk.read(0))


def one_device(sb):
    """Android's /data with the AI partition in it is a volume of two devices. Asked to shrink such a one, the kernel refuses, or stops
    the whole filesystem (EIO), or leaves errors in it (lab/README.md): nobody may ask it, and its end does not move here either."""
    if sb.devices:
        raise Refused('the volume is made of more than one device (the AI partition is part of it): its size cannot change without a wipe')
    return sb


def checkpoints(disk, sb):
    """The packs that count, the current one first."""
    c = [Checkpoint(disk, sb.cp_at + i * SEG) for i in (0, 1)]
    c = sorted((x for x in c if x.whole), key=lambda x: -x.version)
    if not c:
        raise Refused('no checkpoint is whole')
    return c


def stale(disk):
    """Segments either checkpoint names that the volume does not have: with one, the next mount fails."""
    sb = read_super(disk)
    return sorted({s for c in checkpoints(disk, sb) for s in c.journal if s >= sb.main})


def _valid(disk, sb, cp, first, last):
    """(segment, how many of its blocks are used) for first..last-1, by the current segment table without the checkpoint's list."""
    if sb.payload or cp.flags & LARGE_NAT:
        raise Refused('a checkpoint laid out for a volume larger than this tool knows')
    half = sb.sit // 2 * SEG
    for b in range(first // PER_SIT, (last - 1) // PER_SIT + 1):
        second = cp.head[192 + b // 8] >> (7 - b % 8) & 1       # f2fs counts these bits from the top of each byte
        raw = disk.read(sb.sit_at + b + half * second)
        for i in range(PER_SIT):
            if first <= b * PER_SIT + i < last:
                yield b * PER_SIT + i, struct.unpack_from('<H', raw, 74 * i)[0] & 0x3ff


def _free(disk, sb, cp):
    """Free segments as the kernel and fsck.f2fs count them: nothing used in them, and not one of those being written."""
    return sum(not cp.journal.get(s, n) and s not in cp.open for s, n in _valid(disk, sb, cp, 0, sb.main))


def most(disk):
    """The largest size grow() can give this volume, in blocks."""
    sb = read_super(disk)
    return (sb.segments - sb.main + sb.room() + 1) * SEG


def grow(disk, blocks, wrote=lambda lba, why: None):
    """Give the unmounted volume `blocks` blocks. Safe to call again after a cut, and with the same size any number of times."""
    sb = one_device(read_super(disk))
    cps = checkpoints(disk, sb)
    cp = cps[0]
    if not cp.flags & UMOUNT:
        raise Refused('the volume was not unmounted cleanly: let Android start and shut down once')
    if cp.flags & (FSCK | ERROR | DISABLED):
        raise Refused('the volume wants a check, or its checkpoints are off (an update is being tried)')
    blocks = blocks // SEG * SEG
    if blocks < sb.blocks // SEG * SEG:
        raise Refused('this only makes a volume larger')
    if blocks > most(disk):
        raise Refused('the volume was not made at this size: its own tables are too small (at most %d blocks)' % most(disk))
    new = sb.resized(blocks) if blocks > sb.blocks else sb
    if [s for c in cps for s in c.journal if s >= sb.main]:
        raise Refused('a checkpoint names a segment past the end')
    if (blocks > sb.blocks):
        bad = next((s for s, n in _valid(disk, sb, cp, sb.main, new.main) if n), None)
        if bad is not None:
            raise Refused('segment %d past the end is marked used' % bad)
    user = (new.main - cp.over) * SEG
    # The new segments are free. A volume cut between the superblocks and the checkpoint and then started by Android already counts
    # them as such, while its count of blocks is still the small one.
    free, more = _free(disk, sb, cp) + new.main - sb.main, (user - cp.user) // SEG
    if cp.user <= user and cp.free not in (free, free - more):
        raise Refused('the checkpoint\'s count of free segments')
    if new is not sb or disk.read(1) != sb.block:
        for lba in (1, 0):                      # the kernel reads block 0 first
            disk.write(lba, new.block)
            wrote(lba, 'superblock')
    if cp.user == user:
        return
    if cp.user > user or (user - cp.user) % SEG:
        raise Refused('the checkpoint\'s count of blocks')
    # the larger count goes into the other pack, as a checkpoint one newer. Until its last block is written the old one counts.
    head = bytearray(cp.head)
    struct.pack_into('<QQ', head, 0, cp.version + 1, cp.user + more * SEG)
    struct.pack_into('<I', head, 32, free)
    struct.pack_into('<I', head, 132, cp.flags & ~NAT_BITS)     # an index the kernel makes again; its place is not copied
    struct.pack_into('<I', head, BS - 4, fcrc(bytes(head[:BS - 4])))
    other = sb.cp_at + sb.cp_at + SEG - cp.at
    for i in range(cp.total):
        b = bytes(head) if i in (0, cp.total - 1) else disk.read(cp.at + i)
        disk.write(other + i, b)
        wrote(other + i, 'checkpoint')
