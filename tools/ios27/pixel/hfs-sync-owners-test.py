#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""hfs-sync-owners-test.py: hfs-sync-owners.py against a journaled volume mkfs.hfsplus makes (hfsprogs), as far as a volume nobody can
mount here goes: the root directory's owner and mode, a second run that changes nothing, fsck clean after, and a volume that was not
cleanly unmounted refused. The whole of a real root is checked by check-root.sh when build-root.sh has made it."""
import os, shutil, struct, subprocess, sys, tempfile

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'hfs-sync-owners.py')
fails = 0


def check(cond, what):
    global fails
    print(('ok   ' if cond else 'FAIL ') + what)
    fails += not cond


if not shutil.which('mkfs.hfsplus') or not shutil.which('fsck.hfsplus'):
    print('hfs-sync-owners-test.py: needs mkfs.hfsplus and fsck.hfsplus (apt-get install hfsprogs)'); sys.exit(1)
sys.path.insert(0, os.path.dirname(TOOL))
tool = __import__('hfs-sync-owners'); HFSVol = tool.HFSVol
# whose a file is, by its path: Apple's images know the first, a base image that has run the next two, nobody the last
meta = {'private/var/root': (0, 0, 0o750), 'private/var/db/x': (0, 0, 0o755), 'sbin/launchd': (0, 0, 0o755)}
lived = {'private/var/db/x': (272, 272), 'private/var/mobile/Containers/a': (501, 501), 'Library/Caches/m': (65, 80), 'sbin/launchd': (99, 99)}
for path, want, what in (('private/var/root', (1, 0, 0, 0o750), 'Apple\'s own'), ('private/var/db/x', (2, 272, 272, 0o600), 'a daemon\'s, kept'),
                         ('private/var/mobile/Containers/a', (2, 501, 501, 0o600), 'mobile\'s, kept'), ('Library/Caches/m', (2, 65, 80, 0o600), 'mDNSResponder\'s, kept'), ('sbin/launchd', (1, 0, 0, 0o755), 'Apple\'s, whatever the base says'),
                         ('private/var/tmp', (3, 0, 0, 0o1777), 'the table\'s'),
                         ('private/var/mobile/Library/Preferences/a.plist', (2, 501, 501, 0o600), 'a preference file'), ('usr/libexec/ours', (0, 0, 0, 0o600), 'ours')):
    check(tool.owner(path, 0o600, meta, lived) == want, 'the owner of %s: %s' % (path, what))
with tempfile.TemporaryDirectory() as t:
    img, mounts = os.path.join(t, 'v.img'), [os.path.join(t, d) for d in ('os', 'sys', 'app')]
    for d in mounts: os.mkdir(d)
    with open(img, 'wb') as f: f.truncate(64 << 20)
    subprocess.run(['mkfs.hfsplus', '-J', '-s', '-v', 'T', img], check=True, capture_output=True)

    def run():
        p = subprocess.run([sys.executable, TOOL, img] + mounts, capture_output=True, text=True)
        return p.returncode, p.stdout + p.stderr

    def root():
        v = HFSVol(img, write=False)
        return next((u, g, m & 0o7777, off) for _p, _n, ty, c, off, _ft, _fc, _i, u, g, m in v.walk_catalog() if ty == 1 and c == 2)

    # mkfs leaves the root directory's mode empty; the first mount gives it its type, and here this does
    v = HFSVol(img); v.f.seek(root()[3] + 32); v.f.write(struct.pack('>IIBBH', 501, 20, 0, 0, 0o040777)); v.f.close()
    check(root()[:3] == (501, 20, 0o777), 'the root directory made an ordinary user\'s')
    rc, out = run()
    check(rc == 0 and root()[:3] == (0, 0, 0o755), 'and root\'s again after a run (%s)' % out.strip().splitlines()[-1:])
    rc, out = run()
    check(rc == 0 and '(0 updated' in out, 'a second run changes nothing')
    p = subprocess.run(['fsck.hfsplus', '-fn', img], capture_output=True, text=True)
    check(p.returncode == 0, 'fsck.hfsplus clean after (%s)' % (p.stdout + p.stderr).strip().splitlines()[-4:])
    with open(img, 'r+b') as f:   # clear "cleanly unmounted"
        f.seek(1024 + 4); a = struct.unpack('>I', f.read(4))[0]; f.seek(1024 + 4); f.write(struct.pack('>I', a & ~(1 << 8)))
    rc, out = run()
    check(rc != 0 and 'not cleanly unmounted' in out, 'a volume not cleanly unmounted is refused')
print('hfs-sync-owners-test: %s' % ('all passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
