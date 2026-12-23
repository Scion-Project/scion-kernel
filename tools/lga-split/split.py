#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Dual boot on the Pixel 10: work out how the storage is divided between Android and iOS, and do it on a disk IMAGE.

    split.py plan HEAD TAIL [--blocks N] (--claim | --ios GIB | --undo) [--used GIB] [--volume BLOCKS]
    split.py apply IMAGE (--claim | --ios GIB | --undo) --save FILE
    split.py back IMAGE --save FILE

plan reads only, and says exactly what would be written and what has to be saved first. HEAD and TAIL are the first 6 and the last
5 blocks (4096 bytes each) of LUN 0 as saved from the phone; --blocks is that unit's size when TAIL's header cannot be trusted to
say it. With --used (what Android holds, in GiB) it also checks that the data fits.
  --claim    give iOS the 8 GiB partition of Android's AI packages (its data is made again after it: a wipe of Android)
  --ios GIB  the size of iOS's own partition at the end, taken from or given back to userdata: 32 if left out, at least 24, 0 removes it
  --undo     both back: the table Google ships

apply and back write the partition table of a disk image, one block at a time, and refuse anything that is not a plain file. After
a cut the same command goes on where it stopped, and back puts the old table in place. There is no command that writes a phone.
"""
import argparse
import contextlib
import os
import stat
import sys

import gpt
import layout
from gpt import BS, Refused

GIB = layout.GIB
# what a mistake could cost the owner for good, by name; read only, to his own computer
SAVE = ('persist', 'efs', 'efs_backup', 'modem_userdata', 'devinfo', 'misc', 'frp', 'metadata', 'trusty_persist', 'bl_data')


class Ends:
    """HEAD and TAIL as one disk with nothing in the middle."""

    def __init__(self, head, tail, blocks):
        self.head, self.tail = open(head, 'rb').read(), open(tail, 'rb').read()
        if len(self.head) < 6 * BS or len(self.tail) < 5 * BS or len(self.head) % BS or len(self.tail) % BS:
            raise Refused('HEAD must be at least 6 blocks and TAIL at least 5, of 4096 bytes')
        self.blocks = blocks or gpt.Header(self.head[BS:2 * BS]).alt + 1

    def read(self, lba, n=1):
        at = lba * BS
        t = at - self.blocks * BS + len(self.tail)
        b = self.head[at:at + n * BS] if at + n * BS <= len(self.head) else self.tail[t:t + n * BS] if t >= 0 else b''
        if len(b) != n * BS:
            raise Refused('block %d is not in what was saved' % lba)
        return b


class Copy:
    """A disk whose writes stay in memory."""

    def __init__(self, disk):
        self.disk, self.blocks, self.new = disk, disk.blocks, {}

    def read(self, lba, n=1):
        return b''.join(self.new.get(i) or self.disk.read(i) for i in range(lba, lba + n))

    def write(self, lba, block):
        self.new[lba] = block


def wanted(t, a):
    """(the new table, whether Android's data is made again, userdata's new length or None)."""
    if a.claim:
        return layout.claim(t), True, None
    if a.undo:
        t2 = layout.split(t, 0)[0] if t.find(layout.SYSTEM) else t
        back = [p.but(name=layout.AI, type=t.find(layout.USER).type) if p.name == layout.SYSTEM else p for p in t2.parts]
        return t2.but(back), True, None
    new, size = layout.split(t, a.ios)
    return new, False, size


def plan(a):
    disk = Ends(a.head, a.tail, a.blocks)
    old = gpt.read(disk)
    new, wipe, size = wanted(old, a)
    what = layout.changed(old, new)
    if not what:
        print('Nothing to do: the table is already so.')
        return
    print('What changes in the table of LUN 0 (%d blocks):' % disk.blocks)
    print('\n'.join('  ' + w for w in what))
    was = old.find(layout.USER).blocks
    if a.used is not None and size and a.used * GIB * 1.1 > size:
        raise Refused('Android holds %.1f GiB: with a tenth of room it does not fit in %.1f GiB' % (a.used, size / GIB))
    print('\nIn this order:')
    n = 1
    if wipe:
        print('  %d. everything in Android is saved by its owner: this change WIPES Android\'s data' % n)
    elif size < was:
        # the kernel wants whole segments; what the volume has past its last whole one it keeps
        slack = (a.volume or was) % layout.SEGMENT
        print('  %d. on the running Android, the f2fs volume of /data is shrunk to %d blocks (it will then say %d), and checked' % (
            n, size - (layout.SEGMENT if slack else 0), size - (layout.SEGMENT if slack else 0) + slack))
        print('     for a segment past its end (f2fs.py, stale) BEFORE anything else: with one, Android does not start again.')
        print('     Right before the shrink the first two blocks of userdata are saved as they lie there (encrypted): cut at one')
        print('     moment of it, the volume does not mount until they are put back (lab/README.md)')
    else:
        print('  %d. iOS\'s own volume is first made smaller, or saved: its partition\'s beginning moves' % n)
    c = Copy(disk)
    print('  %d. these blocks of LUN 0 are written, in this order; the primary table is whole after each:' % (n + 1))
    gpt.change(c, new, lambda lba, why: print('       block %-10d %s' % (lba, why)))
    if wipe:
        print('  %d. Android\'s data is made again (fastboot -w) before Android starts' % (n + 2))
    elif size > was:
        print('  %d. with /data not mounted, its volume is grown to %d blocks (f2fs.py, grow)' % (n + 2, size))
    print('\nTo be saved to the owner\'s computer first, and read back:')
    print('  blocks 0 to 5 and %d to %d of LUN 0 (with them the old table can be put back)' % (disk.blocks - 5, disk.blocks - 1))
    names = [p.name for p in old.parts]
    print('  ' + ', '.join(x for x in SAVE if x in names) + ' (and devinfo, on another unit): never written by this, only read')
    print('  everything of his own in Android')


@contextlib.contextmanager
def image(path):
    """The open image. What was opened is looked at, not the name again."""
    with open(path, 'r+b') as f:
        s = os.fstat(f.fileno())
        if not stat.S_ISREG(s.st_mode):
            raise Refused('%s is not a plain file: this writes disk images only' % path)
        if s.st_size % BS:
            raise Refused('the image is not a whole number of 4096-byte blocks')
        yield Synced(f, s.st_size // BS)


class Synced(gpt.Disk):
    def write(self, lba, block):
        super().write(lba, block)
        self.f.flush()
        os.fsync(self.f.fileno())


def apply(a):
    with image(a.image) as disk:
        if os.path.exists(a.save):              # a run that was cut: the old table is what was saved, not what the disk has
            old = saved(a.save, disk)
        else:
            old = gpt.read(disk)
            with open(a.save, 'xb') as s:
                s.write(disk.read(0, 6) + disk.read(disk.blocks - 5, 5))
                s.flush()
                os.fsync(s.fileno())
        new, _, _ = wanted(old, a)
        now = gpt.read_copy(disk, 1)
        if now and (now[1].rstrip(b'\0') not in (old.array().rstrip(b'\0'), new.array().rstrip(b'\0'))) and not a.ios:
            raise Refused('the image has neither the saved table nor the new one')
        if now and a.ios and layout.changed(old, gpt.Table(*now)) and gpt.Table(*now).find(layout.DATA):
            new = _same_guid(new, gpt.Table(*now))
        gpt.change(disk, new, lambda lba, why: print('block %-10d %s' % (lba, why)))
        gpt.read(disk)
    print('done: ' + '; '.join(layout.changed(old, new) or ['nothing to do']))


def _same_guid(new, now):
    """iOS's new partition got its number in the run that was cut: that one stays."""
    g = now.find(layout.DATA).guid
    return new.but([p.but(guid=g) if p.name == layout.DATA else p for p in new.parts])


def saved(path, disk):
    """The table in what apply saved, if it was saved from this very disk."""
    with open(path, 'rb') as f:
        b, blocks = f.read(), disk.blocks
    if len(b) != 11 * BS:
        raise Refused('%s is not what apply saved' % path)
    c = Copy(gpt.Disk(None, blocks))
    for i in range(11):
        c.new[i if i < 6 else blocks - 11 + i] = b[i * BS:(i + 1) * BS]
    old = gpt.read(c)
    now = gpt.read_copy(disk, 1) or gpt.read_copy(disk, blocks - 1)
    if now is None:
        raise Refused('neither copy of the image\'s table is whole: nothing says that %s was saved from it' % path)
    if (now[0].guid, now[0].first, now[0].last) != (old.header.guid, old.header.first, old.header.last):
        raise Refused('%s was saved from another disk' % path)
    layout.changed(old, gpt.Table(*now))        # refuses when a partition differs that this tool never changes
    return old


def back(a):
    with image(a.image) as disk:
        old = saved(a.save, disk)
        if gpt.read_copy(disk, 1) is None:
            for lba, block, why in gpt.restore_primary(disk):
                disk.write(lba, block)
        gpt.change(disk, old, lambda lba, why: print('block %-10d %s' % (lba, why)))
    print('the old table is back')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    for name in ('plan', 'apply', 'back'):
        s = sub.add_parser(name)
        if name == 'plan':
            s.add_argument('head')
            s.add_argument('tail')
            s.add_argument('--blocks', type=int)
            s.add_argument('--used', type=float)
            s.add_argument('--volume', type=int, help='what the f2fs superblock says, in blocks (default: the partition)')
        else:
            s.add_argument('image')
            s.add_argument('--save', required=True)
        if name != 'back':
            g = s.add_mutually_exclusive_group(required=True)
            g.add_argument('--claim', action='store_true')
            g.add_argument('--ios', type=float, metavar='GIB', nargs='?', const=layout.IOS)
            g.add_argument('--undo', action='store_true')
    a = p.parse_args()
    try:
        {'plan': plan, 'apply': apply, 'back': back}[a.cmd](a)
    except Refused as e:
        sys.exit('split.py: REFUSED: %s. Nothing was written.' % e if a.cmd == 'plan' else 'split.py: REFUSED: %s' % e)


if __name__ == '__main__':
    main()
