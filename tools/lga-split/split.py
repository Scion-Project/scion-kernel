#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Dual boot on the Pixel 10: the first division of the storage between Android and iOS, on an EMPTY phone, over adb with root.

    split.py save DIR                                   read only: the table and the first MB of userdata, to this computer
    split.py rehearse DIR [--yes PLAN]                  the same table written over itself: nothing changes
    split.py split DIR [--ios GIB] [--drop-ai] [--yes PLAN]
    split.py restore DIR [--yes PLAN]                   Google's table back, from DIR

Without --yes nothing is written: the change is shown, with its number. The same command with --yes and that number writes, and only
if the phone, the save and the change are still the very same. After `split` Android's data has to be made again (docs/dual-boot-order.md
in scion-frankel says how). A table that is already split is refused; after a cut the same command goes on. Google's AI partition
(userdata_exp.ai, 8 GiB) stays where it is, and nothing is ever written into it.

  --ios GIB     iOS's partition, at the end of the storage (32)
  --drop-ai     the AI partition's 8 GiB go to Android's data. Its contents are lost; the size can then change later without a wipe
  --build ID    another build of Android than the ones this was made for, once its table was looked at
  --image FILE  a disk image instead of the phone
"""
import argparse
import os
import sys

import f2fs
import gpt
import layout
import phone
from gpt import BS, Refused
from phone import sha

FIRST = 256                                     # blocks of userdata that are saved: 1 MB. Its first two are f2fs's superblocks
ENDS, USER, USER8, SUMS = 'lun0-ends.bin', 'userdata-first-1m.bin', 'userdata-first-8k.bin', 'SHA256SUMS'


def put(path, b):
    with open(path, 'xb') as f:
        f.write(b)
        f.flush()
        os.fsync(f.fileno())


def get(path):
    with open(path, 'rb') as f:
        return f.read()


def packages(place, t):
    """What the AI partition holds, in words. Android writes zeros over the beginning of its volume when it gives the packages up."""
    ai = t.find(layout.AI)
    if not ai:
        return 'gone, with Google\'s AI packages'
    if f2fs.u32(place.read(ai.start, 1), 1024) == f2fs.MAGIC:
        return 'holds a volume: Google\'s AI packages'
    return 'EMPTY: Android has given Google\'s AI packages up. The split can be done; docs/dual-boot.md says how they come back'


def save(place, where):
    old = gpt.read(place.now())
    layout.stock(old, place.blocks)
    at = old.find(layout.USER).start

    def look():
        ends, user = place.ends(), place.read(at, FIRST)
        files = {ENDS: ends, USER: user, USER8: user[:2 * BS]}
        files[SUMS] = ''.join('%s  %s\n' % (sha(b), n) for n, b in files.items()).encode()
        return files
    os.mkdir(where)
    files = look()
    try:
        for n, b in files.items():
            put(os.path.join(where, n), b)
        again = look()
        if any(get(os.path.join(where, n)) != b for n, b in again.items()):
            raise Refused('what was saved is not what a second look at the phone gives')
    except (OSError, Refused):
        for n in files:                         # half a save must not be taken for one
            if os.path.exists(os.path.join(where, n)):
                os.unlink(os.path.join(where, n))
        os.rmdir(where)
        raise
    print('Saved in %s, read back, and the same as a second look at the phone:' % where)
    print(files[SUMS].decode(), end='')
    print('Google\'s table, both copies whole: %d partitions, %d blocks.' % (len(old.parts), place.blocks))
    print('%s: %s.' % (layout.AI, packages(place, old)))


def saved(where, blocks):
    """(the table of the save, the bytes of the disk's ends in it), every sum right."""
    sums = dict(reversed(line.split('  ')) for line in get(os.path.join(where, SUMS)).decode().splitlines())
    if set(sums) != {ENDS, USER, USER8} or any(sha(get(os.path.join(where, n))) != s for n, s in sums.items()):
        raise Refused('the save in %s is not whole' % where)
    ends = get(os.path.join(where, ENDS))
    old = gpt.read(gpt.Copy(blocks, ends))
    layout.stock(old, blocks)
    return old, ends


def ways(cmd, a, place, where):
    """(the disk as it is, the writes, what they do in words)."""
    old, ends = saved(where, place.blocks)
    disk = place.now()
    now, backup = gpt.read_copy(disk, 1), gpt.read_copy(disk, place.blocks - 1)
    if not now and not backup:
        raise Refused('neither copy of the phone\'s table is whole: nothing says that the save is this phone\'s')
    layout.same_disk(old, now or backup)
    if cmd == 'rehearse':
        if disk.ends() != ends:
            raise Refused('the phone\'s table is not the saved one')
        for lba in (*range(place.blocks - 5, place.blocks), 2, 3, 4, 5, 1):
            disk.write(lba, disk.read(lba))
        return disk, ['nothing: every block is written with what it holds']
    if not now:
        if cmd == 'split':
            raise Refused('the primary table is not whole: "restore" first')
        for lba, b, _ in gpt.restore_primary(disk):
            disk.write(lba, b)
        now = gpt.read_copy(disk, 1)
    split = layout.split(old, a.ios, a.drop_ai)[0] if cmd == 'split' else None
    have = gpt.Table(*now)
    if split and have.array() not in (old.array(), split.array()):
        raise Refused('the storage is already divided, in another way: %s. Another size: "restore", then this again; Android\'s data is made '
                      'again, and iOS\'s has to be saved first' % '; '.join(layout.changed(old, have)))
    new = split or old
    words = layout.changed(have, new) or ['nothing more: what a cut left half done is finished']
    gpt.change(disk, new)
    if not disk.log:
        raise Refused('the table is already so')
    gpt.read(disk)
    if new is old and disk.ends() != ends:
        raise Refused('the result would not be the saved table to the byte')
    return disk, words


def act(cmd, a, place):
    disk, words = ways(cmd, a, place, a.dir)
    before = place.ends()
    writes = disk.log
    plan = sha(('%s %s %s ' % (cmd, sha(before), sha(disk.ends()))).encode() + b''.join(b'%d:' % n + b for n, b in writes))[:12]
    print('%s, %d blocks. What changes in its table:' % (place.disk, place.blocks))
    print('\n'.join('  ' + w for w in words))
    if cmd == 'split':
        print('%s: %s.' % (layout.AI, 'its 8 GiB go to userdata, Google\'s AI packages are LOST' if a.drop_ai else 'stays, not one block of it is written'))
    print('Blocks written, in this order: ' + ', '.join(str(n) for n, _ in writes))
    if cmd == 'split':
        print('Android\'s data can NOT be opened after this: everything in Android is lost, and /data is made again.')
    if cmd == 'restore':
        print('If Android has made its data on the split table already, that data is lost with this, and is made again.')
        if any(w.split()[:2] == ['gone', layout.IOS] for w in words):
            print('iOS\'s partition goes: its system and everything on it are LOST, unless they were saved first.')
    if a.yes is None:
        print('Nothing was written. This is plan %s; to do it, the same command with:  --yes %s' % (plan, plan))
        return
    if a.yes != plan:
        raise Refused('this is plan %s, not %s. Nothing was written' % (plan, a.yes))
    place.write(writes, sha(before), sha(disk.ends()))
    if place.ends() != disk.ends():
        raise Refused('read back, the table is not the one planned. Do not restart the phone; run "restore"')
    gpt.read(place.now())
    print('Done: written, and read back from the storage; both copies are whole.')
    new = gpt.read(disk)
    print('%s: %s.' % (layout.AI, packages(place, new)))
    if cmd == 'split':
        print('After a restart fastbootd has to say:')
        for p in map(new.find, layout.OURS):
            if p:
                print('  fastboot getvar partition-size:%-16s0x%X' % (p.name, p.blocks * BS))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('cmd', choices=('save', 'rehearse', 'split', 'restore'))
    p.add_argument('dir')
    p.add_argument('--ios', type=float, default=layout.ROOM)
    p.add_argument('--drop-ai', action='store_true')
    p.add_argument('--yes', metavar='PLAN')
    p.add_argument('--build')
    p.add_argument('--image')
    p.add_argument('--adb', default='adb')
    a = p.parse_args()
    try:
        place = phone.Image(a.image) if a.image else phone.Phone(a.adb, a.build)
        if a.cmd == 'save':
            save(place, a.dir)
        else:
            act(a.cmd, a, place)
    except (Refused, OSError) as e:
        sys.exit('split.py: REFUSED: %s.' % e)


if __name__ == '__main__':
    main()
