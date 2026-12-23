# SPDX-License-Identifier: MIT-0
"""Where split.py works: a Pixel 10 over adb with root, or a disk image."""
import contextlib
import hashlib
import os
import re
import shlex
import stat
import subprocess
import tempfile

import gpt
from gpt import BS, Refused

HERE = os.path.dirname(os.path.abspath(__file__))
MODEL, BUILDS = 'frankel', ('CP4A.261205.008.B3',)     # the builds whose table and way of making /data were looked at
BATTERY = 60
THERE = '/data/local/tmp/scion-split'


def sha(b):
    return hashlib.sha256(b).hexdigest()


class Place:
    """The two ends of LUN 0, and one way to write them. `disk` names it, `blocks` is its size."""
    HEAD, TAIL = 6, 5

    def ends(self):
        return self.read(0, self.HEAD) + self.read(self.blocks - self.TAIL, self.TAIL)

    def now(self):
        """The two ends as a disk whose writes stay in memory."""
        return gpt.Copy(self.blocks, self.ends())


class Image(Place):
    def __init__(self, path):
        self.disk = path
        with self.open('rb') as f:
            self.blocks = f.seek(0, 2) // BS

    @contextlib.contextmanager
    def open(self, how):
        """What was opened is looked at, not the name again."""
        with open(self.disk, how) as f:
            s = os.fstat(f.fileno())
            if not stat.S_ISREG(s.st_mode) or s.st_size % BS:
                raise Refused('%s is not a plain file of whole 4096-byte blocks' % self.disk)
            yield f

    def read(self, lba, n):
        with self.open('rb') as f:
            return gpt.Disk(f, self.blocks).read(lba, n)

    def write(self, writes, before, after):
        with self.open('r+b') as f:
            for lba, block in writes:
                gpt.Disk(f, self.blocks).write(lba, block)
                f.flush()
                os.fsync(f.fileno())


class Phone(Place):
    def __init__(self, adb='adb', build=None):
        self.adb, self.builds = [adb], (build,) if build else BUILDS
        found = [line.split()[0] for line in self.run('devices', '-l').decode().splitlines() if 'device:%s' % MODEL in line.split()]
        if len(found) != 1:
            raise Refused('%d phones that say they are a Pixel 10 (%s) are on the cable, not one' % (len(found), MODEL))
        self.adb += ['-s', found[0]]
        self.check()
        self.find()

    def run(self, *a):
        r = subprocess.run([*self.adb, *a], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if r.returncode:
            raise Refused('%s: %s' % (' '.join(a)[:60], (r.stderr or r.stdout).decode(errors='replace').strip()[-300:] or 'failed'))
        return r.stdout

    def sh(self, command, root=False):
        return self.run('shell', '-T', 'su -c ' + shlex.quote(command) if root else command)

    def text(self, command, root=False):
        return self.sh(command, root).decode(errors='replace').strip()

    def check(self):
        prop = {k: self.text('getprop ' + k) for k in ('ro.product.device', 'ro.build.id', 'ro.boot.flash.locked', 'sys.boot_completed')}
        if prop['ro.product.device'] != MODEL:
            raise Refused('this is a %s, not a Pixel 10 (%s)' % (prop['ro.product.device'] or 'phone without a name', MODEL))
        if prop['ro.build.id'] not in self.builds:
            raise Refused('build %s is not %s. If its table was looked at: --build %s' % (
                prop['ro.build.id'], ' or '.join(self.builds), prop['ro.build.id']))
        if prop['ro.boot.flash.locked'] != '0':
            raise Refused('the boot loader is locked')
        if prop['sys.boot_completed'] != '1':
            raise Refused('Android has not finished starting')
        level = re.search(r'^\s*level: (\d+)$', self.text('dumpsys battery'), re.M)
        if not level or int(level[1]) < BATTERY:
            raise Refused('the battery is at %s %%; at least %d is wanted' % (level[1] if level else '?', BATTERY))
        if not re.search(r'\buid=0\b', self.text('id', root=True)):
            raise Refused('no root')
        if not re.search(r'^Update state: none$', self.text('snapshotctl dump', root=True), re.M):
            raise Refused('an update of Android is not finished: let it finish, restart, and begin again')

    def find(self):
        """The disk userdata is on: by the partition's name, never by a letter somebody typed."""
        part = os.path.basename(self.text('readlink -f /dev/block/by-name/userdata', root=True))
        if not re.fullmatch(r'sd[a-z]\d+', part):
            raise Refused('userdata is %s, not a partition of a UFS unit' % (part or 'missing'))
        name = part[:3]
        self.disk = '/dev/block/' + name
        lun = os.path.basename(self.text('readlink -f /sys/class/block/%s/device' % name, root=True))
        if not re.fullmatch(r'\d+:0:0:0', lun):
            raise Refused('userdata is on unit %s, not on LUN 0' % lun)
        sectors, size = (int(self.text('cat /sys/class/block/%s/%s' % (name, x), root=True)) for x in ('size', 'queue/logical_block_size'))
        if size != BS or sectors % 8:
            raise Refused('the unit\'s blocks have %d bytes, not %d' % (size, BS))
        self.blocks = sectors // 8

    def read(self, lba, n):
        b = self.sh('blockdev --flushbufs %s; dd if=%s bs=%d skip=%d count=%d 2>/dev/null' % (self.disk, self.disk, BS, lba, n), root=True)
        if len(b) != n * BS:
            raise Refused('blocks %d to %d could not be read' % (lba, lba + n - 1))
        return b

    def write(self, writes, before, after):
        """All of it is on the phone, and checked there, before phone-write.sh writes the first block."""
        self.sh('rm -rf %s; mkdir %s' % (THERE, THERE))
        with tempfile.TemporaryDirectory() as d:
            files = {'new': b''.join(b for _, b in writes), 'before': before.encode(), 'after': after.encode(),
                     'list': ''.join('%d %s\n' % (lba, sha(b)) for lba, b in writes).encode()}
            with open(os.path.join(HERE, 'phone-write.sh'), 'rb') as f:
                files['phone-write.sh'] = f.read()
            for name, b in files.items():
                with open(os.path.join(d, name), 'wb') as f:
                    f.write(b)
                self.run('push', os.path.join(d, name), '%s/%s' % (THERE, name))
                if self.sh('cat %s/%s' % (THERE, name)) != b:
                    raise Refused('%s did not reach the phone whole. Nothing was written' % name)
        said = self.text('sh %s/phone-write.sh %s %d %s > %s/log 2>&1 < /dev/null; cat %s/log' % (
            THERE, self.disk, self.blocks, THERE, THERE, THERE), root=True)
        if said != 'WRITTEN: %d blocks' % len(writes):
            raise Refused('the phone says: %s. Unless it says that nothing was written: do not restart it, and run the same command again '
                          'or "restore"; each looks first at what is there' % (said or 'nothing'))
