#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""hfs-own-test.py: hfs-own.py against a journaled volume mkfs.hfsplus makes (hfsprogs): its own root-level files
(/.journal, /.journal_info_block) read, changed and checked, and fsck.hfsplus clean after."""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, 'hfs-own.py')
fails = 0


def run(*a):
    p = subprocess.run([sys.executable, TOOL] + list(a), capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def check(cond, what):
    global fails
    print(('ok   ' if cond else 'FAIL ') + what)
    fails += not cond


if not shutil.which('mkfs.hfsplus') or not shutil.which('fsck.hfsplus'):
    print('hfs-own-test.py: needs mkfs.hfsplus and fsck.hfsplus (apt-get install hfsprogs)'); sys.exit(1)
with tempfile.TemporaryDirectory() as t:
    img = os.path.join(t, 'v.img')
    with open(img, 'wb') as f: f.truncate(64 << 20)
    subprocess.run(['mkfs.hfsplus', '-J', '-v', 'T', img], check=True, capture_output=True)
    J, B = '/.journal', '/.journal_info_block'
    rc, out = run(img, '--get', J, B, '/absent')
    check(rc == 1 and 'MISSING /absent' in out and f'{J}: ' in out, 'get: both found, a missing path named and counted')
    rc, out = run(img, '--set', '501:20:666', J)
    check(rc == 0 and '-> 501:20 666' in out, 'set: to 501:20 666')
    rc, out = run(img, '--check-root', J)
    check(rc == 1 and f'NOT-ROOT {J}: 501:20 666' in out, 'check-root: a file not root\'s fails')
    rc, out = run(img, '--set', '0:0:644', J)
    rc2, out2 = run(img, '--check-root', J, B)
    check(rc == 0 and rc2 == 0 and f'OK {J}: 0:0 644' in out2, 'set back to 0:0 644: check-root passes')
    rc, out = run(img, '--set', '0:0:664', J); rc2, out2 = run(img, '--check-root', J)
    check(rc2 == 1, 'check-root: group-writable fails')
    run(img, '--set', '0:0:644', J)
    p = subprocess.run(['fsck.hfsplus', '-fn', img], capture_output=True, text=True)
    check(p.returncode == 0, 'fsck.hfsplus clean after (%s)' % (p.stdout + p.stderr).strip().splitlines()[-1:])
    with open(img, 'r+b') as f:   # clear "cleanly unmounted": --set refuses
        f.seek(1024 + 4); a = bytearray(f.read(4)); a[2] &= ~1; f.seek(1024 + 4); f.write(a)
    rc, out = run(img, '--set', '0:0:644', J)
    check(rc == 2 and 'not cleanly unmounted' in out, 'set refuses a volume not cleanly unmounted')
print('hfs-own-test: %s' % ('all passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
