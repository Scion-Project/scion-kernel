# SPDX-License-Identifier: MIT-0
"""The first split as on the phone: split.py as it is, on a UFS disk of the phone's size, Android's shell doing the writing."""
import errno
import fcntl
import json
import os
import re
import stat
import struct
import subprocess
import sys

import gpt
import kept
import lab
import layout

SAVE, BLKDISCARD = '/tmp/save', 0x1277
NEW = '33' * 32 + '44' * 32
MARK = b'iOS, not Android\'s business. '
STUBS = {
    'su': 'shift\nexec sh -c "$1"', 'id': 'echo "uid=0(root)"', 'dumpsys': 'echo "  level: 80"', 'snapshotctl': 'echo "Update state: none"',
    'getprop': 'case $1 in ro.product.device) echo frankel ;; ro.build.id) echo CP4A.261205.008.B3 ;; ro.boot.flash.locked) echo 0 ;;\n'
               'sys.boot_completed) echo 1 ;; esac'}


def phone():
    """What Android has and this machine has not: names for the partitions, a battery, root."""
    lab.run('mount', '-o', 'bind', '/sys', '/android/sys')
    os.makedirs('/android/data/local/tmp', exist_ok=True)
    os.makedirs('/android/stub', exist_ok=True)
    for n, s in STUBS.items():
        with open('/android/stub/' + n, 'w') as f:
            f.write('#!/system/bin/sh\n' + s + '\n')
        os.chmod('/android/stub/' + n, 0o755)
    names()


def names():
    """/dev/block and by-name, from what the kernel found: {name: (first block, blocks)}."""
    os.makedirs('/dev/block/by-name', exist_ok=True)
    for n in os.listdir('/dev/block/by-name'):
        os.unlink('/dev/block/by-name/' + n)
    found = {}
    for d in os.listdir('/sys/class/block'):
        if not d.startswith('sd'):
            continue
        with open('/sys/class/block/%s/uevent' % d) as f:
            e = dict(line.strip().split('=', 1) for line in f)
        if os.path.exists('/dev/block/' + d):   # a partition's number is another one after the table was read again
            os.unlink('/dev/block/' + d)
        os.mknod('/dev/block/' + d, 0o600 | stat.S_IFBLK, os.makedev(int(e['MAJOR']), int(e['MINOR'])))
        if d.startswith(os.path.basename(lab.DISK)) and 'PARTNAME' in e:
            os.symlink('/dev/block/' + d, '/dev/block/by-name/' + e['PARTNAME'])
            with open('/sys/class/block/%s/start' % d) as a, open('/sys/class/block/%s/size' % d) as b:
                found[e['PARTNAME']] = (int(a.read()) // 8, int(b.read()) // 8)
    return found


def restart():
    """The kernel reads the table again, as at a start."""
    lab.run('blockdev', '--rereadpt', lab.DISK)
    return names()


def split(cmd, *a, real=False, fails=False):
    def go(*more):
        r = subprocess.run([sys.executable, '-B', '/lab/split.py', cmd, SAVE, '--adb', '/lab/adb', *a, *more],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return r.returncode, r.stdout
    r, out = go()
    if real and r == 0:
        r, out = go('--yes', re.search(r'--yes (\w+)$', out, re.M)[1])
    print('$ split.py', cmd, *a, '--yes' if real else '', '\n' + out)
    if bool(r) != fails:
        raise RuntimeError('split.py %s ended with %d' % (cmd, r))
    return out


def table():
    return gpt.read(lab.Disk(lab.DISK))


def erase():
    """What fastbootd does with `erase userdata` (AOSP, ext4_utils/wipe.cpp): all of it discarded, zeros in the first block."""
    f = os.open('/dev/block/by-name/userdata', os.O_RDWR)
    try:
        fcntl.ioctl(f, BLKDISCARD, struct.pack('<QQ', 0, os.lseek(f, 0, 2)))
    except OSError as e:        # fastbootd goes on too
        print('erase: no discard here (%s)' % errno.errorcode[e.errno])
    os.lseek(f, 0, 0)
    os.write(f, bytes(4096))
    os.fsync(f)
    os.close(f)


def first_start():
    """What Android then does (AOSP, fs_mgr.cpp and vold's MetadataCrypt.cpp): an empty first block means a new key, a new volume of the
    partitions' own sizes, and a mount. Then a second start, with its check."""
    with open('/dev/block/by-name/userdata', 'rb') as f:
        if any(f.read(4096)):
            raise RuntimeError('userdata does not look erased')
    t = table()
    dev = lab.android_data(t, NEW, make=True)
    want = sum(t.find(n).blocks for n in (layout.USER, layout.AI) if t.find(n))
    if not lab.mount(dev):
        raise RuntimeError('the new /data does not mount')
    files = lab.fill(200, 3)
    lab.run('umount', lab.AT)
    ok, mended = lab.start(dev)
    n, blocks = lab.wrong(files), lab.size(dev)
    v = os.statvfs(lab.AT)
    print('/data: mounts %s, mended %s, wrong files %d, volume %d blocks, its partitions %d; %.2f GiB, %.2f of them free' % (
        ok, mended, n, blocks, want, *(x * v.f_frsize / (1 << 30) for x in (v.f_blocks, v.f_bavail))))
    with open(lab.AT + '/SUMS', 'w') as f:
        json.dump(files, f)
    lab.run('umount', lab.AT)
    if not ok or n or blocks != want or not lab.check(dev):
        raise RuntimeError('the new /data is not right')
    lab.close_data()


def marks(t, write):
    """iOS's partition, its first and last MB: Android never writes there."""
    f = os.open(lab.DISK, os.O_RDWR)
    b = (MARK * 40000)[:1 << 20]
    for n in (layout.IOS,):
        p = t.find(n)
        for at in (p.start * 4096, (p.end + 1) * 4096 - len(b)):
            if write:
                os.pwrite(f, b, at)
            elif os.pread(f, len(b), at) != b:
                raise RuntimeError('something was written into ' + n)
    os.fsync(f)
    os.close(f)


def same(found, t):
    want = {p.name: (p.start, p.blocks) for p in t.parts}
    if found != want:
        raise RuntimeError('the kernel finds other partitions than planned')
    print('the kernel finds the %d partitions as planned' % len(want))


def first(drop=0):
    """The owner's whole order. With 1 for `drop` the AI partition goes."""
    phone()
    how = ('--drop-ai',) if drop else ()
    with open('/sys/class/block/%s/queue/discard_max_bytes' % os.path.basename(lab.DISK)) as f:
        print('discard:', f.read().strip())
    t = table()
    layout.stock(t, lab.Disk(lab.DISK).blocks)
    same(names(), t)
    ai = kept.Packages(t)
    dev = lab.android_data(t, make=True)
    lab.mount(dev)
    files = lab.fill(100, 1)
    v = os.statvfs(lab.AT)
    print('Google\'s /data: %.1f GiB, with %s' % (v.f_blocks * v.f_frsize / (1 << 30), [x for x in os.listdir(lab.AT) if x.startswith('userdata')]))
    os.sync()
    split('save')
    split('rehearse', real=True)
    # the split and the way back while Android runs, before anything is erased: nothing in /data is touched by either
    split('split', *how, real=True)
    split('split', *how, fails=True)
    split('restore', real=True)
    print('after the way back: wrong files:', lab.wrong(files))
    lab.close_data()
    same(restart(), t)
    ai.look('split and restore under a running Android')
    dev = lab.android_data(t)
    if not lab.start(dev)[0] or lab.wrong(files):
        raise RuntimeError('Google\'s /data after split and restore')
    was = os.readlink('/dev/block/by-name/userdata')
    os.unlink('/dev/block/by-name/userdata')
    os.symlink('/dev/block/%s1' % os.path.basename(lab.SECOND), '/dev/block/by-name/userdata')
    split('split', *how, fails=True)    # another unit
    os.unlink('/dev/block/by-name/userdata')
    os.symlink(was, '/dev/block/by-name/userdata')
    lab.mark()                          # between the two marks the record is the change itself: test order
    split('split', *how, real=True)
    lab.mark()
    lab.close_data()
    new = table()
    same(restart(), new)
    marks(new, True)
    erase()
    first_start()
    marks(new, False)
    print('nothing of Android\'s in iOS\'s partition')
    if not drop:
        ai.look('the split, the erasing and Android\'s first start')
    split('split', *how, fails=True)
    split('restore', real=True)
    same(restart(), t)
    erase()
    dev = lab.android_data(table(), make=True)
    print('all the way back: Google\'s /data mounts:', lab.mount(dev))
    lab.close_data()
    if not drop:
        ai.look('all the way back')
    print('first: RIGHT')


def android():
    """An empty phone split, and Android started on it: the disk another system is then put on (README.md)."""
    phone()
    ai = kept.Packages(table())
    split('save')
    split('split', real=True)
    restart()
    erase()
    first_start()
    ai.look('all of it')
    print('android: RIGHT')


def still():
    """Android's side of that disk after the other system ran: the table, /data and every file, the AI partition's too."""
    t, stock = table(), dict((n, (a, b)) for n, a, b in layout.STOCK)
    if any((p.start, p.end) != stock[p.name] for p in t.parts if p.name not in layout.OURS):
        raise RuntimeError('the table')
    kept.Packages(t)
    dev = lab.android_data(t, NEW)
    ok, mended = lab.start(dev)
    print('/data: mounts %s, mended %s, wrong files %d of %d' % (ok, mended, lab.wrong(lab.sums()), len(lab.sums())))
    if not ok or mended or lab.wrong(lab.sums()):
        raise RuntimeError('/data')
    lab.run('umount', lab.AT)
    if not lab.check(dev):
        raise RuntimeError('Android\'s check')
    print('still: RIGHT')


def firstcuts():
    """The table as each write of the change left it, given to the kernel as at a start; from there on, and back."""
    phone()
    d, t = lab.Disk(lab.DISK), table()
    split('save')
    states, turn, bad = [d.read(0, 6) + d.read(d.blocks - 5, 5)], 0, 0
    split('split')
    for cmd in ('split', 'restore'):
        c = gpt.Copy(d.blocks, states[-1])
        gpt.change(c, layout.split(t, layout.ROOM)[0] if cmd == 'split' else t)
        x = gpt.Copy(d.blocks, states[-1])
        for lba, b in c.log:
            x.write(lba, b)
            states.append(x.ends())
        turn = len(states) - 1 if cmd == 'split' else turn
    old, new = ({p.name: (p.start, p.blocks) for p in q.parts} for q in (t, layout.split(t, layout.ROOM)[0]))
    for i, s in enumerate(states):
        for on in ('split', 'restore'):
            for k in range(11):
                d.write(k if k < 6 else d.blocks - 11 + k, s[k * 4096:(k + 1) * 4096])
            found = restart()
            r = subprocess.run([sys.executable, '-B', '/lab/split.py', on, SAVE, '--adb', '/lab/adb'], stdout=subprocess.PIPE, text=True)
            if r.returncode == 0:
                split(on, real=True)
            end = d.read(0, 6) + d.read(d.blocks - 5, 5)
            ok = found in (old, new) and end == states[turn if on == 'split' else 0] and restart() == (new if on == 'split' else old)
            bad += not ok
            print('cut %d, then %s: starts with the %s table, %s' % (i, on, 'old' if found == old else 'new' if found == new else 'NO', 'right' if ok else 'BAD'))
    print('firstcuts: %d states, %d ways on, bad: %d' % (len(states), 2 * len(states), bad))
    if bad:
        raise RuntimeError('firstcuts')
