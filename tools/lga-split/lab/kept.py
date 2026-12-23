# SPDX-License-Identifier: MIT-0
"""Google's AI partition, userdata_exp.ai: what is in it, that nothing of ours changes it, and what a /data with it in can not do."""
import contextlib
import errno
import fcntl
import hashlib
import json
import os
import struct

import f2fs
import gpt
import lab
import layout

SEEN = '/mnt/ai'
FITRIM, GC = 0xC0185879, 0x4004f506
MB = 1 << 20


def digest(f, start, size, every):
    """sha256 of one MB in `every`, and of the last one. All of a partition of 8 GiB takes this machine many minutes each time."""
    h, at = hashlib.sha256(), 0
    while at < size:
        f.seek(start + at)
        h.update(f.read(min(MB, size - at)))
        at += MB if at + MB >= size else min(every * MB, (size - at - 1) // MB * MB)
    return h.hexdigest()


@contextlib.contextmanager
def mounted(part, how='ro,norecovery'):
    """As Android mounts it (vendor's storage.intelligence.rc: `mount f2fs loop@/dev/block/by-name/userdata_exp.ai`): the partition itself,
    not through /data's encryption, over a loop device because /data holds the partition open."""
    loop = lab.run('losetup', '-f').stdout.strip()
    lab.nodes()
    lab.run('losetup', '-o', str(part.start * gpt.BS), '--sizelimit', str(part.blocks * gpt.BS), *(('-r',) if how.startswith('ro') else ()), loop, lab.DISK)
    os.makedirs(SEEN, exist_ok=True)
    try:
        lab.run('mount', '-t', 'f2fs', '-o', how, loop, SEEN)
        try:
            yield
        finally:
            lab.run('umount', SEEN)
    finally:
        lab.run('losetup', '-d', loop)


class Packages:
    """The AI partition's contents: the partition itself, and every file read through its own volume. Whole on a small disk, on a full one a
    part of each; that not one byte changed there is untouched.py's to say. A disk made without Google's image gets a volume of our own."""

    def __init__(self, t):
        self.part = t.find(layout.AI)
        self.every = 1 if self.part.blocks < layout.GIB else 32
        lab.forget(lab.DISK)
        d = lab.Disk(lab.DISK)
        empty = f2fs.u32(d.read(self.part.start), 1024) != f2fs.MAGIC
        d.f.close()
        if empty:
            self.make()
        self.sum, self.files = self.bytes(), self.each()
        print('userdata_exp.ai: %s; %d files, %.2f GiB in them; one MB in %d read' % (
            'a volume of the test\'s' if empty else 'as it was put there', len(self.files), sum(n for n, _ in self.files.values()) / (1 << 30), self.every))

    def make(self):
        dev = lab.mapping('aimake', '0 %d linear %s %d' % (self.part.blocks * 8, lab.DISK, self.part.start * 8))
        lab.run('/system/bin/make_f2fs', '-f', '-g', 'android', dev, android=True)
        lab.run('dmsetup', 'remove', 'aimake')
        with mounted(self.part, 'rw'):
            for i in range(100):
                with open('%s/package%d' % (SEEN, i), 'wb') as f:
                    f.write(os.urandom(MB))

    def bytes(self):
        lab.forget(lab.DISK)
        with open(lab.DISK, 'rb') as f:
            return digest(f, self.part.start * gpt.BS, self.part.blocks * gpt.BS, self.every)

    def each(self):
        out = {}
        with mounted(self.part):
            for at, _, names in os.walk(SEEN):
                for n in names:
                    p = os.path.join(at, n)
                    if os.path.isfile(p) and not os.path.islink(p):
                        with open(p, 'rb') as f:
                            out[os.path.relpath(p, SEEN)] = (os.path.getsize(p), digest(f, 0, os.path.getsize(p), self.every))
        return out

    def look(self, after):
        lab.forget(lab.DISK)
        if self.bytes() != self.sum:
            raise RuntimeError('userdata_exp.ai is not what it was, after ' + after)
        if self.each() != self.files:
            raise RuntimeError('files in userdata_exp.ai, after ' + after)
        print('userdata_exp.ai: the same, and mounts, after ' + after)


def fill():
    """/data full, half of it deleted, its free room given back to the disk, and the rest moved together: Android's daily work."""
    k = 0
    with contextlib.suppress(OSError):
        while True:
            with open('%s/full%d' % (lab.AT, k), 'wb') as f:
                f.write(os.urandom(MB) * 4)
                os.fsync(f.fileno())
            k += 1
    for i in range(0, k + 1, 2):
        with contextlib.suppress(FileNotFoundError):
            os.unlink('%s/full%d' % (lab.AT, i))
    os.sync()
    f = os.open(lab.AT, os.O_RDONLY)
    fcntl.ioctl(f, FITRIM, struct.pack('<QQQ', 0, (1 << 64) - 1, 0))
    moved = 0
    with contextlib.suppress(OSError):
        while moved < 200:
            fcntl.ioctl(f, GC, struct.pack('<I', 1))
            moved += 1
    os.close(f)
    print('/data filled with %d MB, half deleted, trimmed, %d segments cleaned' % (k * 4, moved))


def kept():
    """On a small disk that is split with the AI partition kept: a full /data; then a later change, refused by the tool, and what the
    kernel would do if it were asked all the same; last, the AI features switched off, as Android does it."""
    d = lab.Disk(lab.DISK)
    ai = Packages(gpt.read(d))
    gpt.change(d, layout.split(gpt.read(d), 0.3, least_user=1, least_ios=1)[0])
    t = gpt.read(d)
    dev = lab.android_data(t, make=True)
    lab.mount(dev)
    files = lab.fill(40, 9)
    fill()
    ai.look('a full /data')
    with mounted(ai.part, 'rw'):
        lab.run('mount', '-o', 'remount,ro', SEEN)
    print('Android\'s own way to mount the packages (to write, then read only): the partition is %s, its files %s' % (
        'the same' if ai.bytes() == ai.sum else 'written to by that', 'right' if ai.each() == ai.files else 'WRONG'))
    ai.sum = ai.bytes()
    new, size, wipe = layout.split(t, 0.5, least_user=1, least_ios=1)
    all_of_it = size + t.find(layout.AI).blocks
    try:
        lab.shrink(dev, all_of_it - layout.SEGMENT)
        raise RuntimeError('a volume of two devices was made smaller')
    except gpt.Refused as e:
        print('a later change without a wipe: REFUSED: %s (the table says a wipe is needed: %s)' % (e, wipe))
    if not wipe or lab.wrong(files):
        raise RuntimeError('the refusal')
    try:
        lab.close_data()
        dev = lab.android_data(t)
        v = lab.Disk(dev)
        f2fs.grow(v, v.blocks)
        raise RuntimeError('a volume of two devices was made larger')
    except gpt.Refused as e:
        print('grow: REFUSED: %s' % e)
    v.f.close()
    lab.mount(dev)
    for less in (0.05, 0.2, 0.9):       # what nobody may do on the phone
        print('asking the kernel all the same for %.2f GiB' % less)
        try:
            lab.ask(lab.size(dev) - int(less * layout.GIB))
            said = 'went through, %d blocks now' % lab.size(dev)
        except RuntimeError as e:
            said = str(e)
        lab.run('umount', lab.AT, ok=True)
        print('  %s; Android\'s check afterwards finds %s; wrong files after a restart: %s' % (
            said, 'nothing' if lab.check(dev) else 'ERRORS', lab.wrong(files) if lab.start(dev)[0] else 'does not mount'))
    ai.look('all that was asked of /data')
    lab.close_data()
    dev = lab.android_data(t, make=True)
    lab.mount(dev)
    p = '%s/%s' % (lab.AT, layout.AI)
    was = os.statvfs(lab.AT).f_bfree
    try:
        os.unlink(p)
        os.sync()
        f = os.open(lab.AT, os.O_RDONLY)
        fcntl.ioctl(f, FITRIM, struct.pack('<QQQ', 0, (1 << 64) - 1, 0))
        os.close(f)
        print('the file deleted, as Android does when its volume does not mount: %d more blocks free, the packages %s' % (
            os.statvfs(lab.AT).f_bfree - was, 'still there' if ai.bytes() == ai.sum else 'GONE'))
    except OSError as e:
        print('the file could not be deleted: ' + errno.errorcode[e.errno])
    lab.close_data()
    print('kept: RIGHT')
