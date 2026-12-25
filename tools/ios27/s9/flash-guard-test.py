#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""flash-guard-test.py: the iOS 27 install tools (flash.sh, fastflash-root.py, s9guard.py) against a pretend Galaxy S9 in TWRP
whose partition table is bent in every way this test knows. Fault injection for issue 436: EFS, RADIO and the rest are never
written, whatever the by-name links say.

The pretend phone is a directory: dev/block/sdaN files (sparse) and dev/block/by-name links, as TWRP has them. A pretend adb
(written into the scratch directory) runs each `adb shell` command with sh on this computer, with /dev/block and /tmp moved
into the directory, and getprop and blockdev stand-ins on PATH. Nothing here touches a real device.

What it proves, for the boot write and the root write:
  - a sound table: only BOOT (or USERDATA) changes, every protected partition byte for byte as before;
  - refused before any write, every partition byte for byte as before: BOOT's or USERDATA's link to the device of EFS,
    RADIO, RECOVERY and others; BOOT and USERDATA on one device; EFS's and the target's links swapped (caught by the
    device's own GPT name, /sys/class/block/DEV/uevent PARTNAME); RADIO's and RECOVERY's swapped; a link to a link that
    ends at EFS; EFS (or RADIO, RECOVERY, the target) missing from the table; a target whose own name is EFS or unknown;
    a BOOT or USERDATA whose size is not that partition's; a link that leaves /dev/block;
  - the phone is an S9 (starlte) or an S9+ (star2lte), nothing else, and a BOOT image made for one is refused on the other;
  - a protected partition that changes during the write is reported as a failure (exit status not 0, "PROTECTED").
Needs bash, python3, sha256sum and shasum (perl's, on Linux).
"""
import hashlib
import os
import shutil
import stat
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FLASH = os.path.join(HERE, 'flash.sh')
GUARD = os.path.join(HERE, '..', 'fullroot', 's9guard.py')
MIB = 1 << 20
# the S9's names that matter here (sizes small, or sparse where the tools check them)
TABLE = [('BOOT', 46 * MIB), ('RECOVERY', 50 * MIB), ('EFS', 20 * MIB), ('SEC_EFS', 1 * MIB), ('CPEFS', 1 * MIB),
         ('RADIO', 40 * MIB), ('CP_DEBUG', 1 * MIB), ('PARAM', 8 * MIB), ('UP_PARAM', 4 * MIB), ('PERSISTENT', 1 * MIB),
         ('STEADY', 1 * MIB), ('KEYSTORAGE', 1 * MIB), ('DTB', 4 * MIB), ('DTBO', 4 * MIB), ('SYSTEM', 64 * MIB),
         ('USERDATA', 9 << 30)]

FAKE_ADB = r'''#!/usr/bin/env python3
import os, re, shutil, subprocess, sys
R = os.environ['FAKE_PHONE']
args = sys.argv[1:]
if args[:1] == ['-s']:
    args = args[2:]
def move(cmd):
    return cmd.replace('/tmp/', '\0T\0').replace('/dev/block', R + '/dev/block').replace('/sys/class', R + '/sys/class') \
        .replace('\0T\0', R + '/tmp/')
def run(cmd, binary=False):
    env = dict(os.environ, PATH=R + '/bin:' + os.environ['PATH'])
    p = subprocess.run(['sh', '-c', move(cmd)], capture_output=True, env=env)
    tamper = os.environ.get('FAKE_TAMPER')
    if tamper and 'of=' in cmd:                      # a write elsewhere also changes a protected partition
        with open(R + '/dev/block/' + tamper, 'r+b') as f:
            f.write(b'tampered')
    out = p.stdout if binary else p.stdout.replace(R.encode(), b'')
    sys.stdout.buffer.write(out); sys.stderr.buffer.write(p.stderr)
    return p.returncode
c = args[0]
if c == 'get-state': print('recovery'); sys.exit(0)
if c == 'get-serialno': print('FAKE'); sys.exit(0)
if c in ('kill-server', 'start-server', 'reboot'): sys.exit(0)
if c == 'push': shutil.copyfile(args[1], move(args[2])); print('1 file pushed'); sys.exit(0)
if c in ('shell', 'exec-out'): sys.exit(run(' '.join(args[1:]), c == 'exec-out'))
sys.exit('fake adb: %s?' % c)
'''


def sha(path):
    """SHA-256 of the file's data regions and where they are (USERDATA is 9 GiB of hole: read only what is there)."""
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        end = os.fstat(f.fileno()).st_size
        pos = 0
        while pos < end:
            try:
                pos = os.lseek(f.fileno(), pos, os.SEEK_DATA)
                stop = os.lseek(f.fileno(), pos, os.SEEK_HOLE)
            except OSError:
                break
            f.seek(pos)
            h.update(b'@%d:' % pos)
            while pos < stop:
                b = f.read(min(MIB, stop - pos))
                h.update(b)
                pos += len(b)
    h.update(b'end %d' % end)
    return h.hexdigest()


class Phone:
    def __init__(self, root, device='starlte'):
        self.r = root
        self.blk = os.path.join(root, 'dev', 'block')
        self.byname = os.path.join(self.blk, 'by-name')
        os.makedirs(self.byname)
        os.makedirs(os.path.join(root, 'tmp'))
        b = os.path.join(root, 'bin')
        os.makedirs(b)
        self.dev = {}
        for i, (name, size) in enumerate(TABLE):
            d = 'sda%d' % (i + 1)
            with open(os.path.join(self.blk, d), 'wb') as f:
                f.truncate(size)
                f.seek(0)
                f.write(hashlib.sha256(name.encode()).digest() * 64)
            self.dev[name] = d
            self.link(name, d)
            self.partname(d, name)
        self.script(os.path.join(b, 'getprop'), '#!/bin/sh\necho %s\n' % device)
        self.script(os.path.join(b, 'blockdev'), '#!/bin/sh\n[ "$1" = --getsize64 ] && exec python3 -c '
                    '"import os,sys; print(os.path.getsize(os.path.realpath(sys.argv[1])))" "$2"\nexit 1\n')
        self.adb = os.path.join(root, 'adb')
        self.script(self.adb, FAKE_ADB)

    @staticmethod
    def script(path, text):
        with open(path, 'w') as f:
            f.write(text)
        os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    def partname(self, d, name):
        u = os.path.join(self.r, 'sys', 'class', 'block', d)
        os.makedirs(u, exist_ok=True)
        with open(os.path.join(u, 'uevent'), 'w') as f:
            f.write('MAJOR=259\nDEVNAME=%s\nDEVTYPE=partition\n' % d + ('PARTNAME=%s\n' % name if name else ''))

    def link(self, name, target):
        p = os.path.join(self.byname, name)
        if os.path.lexists(p):
            os.unlink(p)
        if target is not None:
            os.symlink(target if target.startswith('/') else os.path.join(self.blk, target), p)

    def hashes(self):
        return {d: sha(os.path.join(self.blk, d)) for d in sorted(os.listdir(self.blk)) if d.startswith('sda')}

    def flash(self, *args, env=None):
        e = dict(os.environ, FAKE_PHONE=self.r, ADB=self.adb, ERASE='yes', KEEP_SIZE='1', TMPDIR=self.r + '/tmp')
        e.update(env or {})
        return subprocess.run(['bash', FLASH, 'FAKE', *args], capture_output=True, text=True, env=e)


fails = 0


def ok(cond, what, p=None):
    global fails
    print(('ok   ' if cond else 'FAIL ') + what)
    if not cond:
        fails += 1
        if p is not None:
            print(p.stdout[-1500:], p.stderr[-1500:])


def image(tmp, name, size, data):
    path = os.path.join(tmp, name)
    with open(path, 'wb') as f:
        f.truncate(size)
        f.write(data)
    return path


def case(tmp, what, kind, bend=None, env=None, expect='refused', device='starlte', data=b'NEW BOOT '):
    root = tempfile.mkdtemp(dir=tmp)
    ph = Phone(root, device)
    if bend:
        bend(ph)
    img = image(tmp, 'boot.img', 3 * MIB, data * 1000) if kind == 'boot' else \
        image(tmp, 'root.img', 128 * MIB, b'H+ NEW ROOT ' * 100000)
    before = ph.hashes()
    p = ph.flash(kind, img, env=env)
    after = ph.hashes()
    changed = sorted(d for d in before if before[d] != after[d])
    names = {v: k for k, v in ph.dev.items()}
    if expect == 'refused':
        ok(p.returncode != 0 and not changed, '%s %s: refused, nothing written (%s)' % (kind, what, (p.stderr.strip().splitlines() or ['?'])[-1][:150]), p)
    elif expect == 'tamper':
        ok(p.returncode != 0 and 'PROTECTED' in (p.stdout + p.stderr),
           '%s %s: the changed protected partition is reported (%s)' % (kind, what, (p.stderr.strip().splitlines() or ['?'])[-1][:110]), p)
    else:
        want = [ph.dev[expect]]
        ok(p.returncode == 0 and changed == want, '%s %s: only %s written (changed: %s)' % (
            kind, what, expect, ', '.join(names.get(d, d) for d in changed) or 'nothing'), p)
    shutil.rmtree(root)
    for f in ('boot.img', 'root.img'):
        for g in os.listdir(tmp):
            if g.startswith(f):
                os.unlink(os.path.join(tmp, g))


def main():
    for tool in ('bash', 'sha256sum', 'shasum'):
        if not shutil.which(tool):
            print('flash-guard-test.py: needs %s' % tool)
            return 1
    with tempfile.TemporaryDirectory() as tmp:
        for kind, target in (('boot', 'BOOT'), ('root', 'USERDATA')):
            case(tmp, 'on a sound table', kind, expect=target)
            other = 'USERDATA' if target == 'BOOT' else 'BOOT'
            for victim in ('EFS', 'RADIO', 'RECOVERY', 'SEC_EFS', 'CPEFS', 'PARAM', 'KEYSTORAGE', 'SYSTEM'):
                case(tmp, 'with its link to %s\'s device' % victim, kind, lambda ph, v=victim: ph.link(target, ph.dev[v]))
            case(tmp, 'with BOOT and USERDATA on one device', kind, lambda ph: ph.link(other, ph.dev[target]))
            case(tmp, 'with EFS\'s and %s\'s links swapped' % target, kind,
                 lambda ph: (ph.link(target, ph.dev['EFS']), ph.link('EFS', ph.dev[target])))
            case(tmp, 'with its link to a link to EFS', kind, lambda ph: ph.link(target, os.path.join(ph.byname, 'EFS')))
            case(tmp, 'with EFS\'s device also under the name RADIO', kind, lambda ph: ph.link('RADIO', ph.dev['EFS']))
            for gone in ('EFS', 'RADIO', 'RECOVERY', target):
                case(tmp, 'with no %s in the table' % gone, kind, lambda ph, g=gone: ph.link(g, None))
            case(tmp, 'with its link outside /dev/block', kind, lambda ph: ph.link(target, '/proc/self/fd/1'))
            case(tmp, 'with its device\'s own partition name EFS', kind, lambda ph: ph.partname(ph.dev[target], 'EFS'))
            case(tmp, 'with its device\'s own partition name unknown', kind, lambda ph: ph.partname(ph.dev[target], None))
            case(tmp, 'with RADIO\'s and RECOVERY\'s links swapped', kind,
                 lambda ph: (ph.link('RADIO', ph.dev['RECOVERY']), ph.link('RECOVERY', ph.dev['RADIO'])))
            case(tmp, 'when a protected partition changes during the write', kind, env={'FAKE_TAMPER': 'sda3'},
                 expect='tamper')
        # the board: an S9 or an S9+, and a BOOT image that names the other one is refused; one that names none (Android's) is not
        s9, plus = b'APPLE TREE starlte-entry\0', b'APPLE TREE star2lte-entry\0'
        for kind, target in (('boot', 'BOOT'), ('root', 'USERDATA')):
            for device in ('star2lte', 'star2ltexx', 'starltexx'):
                case(tmp, 'on a %s' % device, kind, expect=target, device=device)
            for device in ('star2qlte', 'starqlte', 'crownlte', 'xstarlte', ''):
                case(tmp, 'on a phone that says %r' % device, kind, device=device)
            case(tmp, 'on a star2lte with its link to EFS\'s device', kind, lambda ph: ph.link(target, ph.dev['EFS']),
                 device='star2lte')
        case(tmp, 'of the S9 on an S9', 'boot', expect='BOOT', data=s9)
        case(tmp, 'of the S9+ on an S9+', 'boot', expect='BOOT', device='star2lte', data=plus)
        case(tmp, 'of the S9+ on an S9', 'boot', data=plus)
        case(tmp, 'of the S9 on an S9+', 'boot', device='star2lte', data=s9)
        case(tmp, 'that names both boards', 'boot', data=s9 + plus)
        case(tmp, 'with BOOT a 1 MiB partition', 'boot', lambda ph: ph.link('BOOT', ph.dev['SEC_EFS']))
        case(tmp, 'with USERDATA the 64 MiB SYSTEM', 'root', lambda ph: (ph.link('USERDATA', ph.dev['SYSTEM']),
                                                                        ph.link('SYSTEM', None)))
        # s9guard on its own: only BOOT and USERDATA can be asked for
        root = tempfile.mkdtemp(dir=tmp)
        ph = Phone(root)
        env = dict(os.environ, FAKE_PHONE=root)
        for name in ('EFS', 'RADIO', 'RECOVERY', 'SYSTEM', 'boot', 'BOOT/../EFS'):
            p = subprocess.run([sys.executable, GUARD, ph.adb, 'resolve', name], capture_output=True, text=True, env=env)
            ok(p.returncode == 1 and 'refused' in p.stderr, 's9guard resolve %s: refused' % name, p)
        p = subprocess.run([sys.executable, GUARD, ph.adb, 'hashes'], capture_output=True, text=True, env=env)
        ok(p.returncode == 0 and len(p.stdout.split('\n')) >= 14 and p.stdout.startswith('EFS '),
           's9guard hashes: each protected partition the table has', p)
    print('flash-guard-test: %s' % ('all passed' if not fails else '%d FAILED' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
