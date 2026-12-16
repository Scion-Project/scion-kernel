#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""hfs-grow.py: grow the iOS 27 root image (an HFS Plus / HFSX volume, the whole file, no partition map) so that it fills
the phone's USERDATA, in place, before it is written there.

    hfs-grow.py IMG BYTES          the volume becomes exactly BYTES long (a multiple of its block size)
    hfs-grow.py --fit BYTES IMG    BYTES is USERDATA's size (`flash.sh SERIAL info`, blockdev --getsize64): the volume
                                   becomes BYTES less 64 MiB, rounded down to whole 64 MiB pieces (what fastflash-root.py
                                   writes). The 64 MiB or more left at USERDATA's end hold the kernel's console log
                                   ("herolog", its last 4 MiB + 4 KiB), which the volume must never reach
    hfs-grow.py --check IMG        print the volume's size, its free space and whether it could be grown; change nothing

Why: build-full-root.sh makes the root as a 32 GiB volume (SIZE_GB), and flash.sh wrote it to USERDATA as it was. A 64 GB S9's
USERDATA is about 52 GiB, so iOS saw 32 GiB and never used the rest (scion-installer issue 16).

What it changes, the way Darwin's own hfs_extendfs does, and nothing else:
  - the file is made BYTES long (sparse: the new space costs nothing on the Mac's disk until it is written);
  - the allocation file (the volume bitmap) is made long enough for every new block: one new extent, from the old last block
    (the old alternate header's, now free) on into the new space (a fork holds at most eight extents: a ninth is refused,
    nothing written);
  - the bitmap's bits for the new blocks are cleared, the bitmap's own new blocks and the new last block (the alternate
    volume header's) are marked in use, and the old last block is freed;
  - the volume header gets the new totalBlocks, freeBlocks and allocation fork, and is written at byte 1024 and as the
    alternate header 1024 bytes before the new end; the old alternate header is zeroed.

It refuses, before writing anything, a volume that was not cleanly unmounted, one marked inconsistent, one whose journal
still holds transactions, a smaller or unaligned size, and anything that is not HFS Plus with 4096-byte blocks. Files,
the catalog, the journal and the extents tree are not touched. tools/ios27/s9/hfs-grow-test.py checks it with
mkfs.hfsplus and fsck.hfsplus (hfsprogs).
"""
import os
import struct
import sys

CHUNK = 64 << 20                    # fastflash-root.py writes USERDATA in pieces of 64 MiB, and wants the image in whole ones
# The kernel keeps its console log ("herolog", xnu bsd/dev/herolte_ufs.c) in USERDATA's last 4 MiB + 4 KiB, beyond the volume:
# --fit leaves at least this much of USERDATA's end out of the volume.
LOG_RESERVE = 64 << 20
VH_OFF = 1024
ATTR_UNMOUNTED = 1 << 8
ATTR_INCONSISTENT = 1 << 11
ATTR_JOURNALED = 1 << 13
JOURNAL_MAGIC = 0x4A4E4C78


class Refused(Exception):
    pass


def setbit(bm, b, on):
    if on:
        bm[b >> 3] |= 0x80 >> (b & 7)
    else:
        bm[b >> 3] &= ~(0x80 >> (b & 7)) & 0xFF


class Volume:
    def __init__(self, f):
        self.f = f
        f.seek(0, os.SEEK_END)
        self.file_bytes = f.tell()
        f.seek(VH_OFF)
        self.vh = bytearray(f.read(512))
        if len(self.vh) != 512 or self.vh[0:2] not in (b'H+', b'HX'):
            raise Refused('no HFS Plus volume header at byte 1024 (is this the root image, not a partitioned disk image?)')
        (self.attributes,) = struct.unpack('>I', self.vh[4:8])
        (self.journal_info,) = struct.unpack('>I', self.vh[12:16])
        self.bs, self.total, self.free = struct.unpack('>III', self.vh[40:52])
        if self.bs != 4096:
            raise Refused('the volume has blocks of %d bytes, not 4096' % self.bs)
        fork = self.vh[112:192]
        self.alloc_logical, self.alloc_clump, self.alloc_blocks = struct.unpack('>QII', fork[:16])
        self.extents = [list(struct.unpack('>II', fork[16 + 8 * i:24 + 8 * i])) for i in range(8)]
        if sum(c for _, c in self.extents) != self.alloc_blocks:
            raise Refused('the allocation file continues in the extents overflow file: not handled')

    def read_bitmap(self):
        bm = bytearray()
        for start, count in self.extents:
            if count:
                self.f.seek(start * self.bs)
                bm += self.f.read(count * self.bs)
        if len(bm) != self.alloc_blocks * self.bs:
            raise Refused('the allocation file runs past the end of the image')
        return bm

    def journal_clean(self):
        if not self.attributes & ATTR_JOURNALED:
            return True
        self.f.seek(self.journal_info * self.bs)
        jib = self.f.read(52)
        (jflags,) = struct.unpack('>I', jib[0:4])
        if jflags & 2:                  # kJIJournalOnOtherDeviceMask
            raise Refused('the journal is on another device')
        if jflags & 4:                  # kJIJournalNeedInitMask: made by newfs and never mounted, nothing in it
            return True
        joff, _jsize = struct.unpack('>QQ', jib[36:52])
        self.f.seek(joff)
        jh = self.f.read(32)
        magic, endian = struct.unpack('>II', jh[0:8])
        order = '>'
        if magic != JOURNAL_MAGIC:
            magic, endian = struct.unpack('<II', jh[0:8])
            order = '<'
            if magic != JOURNAL_MAGIC:
                raise Refused('no journal header where the journal info block says')
        start, end = struct.unpack(order + 'QQ', jh[8:24])
        return start == end

    def check(self, new_bytes):
        """Every refusal, before any write. Returns the new block count."""
        if not self.attributes & ATTR_UNMOUNTED:
            raise Refused('the volume was not cleanly unmounted (detach it on the Mac first)')
        if self.attributes & ATTR_INCONSISTENT:
            raise Refused('the volume is marked inconsistent: run fsck_hfs on it first')
        if not self.journal_clean():
            raise Refused('the journal still holds transactions: mount and unmount the volume once on the Mac first')
        if self.file_bytes != self.total * self.bs:
            raise Refused('the image is %d bytes but its volume is %d blocks of %d' % (self.file_bytes, self.total, self.bs))
        if new_bytes % self.bs:
            raise Refused('%d bytes is not a whole number of %d-byte blocks' % (new_bytes, self.bs))
        n = new_bytes // self.bs
        if n < self.total:
            raise Refused('the volume is %d bytes already, more than %d: it is never shrunk' % (self.file_bytes, new_bytes))
        if n > 0xFFFFFFFF:
            raise Refused('%d blocks do not fit an HFS Plus volume' % n)
        return n

    def grow(self, new_bytes):
        n = self.check(new_bytes)
        if n == self.total:
            return 0
        old = self.total
        bm = self.read_bitmap()
        need = -(-n // 8)                                   # bitmap bytes for n blocks
        more = max(0, -(-need // self.bs) - self.alloc_blocks)
        extents = [e[:] for e in self.extents]
        # the new blocks are free (their bits cleared); the old last block (alternate header) is freed
        bm += bytes(more * self.bs)
        for b in range(old, min(len(bm) * 8, n)):
            setbit(bm, b, False)
        setbit(bm, old - 1, False)
        taken = []
        if more:
            used = [i for i, e in enumerate(extents) if e[1]]
            if len(used) == 8:
                raise Refused('the allocation file has eight extents already')
            start = old - 1                             # the freed alternate-header block, then the new space
            taken = list(range(start, start + more))
            if taken[-1] >= n - 1:
                raise Refused('no room for %d more bitmap blocks in the new space' % more)
            extents[len(used)] = [start, more]
        for b in taken:
            setbit(bm, b, True)
        setbit(bm, n - 1, True)                          # the new alternate volume header's block
        free = self.free + (n - old) - len(taken)        # old last block freed, new last block used: no change
        # ---- writes: the file's new length, the bitmap, the headers ----
        f = self.f
        f.truncate(new_bytes)
        off = 0
        for start, count in extents:
            if count:
                f.seek(start * self.bs)
                f.write(bm[off:off + count * self.bs])
                off += count * self.bs
        vh = self.vh
        blocks = self.alloc_blocks + more
        struct.pack_into('>II', vh, 44, n, free)
        (wc,) = struct.unpack('>I', vh[68:72])
        struct.pack_into('>I', vh, 68, (wc + 1) & 0xFFFFFFFF)
        struct.pack_into('>QII', vh, 112, blocks * self.bs, self.alloc_clump, blocks)
        for i, (s, c) in enumerate(extents):
            struct.pack_into('>II', vh, 128 + 8 * i, s, c)
        old_alt = old * self.bs - 1024
        if old - 1 not in taken:
            f.seek(old_alt)
            f.write(bytes(512))
        f.seek(VH_OFF)
        f.write(vh)
        f.seek(new_bytes - 1024)
        f.write(vh)
        f.flush()
        os.fsync(f.fileno())
        return n - old


def fit(userdata_bytes):
    return max(0, userdata_bytes - LOG_RESERVE) // CHUNK * CHUNK


def main(argv):
    try:
        if len(argv) == 3 and argv[1] == '--check':
            with open(argv[2], 'rb') as f:
                v = Volume(f)
                print('%s: %d blocks of %d (%d bytes), %d free; journal %s; %s' % (
                    argv[2], v.total, v.bs, v.total * v.bs, v.free, 'clean' if v.journal_clean() else 'NOT clean',
                    'cleanly unmounted' if v.attributes & ATTR_UNMOUNTED else 'NOT cleanly unmounted'))
            return 0
        if len(argv) == 4 and argv[1] == '--fit':
            target, img = fit(int(argv[2])), argv[3]
        elif len(argv) == 3 and not argv[1].startswith('-'):
            img, target = argv[1], int(argv[2])
        else:
            sys.stderr.write(__doc__)
            return 2
        with open(img, 'r+b') as f:
            v = Volume(f)
            old = v.total * v.bs
            if target < old and argv[1] == '--fit':
                print('%s: %d bytes already, USERDATA gives %d: left as it is' % (img, old, target))
                return 0
            added = v.grow(target)
        print('%s: %d -> %d bytes (%d blocks added)' % (img, old, target, added))
        return 0
    except OSError as e:
        sys.stderr.write('hfs-grow.py: %s (an image made with sudo belongs to root until build-full-root.sh gives it back): '
                         'nothing was written\n' % e)
        return 1
    except (Refused, ValueError) as e:
        sys.stderr.write('hfs-grow.py: %s: nothing was written\n' % e)
        return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
