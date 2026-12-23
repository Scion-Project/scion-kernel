# SPDX-License-Identifier: MIT-0
"""The tests of README.md's table."""
import fcntl
import hashlib
import json
import os
import random
import struct
import time

import f2fs
import gpt
import lab
import layout

HAS, TAKE = 0.2, 0.59           # GiB for iOS on the small disk: when /data is made, and after more is taken
SMALL = dict(least_user=1, least_ios=1, drop_ai=True)      # only a /data of userdata alone can change its size


def make_data(t):
    """/data made as Android makes it."""
    dev = lab.data(lab.DISK, t.find(layout.USER))
    lab.run('/system/bin/make_f2fs', *lab.MAKE, dev, android=True)
    return dev


def prepare():
    d = lab.Disk(lab.DISK)
    gpt.change(d, layout.split(gpt.read(d), HAS, **SMALL)[0])
    dev = make_data(gpt.read(d))
    lab.mount(dev)
    sums, files = lab.fill(40, 5), []
    while True:                 # full to the end, then all but a few files at the end deleted
        p, x = '%s/x%d' % (lab.AT, len(files)), os.urandom(1 << 20) * 2
        try:
            f = os.open(p, os.O_CREAT | os.O_WRONLY)
            os.write(f, x)
            os.fsync(f)
            os.close(f)
        except OSError:
            break
        files.append((p, hashlib.sha256(x).hexdigest()))
    end, far = lab.size(dev) - int((TAKE - HAS) * layout.GIB), []
    for p, h in files:
        f = os.open(p, os.O_RDONLY)
        r = fcntl.ioctl(f, lab.FIEMAP, struct.pack('<QQIIII', 0, 1 << 40, 0, 0, 4, 0) + bytes(224))
        os.close(f)
        if struct.unpack_from('<I', r, 20)[0] and struct.unpack_from('<Q', r, 40)[0] // 4096 >= end and len(far) < 3:
            far.append(p)
            sums[os.path.basename(p)] = h
    for p, _ in files:
        if p not in far:
            os.unlink(p)
    os.sync()
    with open(lab.AT + '/SUMS', 'w') as f:
        json.dump(sums, f)
    print('files at the end:', far)
    lab.close_data()


def take_from(d, dev, t):
    """On the mounted volume; the table after it."""
    new, size, _ = layout.split(t, TAKE, **SMALL)
    if lab.size(dev) > size:
        lab.shrink(dev, size - layout.SEGMENT)  # the kernel keeps what the volume had past its last whole segment
    lab.settle(dev)
    if lab.size(dev) > size:
        raise RuntimeError('the volume is still too large')
    gpt.change(d, new)


def give_back(d, path, has=HAS):
    """With nothing mounted: the table, then the volume."""
    now = gpt.Table(*gpt.read_copy(d, 1))
    gpt.change(d, layout.split(now, has, **SMALL)[0])
    part = gpt.read(d).find('userdata')
    dev = lab.data(path, part)
    v = lab.Disk(dev)
    f2fs.grow(v, part.blocks)
    v.f.close()
    lab.forget(dev)
    if not lab.check(dev):
        raise RuntimeError('fsck.f2fs after growing')
    return dev, part.blocks


def take():
    d = lab.Disk(lab.DISK)
    t = gpt.read(d)
    dev = lab.data(lab.DISK, t.find('userdata'))
    lab.mount(dev)
    lab.mark()                  # from here on the change is running
    take_from(d, dev, t)
    print('wrong files:', lab.wrong(lab.sums()), lab.size(dev), gpt.read(d).find('userdata').blocks)
    lab.close_data()


def give():
    d = lab.Disk(lab.DISK)
    dev, n = give_back(d, lab.DISK)
    print('mounts:', lab.start(dev)[0], 'wrong files:', lab.wrong(lab.sums()), lab.size(dev), n)
    lab.close_data()


class Record:
    """What QEMU's blklogwrites wrote: a block of facts, then for each operation its header and its data."""

    def __init__(self, path):
        self.f = open(path, 'rb')
        magic, _, n, self.unit = struct.unpack('<QQQI', self.f.read(28))
        if magic != 0x6a736677736872:
            raise RuntimeError('not a record')
        self.ops, at = [], self.unit
        for _ in range(n):
            self.f.seek(at)
            where, count, flags, _ = struct.unpack('<QQQQ', self.f.read(32))
            at += self.unit
            self.ops.append((where * self.unit, count * self.unit, flags, at))
            at += 0 if flags & 4 else count * self.unit

    def bytes(self, op):
        self.f.seek(op[3])
        return bytes(op[1]) if op[2] & 4 else self.f.read(op[1])


class Cut:
    """The disk as a cut left it, with later writes kept apart from it."""

    def __init__(self):
        with open('/tmp/cow', 'wb') as f:
            f.truncate(3 << 30)
        self.loop = lab.run('losetup', '-f').stdout.strip()
        lab.nodes()
        lab.run('losetup', self.loop, '/tmp/cow')
        with open('/sys/class/block/%s/size' % os.path.basename(lab.DISK)) as f:
            self.dev = lab.mapping('cut', '0 %s snapshot %s %s N 8' % (f.read().strip(), lab.DISK, self.loop))
        self.disk = lab.Disk(self.dev)

    def close(self):
        lab.close_data()
        self.disk.f.close()
        lab.run('dmsetup', 'remove', 'cut')
        lab.run('losetup', '-d', self.loop)
        os.unlink('/tmp/cow')


def put_back(d, t, supers):
    """The volume's two superblocks as they lay on the medium, still encrypted, before the change: no key is needed for this."""
    for i, b in enumerate(supers):
        d.write(t.find(layout.USER).start + i, b)


def after(others, sums, supers, back, full):
    """One cut: (what was found, whether all is right)."""
    c, said = Cut(), []
    try:
        p = gpt.read_copy(c.disk, 1)
        if p is None:
            return 'no whole primary table', False
        t = gpt.Table(*p)
        if [q.raw for q in t.parts if q.name not in (layout.USER, layout.IOS)] != others:
            return 'another partition changed', False
        new = t.find(layout.USER).blocks < full
        said.append('new table' if new else 'old table')
        dev = lab.data(c.dev, t.find(layout.USER))
        ok, mended = lab.start(dev)
        said += ['mended by Android\'s check'] if mended else []
        if not ok and not new:      # between the kernel's superblocks and its checkpoint: README.md
            lab.close_data()
            put_back(c.disk, t, supers)
            dev = lab.data(c.dev, t.find(layout.USER))
            ok = lab.start(dev)[0]
            said.append('does not mount; superblocks put back')
        if not ok:
            return ', '.join(said + ['DOES NOT MOUNT']), False
        n, blocks = lab.wrong(sums), lab.size(dev)
        said.append('%d wrong files, %d blocks' % (n, blocks))
        if n or blocks > t.find(layout.USER).blocks:
            return ', '.join(said), False
        if back:
            lab.settle(dev)
            lab.close_data()
            dev, want = give_back(c.disk, c.dev)
        else:
            if not new:
                take_from(c.disk, dev, t)
            else:
                gpt.change(c.disk, t)
            lab.close_data()
            want = gpt.read(c.disk).find(layout.USER).blocks
            dev = lab.data(c.dev, gpt.read(c.disk).find(layout.USER))
        ok = lab.start(dev)[0] and lab.wrong(sums) == 0 and lab.size(dev) <= want
        if ok:
            lab.run('umount', lab.AT)
            ok = lab.check(dev)
        return ', '.join(said + ['given back' if back else 'taken', 'right' if ok else 'WRONG']), ok
    except (RuntimeError, gpt.Refused) as e:
        return ', '.join(said + ['FAILED: %s' % e]), False
    finally:
        c.close()


def cuts(first=0, last=1 << 30):
    r, base, bad, tested, rnd = Record(lab.SECOND), lab.Disk(lab.DISK), 0, 0, random.Random(1)
    t = gpt.read(base)
    others = [q.raw for q in t.parts if q.name not in (layout.USER, layout.IOS)]
    full = t.find(layout.USER).blocks
    supers = [base.read(t.find(layout.USER).start + i) for i in (0, 1)]
    lab.run('mount', '-t', 'f2fs', '-o', 'ro', lab.data(lab.DISK, t.find(layout.USER)), lab.AT)     # the record begins from this disk
    sums = lab.sums()
    lab.close_data()
    out = os.open(lab.DISK, os.O_RDWR)
    since = []                  # (operation, what was there before it) since the last flush

    def one(i, what, back):
        nonlocal bad, tested
        if not first <= i <= last:
            return
        lab.forget(lab.DISK)
        words, ok = after(others, sums, supers, back, full)
        tested, bad = tested + 1, bad + (not ok)
        print(i, what, 'ok:' if ok else 'BAD:', words)
    for i, op in enumerate(r.ops):
        if op[2] & 1:
            since = []
        if not op[1]:
            continue
        # QEMU's NVMe disk does not know "on the medium before it is reported done" (FUA; no word of it in hw/nvme/ctrl.c), so the record
        # does not say it. f2fs asks for it for a checkpoint's last block: written right after a flush, where the write before ended.
        sure = i > 1 and r.ops[i - 1][2] & 1 and sum(r.ops[i - 2][:2]) == op[0]
        since.append((op[:2] + (op[2] | 2,) + op[3:] if sure else op, os.pread(out, op[1], op[0])))
        os.pwrite(out, r.bytes(op), op[0])
        for back in (0, 1) if len(since) == 1 else (i % 2,):     # both ways on where a write stands alone, else in turn
            one(i, 'cut', back)
        loose = [k for k, (q, _) in enumerate(since) if not q[2] & 2]
        lost = {k for k in loose if rnd.random() < .5}
        if len(since) > 1 and lost:
            for q, was in reversed(since):
                os.pwrite(out, was, q[0])
            for k, (q, _) in enumerate(since):
                if k not in lost:
                    os.pwrite(out, r.bytes(q), q[0])
            one(i, 'cut, %d of %d writes lost' % (len(lost), len(since)), 1 - i % 2)
            for q, _ in since:
                os.pwrite(out, r.bytes(q), q[0])
    print('cuts: %d, bad: %d' % (tested, bad))


def whole(gib=16):
    """On a disk as large as the phone's, the AI partition dropped: gib GiB more taken for iOS after the first split, once, without cuts, and given back."""
    d = lab.Disk(lab.DISK)
    gpt.change(d, layout.split(gpt.read(d), layout.ROOM, drop_ai=True)[0])
    t = gpt.read(d)
    dev = make_data(t)
    lab.mount(dev)
    files = lab.fill(300, 7)
    new, size, _ = layout.split(t, layout.ROOM + gib)
    at = time.monotonic()
    lab.shrink(dev, size - layout.SEGMENT)
    print('shrunk in %.1f s to %d, with %d for Android' % (time.monotonic() - at, lab.size(dev), size))
    lab.settle(dev)
    gpt.change(d, new)
    lab.close_data()
    dev = lab.data(lab.DISK, gpt.read(d).find(layout.USER))
    print('mounts:', lab.start(dev)[0], 'wrong files:', lab.wrong(files))
    lab.run('umount', lab.AT)
    print('nothing to mend:', lab.check(dev))
    lab.close_data()
    dev, n = give_back(d, lab.DISK, layout.ROOM)
    print('given back; mounts:', lab.start(dev)[0], 'wrong files:', lab.wrong(files), lab.size(dev), n)
    lab.close_data()


def order(writes=11):
    """The record of test `first`: between its two marks each block of the table is on the medium before the next is written."""
    r, d = Record(lab.SECOND), lab.Disk(lab.DISK)
    marks = [i for i, op in enumerate(r.ops) if op[:2] == (0, gpt.BS)]
    if len(marks) != 2:
        raise RuntimeError('%d marks, not two' % len(marks))
    seen, flushed = [], True
    for op in r.ops[marks[0] + 1:marks[1]]:
        at, n = op[0] // gpt.BS, op[1] // gpt.BS
        if op[1] and (at < 6 or at + n > d.blocks - 5):
            if n != 1 or not flushed:
                raise RuntimeError('block %d (%d) before the write in front of it was on the medium' % (at, n))
            seen.append(at)
            flushed = bool(op[2] & 2)
        flushed = flushed or bool(op[2] & 1)
    print('blocks written, each flushed before the next:', seen)
    if len(seen) != writes or not flushed:
        raise RuntimeError('%d writes, not %d' % (len(seen), writes))
    print('order: RIGHT')


TESTS = {'whole': whole, 'prepare': prepare, 'take': take, 'give': give, 'cuts': cuts, 'order': order}
