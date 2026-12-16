#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""hfs-grow-test.py: hfs-grow.py against volumes mkfs.hfsplus makes (hfsprogs), each checked by fsck.hfsplus after.

The iOS 27 root is made as a 32 GiB HFSX volume and flash.sh used to write it to USERDATA as it was, so a 64 GB S9 had about
20 GiB of USERDATA iOS never saw (scion-installer issue 16). These tests make small volumes the way build-full-root.sh makes
the root (newfs_hfs -s -J -b 4096), grow them, and ask fsck whether the result is a sound volume of the new size:
  - grown with the bitmap's last extent lengthened, and with a new extent taken from the new space;
  - grown to tens of GiB (sparse), past what one bitmap block covers many times over;
  - --fit takes 64 MiB off USERDATA's size (the kernel's console log lives in its last 4 MiB + 4 KiB) and rounds down to
    whole 64 MiB pieces (what fastflash-root.py writes);
  - refused, with the image byte for byte unchanged: smaller, unaligned, not cleanly unmounted, journal not empty, not HFS.
Without mkfs.hfsplus and fsck.hfsplus (apt-get install hfsprogs) it says so and fails, unless HFS_GROW_TEST_SKIP=1.
"""
import hashlib
import importlib.util
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('hfs_grow', os.path.join(HERE, 'hfs-grow.py'))
hg = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hg)

MKFS = shutil.which('mkfs.hfsplus') or ('/usr/sbin/mkfs.hfsplus' if os.path.exists('/usr/sbin/mkfs.hfsplus') else None)
FSCK = shutil.which('fsck.hfsplus') or ('/usr/sbin/fsck.hfsplus' if os.path.exists('/usr/sbin/fsck.hfsplus') else None)
MIB = 1 << 20
fails = 0


def ok(cond, what):
    global fails
    print(('ok   ' if cond else 'FAIL ') + what)
    if not cond:
        fails += 1


def mkvol(path, size):
    with open(path, 'wb') as f:
        f.truncate(size)
    subprocess.run([MKFS, '-s', '-J', '-b', '4096', '-v', 'IOSROOT', path], check=True, capture_output=True)


def fsck(path):
    p = subprocess.run([FSCK, '-n', '-f', path], capture_output=True, text=True)
    return p.returncode == 0 and 'appears to be OK' in p.stdout, p.stdout + p.stderr


def header(path, at=1024):
    with open(path, 'rb') as f:
        f.seek(at)
        vh = f.read(512)
    total, free = struct.unpack('>II', vh[44:52])
    return vh, total, free


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(MIB), b''):
            h.update(b)
    return h.hexdigest()


def run(*args):
    return subprocess.run([sys.executable, os.path.join(HERE, 'hfs-grow.py'), *args], capture_output=True, text=True)


def grown(tmp, name, start, end, fit=None):
    img = os.path.join(tmp, name)
    mkvol(img, start)
    _, total0, free0 = header(img)
    p = run('--fit', str(fit), img) if fit else run(img, str(end))
    ok(p.returncode == 0, '%s: %d MiB -> %d MiB: hfs-grow.py exit 0 (%s)' % (name, start // MIB, end // MIB, p.stdout.strip() or p.stderr.strip()))
    ok(os.path.getsize(img) == end, '%s: the image is %d bytes' % (name, end))
    vh, total, free = header(img)
    alt, _, _ = header(img, end - 1024)
    ok(total * 4096 == end, '%s: totalBlocks %d covers the image' % (name, total))
    ok(alt == vh, '%s: the alternate header 1024 bytes before the end is the volume header' % name)
    bitmap_blocks = struct.unpack('>I', vh[124:128])[0]
    ok(bitmap_blocks * 4096 * 8 >= total, '%s: the bitmap (%d blocks) has a bit for every block' % (name, bitmap_blocks))
    added_bitmap = bitmap_blocks - 1 if total0 <= 4096 * 8 else None
    if added_bitmap is not None:
        ok(free == free0 + (total - total0) - added_bitmap, '%s: freeBlocks %d = before + new blocks - new bitmap blocks' % (name, free))
    good, out = fsck(img)
    ok(good, '%s: fsck.hfsplus finds the grown volume sound' % name)
    if not good:
        print(out)
    os.unlink(img)
    return vh


def refused(tmp, name, start, args, spoil=None):
    img = os.path.join(tmp, name)
    mkvol(img, start)
    if spoil:
        spoil(img)
    before = sha(img)
    p = run(*[a if a != 'IMG' else img for a in args])
    ok(p.returncode != 0 and 'nothing was written' in p.stderr, '%s: refused (%s)' % (name, p.stderr.strip()))
    ok(sha(img) == before, '%s: the image is byte for byte as it was' % name)
    os.unlink(img)


def poke(off, data):
    def f(img):
        with open(img, 'r+b') as fh:
            fh.seek(off)
            fh.write(data)
    return f


def clear_unmounted(img):
    with open(img, 'r+b') as fh:
        fh.seek(1024 + 4)
        (a,) = struct.unpack('>I', fh.read(4))
        fh.seek(1024 + 4)
        fh.write(struct.pack('>I', a & ~hg.ATTR_UNMOUNTED))


def dirty_journal(img):
    """A journal header with start != end, as a volume detached with transactions not yet replayed has."""
    with open(img, 'r+b') as fh:
        fh.seek(1024 + 12)
        (jib,) = struct.unpack('>I', fh.read(4))
        fh.seek(jib * 4096)
        (flags,) = struct.unpack('>I', fh.read(4))
        fh.seek(jib * 4096)
        fh.write(struct.pack('>I', flags & ~4))         # the journal is initialised (mkfs.hfsplus leaves it to the first mount)
        fh.seek(jib * 4096 + 36)
        joff, jsize = struct.unpack('>QQ', fh.read(16))
        fh.seek(joff)
        fh.write(struct.pack('>IIQQQII', hg.JOURNAL_MAGIC, 0x12345678, 512, 512 + 4096, jsize, 4096, 0))


def main():
    if not (MKFS and FSCK):
        print('hfs-grow-test.py: needs mkfs.hfsplus and fsck.hfsplus (apt-get install hfsprogs)')
        return 0 if os.environ.get('HFS_GROW_TEST_SKIP') == '1' else 1
    ok(hg.fit(55767969792) == 830 * hg.CHUNK, '--fit: a 64 GB S9 USERDATA (13615227 blocks) gives 830 pieces of 64 MiB (51.9 GiB)')
    ok(hg.fit(2 * hg.CHUNK - 1) == 0 and hg.fit(2 * hg.CHUNK) == hg.CHUNK, '--fit: rounds down to whole 64 MiB pieces')
    herolog = 4 * MIB + 4096                    # xnu bsd/dev/herolte_ufs.c: the console log ring + its header block
    for ud in (55767969792, 2 * hg.CHUNK, 2 * hg.CHUNK + 4095 * 4096, 123456 * 4096 * 16):
        ok(hg.fit(ud) <= ud - herolog, '--fit: USERDATA of %d bytes: the volume (%d) stays clear of the console log at its end' % (ud, hg.fit(ud)))
    with tempfile.TemporaryDirectory() as tmp:
        grown(tmp, 'same-bitmap', 64 * MIB, 96 * MIB)                 # 24576 blocks: the first bitmap block still covers them
        grown(tmp, 'new-extent', 64 * MIB, 512 * MIB)                 # 131072 blocks: 4 bitmap blocks, 3 taken from the new space
        grown(tmp, 'fit', 64 * MIB, 3 * hg.CHUNK, fit=4 * hg.CHUNK + 12345 * 4096)
        grown(tmp, 'sparse-40g', 1024 * MIB, 40 << 30)                # 10485760 blocks: 320 bitmap blocks
        img = os.path.join(tmp, 'twice')
        mkvol(img, 64 * MIB)
        ok(run(img, str(256 * MIB)).returncode == 0 and run(img, str(1024 * MIB)).returncode == 0, 'twice: grown, then grown again')
        ok(fsck(img)[0] and header(img)[1] * 4096 == 1024 * MIB, 'twice: fsck finds a sound 1 GiB volume')
        ok(run(img, str(1024 * MIB)).returncode == 0 and fsck(img)[0], 'twice: growing to the size it has is a no-op')
        p = run('--fit', str(512 * MIB), img)
        ok(p.returncode == 0 and os.path.getsize(img) == 1024 * MIB, '--fit smaller than the volume: left as it is')
        os.unlink(img)
        refused(tmp, 'smaller', 128 * MIB, ['IMG', str(64 * MIB)])
        refused(tmp, 'unaligned', 64 * MIB, ['IMG', str(128 * MIB + 512)])
        refused(tmp, 'not-unmounted', 64 * MIB, ['IMG', str(128 * MIB)], clear_unmounted)
        refused(tmp, 'journal-not-empty', 64 * MIB, ['IMG', str(128 * MIB)], dirty_journal)
        refused(tmp, 'not-hfs', 64 * MIB, ['IMG', str(128 * MIB)], poke(1024, b'XX'))
    print('hfs-grow-test: %s' % ('all passed' if not fails else '%d FAILED' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
