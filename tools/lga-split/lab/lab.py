# SPDX-License-Identifier: MIT-0
"""Inside the virtual machine: what every test needs. Runs the test named by its argument (README.md)."""
import errno
import fcntl
import glob
import hashlib
import json
import os
import random
import struct
import subprocess
import sys

import f2fs
import gpt
import layout

AT = '/mnt/a'
KEY = '11' * 32 + '22' * 32
# Android's own options for /data, less the ones that need its keys (inlinecrypt) or name a file of its own
OPTIONS = ('noatime,nosuid,nodev,discard,reserve_root=32768,reserve_node=8192,resgid=1065,fsync_mode=nobarrier,atgc,'
           'checkpoint_merge,compress_cache')
# vold's own for /data (AOSP, system/vold/fs/F2fs.cpp, android17-qpr2)
MAKE = ('-f', '-d1', '-g', 'android', '-O', 'compression', '-O', 'extra_attr', '-O', 'casefold', '-C', 'utf8', '-b', '4096')
RESIZE, BLKFLSBUF, FIEMAP = 0x4008f510, 0x1261, 0xC020660B


def unit(n):
    """A UFS device's unit by its number: the letters are given out in the order of finding, which is not always the same."""
    for d in glob.glob('/sys/class/block/sd?'):
        if os.path.realpath(d + '/device').endswith(':0:0:%d' % n):
            return '/dev/' + os.path.basename(d)
    return '/dev/nvme%dn1' % n


DISK, SECOND = unit(0), unit(1)


def run(*a, ok=False, android=False):
    if android:
        a = ('chroot', '/android') + a
    r = subprocess.run(a, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
    if r.returncode and not ok:
        raise RuntimeError('%s: %d %s' % (' '.join(a), r.returncode, r.stdout[-2000:]))
    return r


def nodes():
    for d in os.listdir('/sys/class/block'):
        with open('/sys/class/block/%s/dev' % d) as f:
            major, minor = map(int, f.read().split(':'))
        if not os.path.exists('/dev/' + d):
            os.mknod('/dev/' + d, 0o600 | 0o060000, os.makedev(major, minor))


def mapping(name, table):
    run('dmsetup', 'create', name, '--table', table)
    nodes()
    return '/dev/dm-' + run('dmsetup', 'info', '-c', '--noheadings', '-o', 'minor', name).stdout.strip()


class Disk(gpt.Disk):
    """A block device; each write is on the medium when it returns."""

    def __init__(self, path):
        f = open(path, 'r+b', buffering=0)
        super().__init__(f, os.lseek(f.fileno(), 0, 2) // gpt.BS)

    def write(self, lba, block):
        super().write(lba, block)
        os.fsync(self.f.fileno())


def forget(path):
    """The kernel's own copy of a device's blocks dropped, so that what is read next is what the medium has."""
    f = os.open(path, os.O_RDONLY)
    os.fsync(f)
    fcntl.ioctl(f, BLKFLSBUF)
    os.close(f)


def data(disk, part, name='ud', key=KEY):
    """userdata as Android opens it: encrypted below the filesystem, the counter starting at the partition's own first block."""
    return mapping(name, '0 %d default-key aes-xts-plain64 %s 0 %s %d 3 allow_discards sector_size:4096 iv_large_sectors' % (
        part.blocks * 8, key, disk, part.start * 8))


def mark():
    """A mark in the record of writes: the first block, which no change of a table touches, written with what it holds."""
    d = Disk(DISK)
    d.write(0, d.read(0))
    d.f.close()


def android_data(t, key=KEY, make=False):
    """/data as Android opens it on the table t: userdata, and with an AI partition that one too, each encrypted; with `make` a new volume,
    the AI partition a file in it (AOSP, system/vold/MetadataCrypt.cpp and fs/F2fs.cpp)."""
    dev, more = data(DISK, t.find(layout.USER), key=key), ()
    if t.find(layout.AI):
        more = ('-c', '%s@%s' % (data(DISK, t.find(layout.AI), 'ai', key), layout.AI))
    if make:
        said = run('/system/bin/make_f2fs', *MAKE, *more, dev, android=True).stdout
        if more:
            print('make_f2fs:', [x for x in said.splitlines() if 'liased' in x])
    return dev


def close_data():
    if os.path.ismount(AT):
        run('umount', AT)
    for n in ('ud', 'ai'):
        run('dmsetup', 'remove', n, ok=True)


def mount(dev):
    return run('mount', '-t', 'f2fs', '-o', OPTIONS, dev, AT, ok=True).returncode == 0


def start(dev):
    """As Android does it: its own check, then the mount."""
    r = run('/system/bin/fsck.f2fs', '-a', '-c', '10000', '--debug-cache', dev, android=True, ok=True)
    return mount(dev), 'write_checkpoint' in r.stdout


def check(dev):
    r = run('/system/bin/fsck.f2fs', '--dry-run', dev, android=True, ok=True)
    return r.returncode == 0 and '[Fail]' not in r.stdout and '[ASSERT]' not in r.stdout


def size(dev):
    forget(dev)
    d = Disk(dev)
    n = f2fs.read_super(d).blocks
    d.f.close()
    return n


def shrink(dev, blocks):
    """Asked of a volume of one device only."""
    forget(dev)
    d = Disk(dev)
    try:
        f2fs.one_device(f2fs.read_super(d))
    finally:
        d.f.close()
    ask(blocks)


def ask(blocks):
    """The kernel's own shrink, whatever the volume is. A size that is no whole number of segments it refuses at once, so it never gets one."""
    blocks = blocks // layout.SEGMENT * layout.SEGMENT
    f = os.open(AT, os.O_RDONLY)
    try:
        fcntl.ioctl(f, RESIZE, struct.pack('<Q', blocks))
    except OSError as e:
        raise RuntimeError('the ioctl: ' + errno.errorcode[e.errno])
    finally:
        os.close(f)


def settle(dev):
    """After the ioctl: small writes until neither checkpoint names a segment that is gone (f2fs.py, stale). Six changed segments fit
    in a checkpoint's list; more make the kernel write the whole list out to its table."""
    for k in range(8):
        os.sync()
        forget(dev)
        d = Disk(dev)
        s = f2fs.stale(d)
        d.f.close()
        if k and not s:
            return
        files = ['%s/.scion-settle%d' % (AT, i) for i in range(12)]
        for p in files:
            with open(p, 'wb') as f:
                f.write(os.urandom(1 << 20) * 2)
        os.sync()
        for p in files:
            os.unlink(p)
    raise RuntimeError('a checkpoint still names a segment that is gone')


def fill(mb, seed):
    r, left, sums, n = random.Random(seed), mb << 20, {}, 0
    while left > 0:
        x = r.randbytes(min(left, r.choice((200, 5000, 70000, 1 << 20, 3 << 20))))
        name = 'd%d/f%d' % (n % 37, n)
        os.makedirs(os.path.dirname(AT + '/' + name), exist_ok=True)
        with open(AT + '/' + name, 'wb') as f:
            f.write(x)
        sums[name] = hashlib.sha256(x).hexdigest()
        left, n = left - max(len(x), 4096), n + 1
    return sums


def sums():
    with open(AT + '/SUMS') as f:
        return json.load(f)


def wrong(want):
    n = 0
    for name, h in want.items():
        try:
            with open(AT + '/' + name, 'rb') as f:
                n += hashlib.sha256(f.read()).hexdigest() != h
        except OSError:
            n += 1
    return n


if __name__ == '__main__':
    with open('/proc/cmdline') as cmdline:
        if ' lab=' not in cmdline.read():
            sys.exit('this writes to %s: it runs in the virtual machine of vm.sh only' % DISK)
    import first
    import kept
    import tests
    nodes()
    test, *numbers = sys.argv[1].split(':')
    dict(tests.TESTS, first=first.first, firstcuts=first.firstcuts, android=first.android, still=first.still, kept=kept.kept)[test](*map(int, numbers))
