#!/usr/bin/env python3
"""rootfit_test.py: a channel root is staged at the size of the phones' USERDATA (gate/channel/fitroot.sh, run by stage.sh
before the root is hashed) and install refuses one that would reach USERDATA's console-log tail (gate/lib/phonehashes.py
room()). Small HFS Plus volumes made by mkfs.hfsplus stand for the root; fsck.hfsplus judges each grown one (hfsprogs).
  - grown to the smallest USERDATA_BYTES in phones/*.conf, less 64 MiB, in whole 64 MiB chunks; fsck finds it sound;
  - a second run leaves it byte for byte as it is; KEEP_SIZE=1 and no recorded size leave it; a volume hfs-grow.py
    refuses stops staging (exit 1) with the image unchanged;
  - room(): the staged size fits every recorded phone, one chunk more is TOO-BIG, a smaller root is allowed and says how
    much of USERDATA it leaves unused; phone 2's 46921 MiB USERDATA gives a 46848 MiB root (732 chunks);
  - stage.sh grows before it hashes (the MANIFEST hash is the written image's) and install.sh stops on phonehashes'
    exit status, not tail's.
Without mkfs.hfsplus and fsck.hfsplus it says so and fails, unless HFS_GROW_TEST_SKIP=1.
"""
import hashlib, importlib.util, os, re, shutil, subprocess, sys, tempfile

GATE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location('phonehashes', os.path.join(GATE, 'lib', 'phonehashes.py'))
ph = importlib.util.module_from_spec(spec); spec.loader.exec_module(ph)
MKFS = shutil.which('mkfs.hfsplus') or ('/usr/sbin/mkfs.hfsplus' if os.path.exists('/usr/sbin/mkfs.hfsplus') else None)
FSCK = shutil.which('fsck.hfsplus') or ('/usr/sbin/fsck.hfsplus' if os.path.exists('/usr/sbin/fsck.hfsplus') else None)
MIB = 1 << 20
fails = 0


def ok(cond, what):
    global fails
    print(('ok   ' if cond else 'FAIL ') + what)
    fails += 0 if cond else 1


def mkvol(path, size):
    with open(path, 'wb') as f:
        f.truncate(size)
    subprocess.run([MKFS, '-s', '-J', '-b', '4096', '-v', 'IOSROOT', path], check=True, capture_output=True)


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(MIB), b''):
            h.update(b)
    return h.hexdigest()


def fitroot(img, phones, **env):
    e = dict(os.environ); e.pop('KEEP_SIZE', None); e.update(env)
    return subprocess.run(['bash', os.path.join(GATE, 'channel', 'fitroot.sh'), img, phones], capture_output=True, text=True, env=e)


def pure():
    """what needs no HFS tools: room(), and the order of the steps in stage.sh and install.sh"""
    good, line = ph.room(520 * MIB + 4096, 448 * MIB + 64 * MIB)
    ok(not good and line.startswith('TOO-BIG'), 'room: one chunk more reaches the console log: %s' % line)
    good, line = ph.room(600 * MIB, 256 * MIB)
    ok(good and 'unused' in line, 'room: a smaller (unstaged) root is allowed and says so: %s' % line)
    ok(ph.hg.fit(49200087040) == 46848 * MIB, "phone 2's USERDATA (46921 MiB) gives a 46848 MiB root, %d chunks" % (ph.hg.fit(49200087040) // (64 * MIB)))

    st = open(os.path.join(GATE, 'channel', 'stage.sh')).read()
    ok(0 <= st.find('fitroot.sh $D/root.img') < st.find('hashroot.py'), 'stage.sh grows the root before it hashes it for the MANIFEST')
    ins = open(os.path.join(GATE, 'lib', 'install.sh')).read()
    ok(len(re.findall(r'phonehashes\.py[^\n]*\| tail -[12]; \[ \$\{PIPESTATUS\[0\]\} = 0 \]', ins)) == 2,
       "install.sh stops on phonehashes.py's own exit status (TOO-BIG, VERIFY), not tail's")
    rec = [int(m) for c in os.listdir(os.path.join(GATE, 'phones')) if c.endswith('.conf')
           for m in re.findall(r'^USERDATA_BYTES=(\d+)', open(os.path.join(GATE, 'phones', c)).read(), re.M)]
    ok(rec and all(r % 4096 == 0 for r in rec), 'gate/phones: recorded USERDATA_BYTES %s' % rec)


def phones(tmp, name, sizes):
    d = os.path.join(tmp, name); os.makedirs(d)
    for i, s in enumerate(sizes):
        with open(os.path.join(d, 'p%d.conf' % (i + 1)), 'w') as f:
            f.write('PHONE=p%d; SERIAL=x%d\n' % (i + 1, i + 1) + ('USERDATA_BYTES=%d\n' % s if s else '#USERDATA_BYTES=\n'))
    return d


def main():
    pure()
    if not (MKFS and FSCK):
        print('mkfs.hfsplus / fsck.hfsplus not found (apt-get install hfsprogs): the volume half %s' % ('skipped' if os.environ.get('HFS_GROW_TEST_SKIP') == '1' else 'FAILED'))
        return 1 if fails or os.environ.get('HFS_GROW_TEST_SKIP') != '1' else 0
    tmp = tempfile.mkdtemp()
    try:
        img = os.path.join(tmp, 'root.img'); mkvol(img, 256 * MIB)
        pd = phones(tmp, 'two', [600 * MIB, 520 * MIB + 4096, None])
        want = ph.hg.fit(520 * MIB + 4096)
        ok(want == 448 * MIB, 'fit(520 MiB + 4 KiB) = 448 MiB: 64 MiB off, rounded down to whole 64 MiB chunks')
        p = fitroot(img, pd)
        ok(p.returncode == 0 and 'FIT-OK' in p.stdout, 'fitroot.sh grows to the smallest recorded USERDATA (%s)' % p.stdout.strip().splitlines()[-1:])
        ok(os.path.getsize(img) == want, 'the root is %d MiB' % (os.path.getsize(img) // MIB))
        f = subprocess.run([FSCK, '-n', '-f', img], capture_output=True, text=True)
        ok(f.returncode == 0 and 'appears to be OK' in f.stdout, 'fsck.hfsplus finds the grown root sound')
        h = sha(img)
        p = fitroot(img, pd)
        ok(p.returncode == 0 and sha(img) == h, 'a second run leaves it byte for byte as it is (%s)' % p.stdout.strip().splitlines()[-1:])
        for name, size in (('two', 600 * MIB), ('two', 520 * MIB + 4096)):
            good, line = ph.room(size, os.path.getsize(img))
            ok(good, 'room: the staged root fits USERDATA %d bytes (%s)' % (size, line))
        img2 = os.path.join(tmp, 'keep.img'); mkvol(img2, 256 * MIB); h2 = sha(img2)
        p = fitroot(img2, pd, KEEP_SIZE='1')
        ok(p.returncode == 0 and 'FIT-KEPT' in p.stdout and sha(img2) == h2, 'KEEP_SIZE=1 leaves it as it is')
        p = fitroot(img2, phones(tmp, 'none', [None, None]))
        ok(p.returncode == 0 and 'FIT-KEPT' in p.stdout and sha(img2) == h2, 'no USERDATA_BYTES recorded: left as it is')
        with open(img2, 'r+b') as fh:                # clear "cleanly unmounted" (attributes bit 8): hfs-grow.py refuses
            fh.seek(1024 + 4); a = int.from_bytes(fh.read(4), 'big'); fh.seek(1024 + 4); fh.write((a & ~(1 << 8)).to_bytes(4, 'big'))
        h2 = sha(img2); p = fitroot(img2, pd)
        ok(p.returncode == 1 and 'FIT-FAILED' in p.stdout and sha(img2) == h2, 'a volume hfs-grow.py refuses stops staging, unchanged')

    finally:
        shutil.rmtree(tmp)
    print('rootfit_test: %s' % ('PASS' if not fails else '%d FAILED' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
