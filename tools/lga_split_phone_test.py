# SPDX-License-Identifier: MIT-0
"""tools/lga-split/split.py as the owner runs it, against a phone made of files: a sparse disk as large as the Pixel 10's with Google's
table on it, and an `adb` that runs the phone's commands here. phone-write.sh runs as it is, and the power is cut before and after
every write it makes. That Android's own shell and tools do the same is tested in a virtual machine (lga-split/lab), not here.

usage: lga_split_phone_test.py DIRECTORY-OF-THE-TOOL [cuts|broken|wrong|script|order|others|full]      all of them, or only one
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib

HERE = os.path.abspath(sys.argv[1])
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import gpt       # noqa: E402
import layout    # noqa: E402
import phone     # noqa: E402

BS, N = 4096, layout.STOCK_BLOCKS
ADB = r'''#!/bin/sh
# the phone's side of adb: its paths are looked up under $FAKE, and a disk is a file
[ "$1" != -s ] || shift 2
case $1 in
devices) printf 'List of devices attached\n'; cat "$FAKE/devices" ;;
push) here=$(echo "$3" | sed "s#^/data#$FAKE/data#"); cp "$2" "$here"; [ ! -e "$FAKE/bad-push" ] || echo x >> "$here" ;;
shell)
	[ ! -e "$FAKE/unplugged" ] || { echo 'adb: no devices/emulators found' >&2; exit 1; }
	PATH=$FAKE/bin:$PATH exec sh -c "$(echo "$3" | sed "s#/dev/block#$FAKE/dev/block#g; s#/sys/class#$FAKE/sys/class#g; s#/data/local#$FAKE/data/local#g")" ;;
esac
'''
STUBS = {
    'su': '[ ! -e "$FAKE/no-root" ] || exit 1\nshift\nexec sh -c "$1"',
    'id': 'echo "uid=0(root) gid=0(root)"',
    'getprop': 'cat "$FAKE/prop/$1" 2>/dev/null || :',
    'dumpsys': 'cat "$FAKE/battery"',
    'snapshotctl': 'cat "$FAKE/update"',
    'blockdev': r'''case $1 in --getsz) ls -ln "$2" | awk '{ printf "%d\n", $5 / 512 }' ;; esac''',
    # the power: $FAKE/cut holds how many writes still reach the storage, and whether the cut comes before the next one or after it
    'dd': r'''for a; do case $a in of=*) out=1 ;; esac; done
[ -z "$out" ] || [ ! -e "$FAKE/cut" ] || {
	read -r n < "$FAKE/cut"
	[ "$n" -gt 0 ] || { touch "$FAKE/dark"; kill -9 "$PPID"; exit 1; }
	echo $((n - 1)) > "$FAKE/cut"
}
[ -z "$out" ] || [ ! -e "$FAKE/lost" ] || exit 0
exec /bin/dd "$@"''',
}


# Google's AI partition: a volume at its beginning, marks at its first and last blocks, and all the rest of it empty
AI = ((2500838, (bytes(1024) + struct.pack('<I', 0xF2F52010)).ljust(BS, b'g')), (4597989, b'the last of Google\'s packages'.ljust(BS, b'.')))


def need(what, why):
    if not what:
        raise SystemExit('lga-split-phone-test: ' + why)


def table(blocks=N, user_end=None, change=lambda rows: rows, number=b'made-up disk 01.'):
    """The eleven blocks of a disk's two ends, with Google's names on it."""
    rows = change([list(r) for r in layout.STOCK])
    rows[-1][2] = user_end or blocks - 6
    a = b''.join((uuid.UUID('36d915e4-0000-4000-8000-000000000000').bytes_le if n == 'bl_data' else layout.BASIC) +
                 uuid.uuid5(uuid.NAMESPACE_URL, n).bytes_le + struct.pack('<QQQ', s, e, 0) + n.encode('utf-16le').ljust(72, b'\0')
                 for n, s, e in rows).ljust(4 * BS, b'\0')

    def header(my, alt, at, rest):
        h = struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, my, alt, 6, blocks - 6, number, at, 128, 128,
                        zlib.crc32(a))
        return (h[:16] + struct.pack('<I', zlib.crc32(h)) + h[20:] + rest).ljust(BS, b'\0')
    return (bytes(450) + b'\xee' + bytes(59) + b'\x55\xaa' + bytes(BS - 512) + header(1, blocks - 1, 2, b'') + a +
            a + header(blocks - 1, 1, blocks - 5, a[92:BS]))


class Fake:
    """The phone. Everything about it is a file under self.at."""

    def __init__(self, at, **k):
        self.at, self.blocks = at, k.get('blocks', N)
        for d in ('bin', 'prop', 'dev/block/by-name', 'data/local/tmp', 'sys/class/block/sda/queue', 'units/0:0:0:0', 'units/0:0:0:1'):
            os.makedirs(self.p(d))
        for n, s in STUBS.items():
            self.put('bin/' + n, '#!/bin/sh\n' + s + '\n', 0o755)
        if shutil.which('mksh'):                # Android's shell, where there is one
            os.symlink(shutil.which('mksh'), self.p('bin/sh'))
        self.put('adb', ADB, 0o755)
        self.put('devices', 'A1 device usb:1 product:frankel model:Pixel_10 device:frankel\nB2 device usb:2 device:starlte\n')
        for n, v in (('ro.product.device', 'frankel'), ('ro.build.id', 'CP4A.261205.008.B3'), ('ro.boot.flash.locked', '0'), ('sys.boot_completed', '1')):
            self.put('prop/' + n, v + '\n')
        self.put('battery', 'Current Battery Service state:\n  AC powered: false\n  level: 60\n  scale: 100\n')
        self.put('update', 'Update state: none\nUsing snapuserd: 0\n')
        self.put('sys/class/block/sda/size', '%d\n' % (self.blocks * 8))
        self.put('sys/class/block/sda/queue/logical_block_size', '4096\n')
        os.symlink('../../../../units/0:0:0:0', self.p('sys/class/block/sda/device'))
        self.put('dev/block/sda35', '')
        os.symlink('../sda35', self.p('dev/block/by-name/userdata'))
        self.first = k.get('table') or table(self.blocks)
        with open(self.p('dev/block/sda'), 'wb') as f:
            f.truncate(self.blocks * BS)
            for at, what in AI:
                f.seek(at * BS)
                f.write(what)
            f.seek(4597990 * BS)
            f.write(b'userdata, encrypted'.ljust(BS, b'.') * 256)
        self.set(self.first)

    def p(self, n):
        return os.path.join(self.at, n)

    def put(self, n, s, mode=0o644):
        with open(self.p(n), 'w') as f:
            f.write(s)
        os.chmod(self.p(n), mode)

    def set(self, ends):
        with open(self.p('dev/block/sda'), 'r+b') as f:
            f.write(ends[:6 * BS])
            f.seek((self.blocks - 5) * BS)
            f.write(ends[6 * BS:])

    def ends(self):
        with open(self.p('dev/block/sda'), 'rb') as f:
            a = f.read(6 * BS)
            f.seek((self.blocks - 5) * BS)
            return a + f.read()

    def run(self, cmd, *a, save='save', real=False):
        """(exit code, output). real: the change itself, with the number the look before it gave."""
        def go(*more):
            r = subprocess.run([sys.executable, '-B', os.path.join(HERE, 'split.py'), cmd, self.p(save), '--adb', self.p('adb'), *map(str, a), *more],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, FAKE=self.at))
            return r.returncode, r.stdout
        was = self.ends()
        r, out = go()
        need(self.ends() == was, '%s without --yes wrote' % cmd)
        if real:
            need(r == 0 and 'Nothing was written' in out, '%s was not planned: %s' % (cmd, out))
            r, out = go('--yes', re.search(r'--yes (\w+)$', out, re.M)[1])
        return r, out

    def refuses(self, why, says, cmd='split', *a, **k):
        was = self.ends()
        r, out = self.run(cmd, *a, **k)
        need(r != 0 and 'REFUSED' in out and says in out and self.ends() == was, '%s: %s' % (why, out))


def ai_whole(f, after):
    """The AI partition is what it was: its marks, and no other block of it has ever been written (a sparse file knows)."""
    with open(f.p('dev/block/sda'), 'rb') as g:
        for at, what in AI:
            g.seek(at * BS)
            need(g.read(BS) == what, 'the AI partition, ' + after)
        if hasattr(os, 'SEEK_DATA') and sys.platform == 'linux':
            need(os.lseek(g.fileno(), (AI[0][0] + 1) * BS, os.SEEK_DATA) >= AI[1][0] * BS, 'something was written into the AI partition, ' + after)


def names(ends):
    t = gpt.read(gpt.Copy(N, ends))
    return {p.name: (p.start, p.end) for p in t.parts}


def linux(ends):
    """What Linux finds at the next start: the primary table if it is whole, else nothing."""
    p = gpt.read_copy(gpt.Copy(N, ends), 1)
    return p and gpt.Table(*p).array()


def good(d):
    f = Fake(d + '/good')
    r, out = f.run('save')
    need(r == 0 and f.ends() == f.first and 'userdata_exp.ai: holds a volume' in out, 'save: ' + out)
    for n, size in (('lun0-ends.bin', 11 * BS), ('userdata-first-1m.bin', 1 << 20), ('userdata-first-8k.bin', 8192)):
        need(os.path.getsize(f.p('save/' + n)) == size, 'the size of ' + n)
    with open(f.p('save/userdata-first-8k.bin'), 'rb') as g:
        need(g.read(19) == b'userdata, encrypted', 'what was saved is not the beginning of userdata')
    need(subprocess.run(['sha256sum', '-c', 'SHA256SUMS'], cwd=f.p('save'), stdout=subprocess.DEVNULL).returncode == 0, 'SHA256SUMS')
    f.refuses('a save over another', 'File exists', 'save')
    r, out = f.run('rehearse', real=True)
    need(r == 0 and f.ends() == f.first, 'rehearse: ' + out)
    f.refuses('--yes with another number', 'Nothing was written', 'split', '--yes', '0' * 12)
    plans = [f.run('split', *a)[1] for a in ((), (), ('--ios', 40), ('--ios', 36), ('--drop-ai',))]
    need(plans[0] == plans[1] and len(set(plans)) == 4, 'the plan\'s number does not follow the plan')
    need('everything in Android is lost' in plans[0], 'the wipe is not said')
    need('userdata_exp.ai: stays' in plans[0] and 'gone' not in plans[0] and 'packages are LOST' in plans[4], 'what becomes of the AI partition is not said')
    r, out = f.run('split', real=True)
    n = names(f.ends())
    need(out.endswith('partition-size:userdata_exp.ai 0x200000000\n  fastboot getvar partition-size:userdata        0x1151A1A000\n'
                      '  fastboot getvar partition-size:ios             0x8000FB000\n'), 'the sizes for fastbootd: ' + out)
    need(r == 0 and n['userdata_exp.ai'] == (2500838, 4597989) and n['userdata'][0] == 4597990 and n['ios'][1] == N - 6, 'split: ' + out)
    need('userdata_exp.ai: holds a volume' in out, 'whether the AI packages are there: ' + out)
    gib = {k: (b - a + 1) / layout.GIB for k, (a, b) in n.items()}
    need(32 <= gib['ios'] < 32.01 and 69.2 < gib['userdata'] < 69.3, 'the sizes: %s' % gib)
    need([(k, *v) for k, v in n.items()][:34] == layout.STOCK[:34], 'another partition changed')
    f.refuses('a second split', 'already so')
    f.refuses('a second split of another size', 'made again', 'split', '--ios', 40)
    f.refuses('the AI partition dropped later', 'already divided', 'split', '--drop-ai')
    f.refuses('less than the root needs', 'less than 32 GiB', 'split', '--ios', 31)
    f.refuses('nothing for Android', 'left to Android', 'split', '--ios', 80)
    f.refuses('a rehearsal on a split table', 'not the saved one', 'rehearse')
    f.refuses('a save of a split table', 'not Google\'s table', 'save', save='save2')
    need(not os.path.exists(f.p('save2')), 'a refused save left something')
    r, out = f.run('restore', real=True)
    need(r == 0 and f.ends() == f.first, 'restore is not the saved table to the byte: ' + out)
    need('iOS\'s partition goes' in out, 'restore does not say that iOS is lost: ' + out)
    f.refuses('a second restore', 'already so', 'restore')
    # without the AI partition, when that is asked for
    r, out = f.run('split', '--drop-ai', real=True)
    n = names(f.ends())
    need(r == 0 and 'userdata_exp.ai' not in n and n['userdata'][0] == 2500838 and 'partition-size:userdata        0x1351A1A000\n' in out, '--drop-ai: ' + out)
    f.refuses('a split that would bring the AI partition back', 'already divided')
    r, out = f.run('restore', real=True)
    need(r == 0 and f.ends() == f.first, 'restore after --drop-ai: ' + out)
    ai_whole(f, 'after all of it')
    # Android has given the packages up: zeros over the beginning of their volume
    with open(f.p('dev/block/sda'), 'r+b') as g:
        g.seek(AI[0][0] * BS)
        g.write(bytes(BS))
        g.flush()
        need('userdata_exp.ai: EMPTY' in f.run('save', save='save0')[1], 'an empty AI partition is not said')
        g.seek(AI[0][0] * BS)
        g.write(AI[0][1])
    return f


def cuts(f):
    """The power goes before and after every write, on the way there and back."""
    done = 0
    for cmd, begin in (('split', f.first), ('restore', None)):
        if begin is None:
            need(f.run('split', real=True)[0] == 0, 'split')
            begin = f.ends()
        old, seen, n = linux(begin), [], 0
        end = None
        while end is None:
            f.set(begin)
            f.put('cut', '%d\n' % n)
            r, out = f.run(cmd, real=True)
            cut = os.path.exists(f.p('dark'))
            os.unlink(f.p('cut'))
            if cut:
                os.unlink(f.p('dark'))
                need(r != 0 and 'do not restart' in out, 'a cut that was not noticed: ' + out)
            else:
                need(r == 0, '%s: %s' % (cmd, out))
                end = f.ends()
            here = f.ends()
            need(linux(here) in (old, linux(end) if end else linux(here)) and linux(here), '%s, cut after %d writes: no table' % (cmd, n))
            seen.append((n, here))
            n += 1
        new = linux(end)
        need(len(seen) > 8, 'too few writes to be true')
        states = [linux(h) for _, h in seen]
        need(all(s in (old, new) for s in states) and states == sorted(states, key=lambda s: s == new), cmd + ': neither table after a cut')
        for k, here in seen[:-1]:
            for on in ('split', 'restore'):
                f.set(here)
                r, out = f.run(on)
                if r:                           # what is already so is refused
                    need('already so' in out, '%s cut after %d, then %s: %s' % (cmd, k, on, out))
                else:
                    r, out = f.run(on, real=True)
                want = f.first if on == 'restore' else (end if cmd == 'split' else begin)
                need(f.ends() == want, '%s cut after %d writes, then %s: %s' % (cmd, k, on, out))
                done += 1
    f.set(f.first)
    return done


def broken(f):
    """A primary table that is not whole: only restore goes on, from the backup or the save."""
    for lba in (1, 2):
        b = bytearray(f.first)
        b[lba * BS + 40] ^= 1
        f.set(bytes(b))
        f.refuses('a split of a broken table', 'restore')
        r, out = f.run('restore', real=True)
        need(r == 0 and f.ends() == f.first, 'restore of a broken primary table: ' + out)
    f.set(bytes(11 * BS))
    f.refuses('a disk without a table', 'neither copy', 'restore')
    f.set(f.first)


def wrong(f):
    def but(n, s, why, says, cmd='split'):
        with open(f.p(n)) as g:
            was = g.read()
        f.put(n, s)
        f.refuses(why, says, cmd)
        f.put(n, was)
    for cmd in ('split', 'restore', 'rehearse'):
        but('prop/ro.product.device', 'blazer\n', 'another model', 'not a Pixel 10', cmd)
        but('prop/ro.build.id', 'CP5A.1\n', 'another build', '--build CP5A.1', cmd)
        but('prop/ro.boot.flash.locked', '1\n', 'a locked phone', 'locked', cmd)
        but('prop/sys.boot_completed', '', 'a phone that is starting', 'not finished starting', cmd)
        but('battery', '  level: 59\n', 'a battery at 59', '59 %', cmd)
        but('battery', '', 'a battery nobody knows', '? %', cmd)
        but('update', 'Update state: unverified\n', 'an update that waits', 'update of Android', cmd)
        but('devices', 'B2 device usb:2 device:starlte\n', 'no Pixel', '0 phones', cmd)
        but('devices', 'A1 device device:frankel\nA2 device device:frankel\n', 'two Pixels', '2 phones', cmd)
        but('sys/class/block/sda/queue/logical_block_size', '512\n', 'blocks of 512', '512 bytes', cmd)
        but('sys/class/block/sda/size', '%d\n' % (N * 16), 'a unit of another size', '', cmd)
    f.put('no-root', '')
    f.refuses('no root', 'su -c')
    os.unlink(f.p('no-root'))
    link = f.p('sys/class/block/sda/device')
    os.unlink(link)
    os.symlink('../../../../units/0:0:0:1', link)
    f.refuses('another LUN', 'not on LUN 0')
    f.refuses('another LUN', 'not on LUN 0', 'save', save='save3')
    os.unlink(link)
    os.symlink('../../../../units/0:0:0:0', link)
    f.put('bad-push', '')
    r, out = f.run('split', real=True)
    need(r != 0 and 'did not reach the phone whole' in out and f.ends() == f.first, 'a bad copy on the phone: ' + out)
    os.unlink(f.p('bad-push'))
    f.put('lost', '')
    r, out = f.run('split', real=True)
    need(r != 0 and 'reads back as something else' in out and f.ends() == f.first, 'a write that does not arrive: ' + out)
    os.unlink(f.p('lost'))
    r = subprocess.run([sys.executable, '-B', os.path.join(HERE, 'split.py'), 'save', f.p('save4'), '--image', '/dev/zero'], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
    need('not a plain file' in r.stdout, 'a device taken for an image: ' + r.stdout)
    f.put('unplugged', '')
    f.refuses('no cable', 'no devices')
    os.unlink(f.p('unplugged'))
    # the phone's table changes between the plan and the writing
    r, out = f.run('split')
    plan = re.search(r'--yes (\w+)$', out, re.M)[1]
    need(f.run('split', real=True)[0] == 0, 'split')
    f.refuses('an old plan', '', 'split', '--yes', plan)
    f.set(f.first)
    # a save that lost a bit, and one of another disk
    for n in ('lun0-ends.bin', 'userdata-first-1m.bin'):
        with open(f.p('save/' + n), 'r+b') as g:
            g.seek(5000)
            b = g.read(1)
            g.seek(5000)
            g.write(bytes([b[0] ^ 1]))
            g.flush()
            f.refuses('a damaged save', 'not whole')
            g.seek(5000)
            g.write(b)
    f.set(table(number=b'made-up disk 02.'))
    for cmd in ('split', 'restore', 'rehearse'):
        f.refuses('the save of another disk', 'another disk', cmd)
    f.set(f.first)


def script(f):
    """phone-write.sh by itself: it does not trust what it is given either."""
    w, disk = f.p('data/local/tmp/w'), f.p('dev/block/sda')
    os.mkdir(w)
    x = b'x' * BS

    def go(blocks=N, at=1, before=None, after='0'):
        for n, s in (('new', x), ('list', b'%d %s\n' % (at, phone.sha(x).encode())), ('before', (before or phone.sha(f.first)).encode()), ('after', after.encode())):
            with open(os.path.join(w, n), 'wb') as g:
                g.write(s)
        return subprocess.run([f.p('bin/sh') if os.path.exists(f.p('bin/sh')) else 'sh', os.path.join(HERE, 'phone-write.sh'), disk, str(blocks), w],
                              stdout=subprocess.PIPE, text=True, env=dict(os.environ, FAKE=f.at, PATH=f.p('bin') + ':' + os.environ['PATH'])).stdout
    with open(disk, 'rb') as g:
        short = g.read(6 * BS)
        g.seek((N - 6) * BS)
        short += g.read(5 * BS)
    for why, k in (('a disk of another size', dict(blocks=N - 1, before=phone.sha(short))), ('another table', dict(before='0' * 64)), ('the MBR', dict(at=0)), ('persist', dict(at=6)), ('the AI partition', dict(at=AI[0][0])),
                   ('userdata\'s end', dict(at=N - 6)), ('past the end', dict(at=N))):
        out = go(**k)
        need(out.startswith('STOPPED') and 'Nothing was written' in out and f.ends() == f.first and os.path.getsize(disk) == N * BS, why + ': ' + out)
    need('not the one planned' in go(), 'the script does not look at what it has written')
    f.set(f.first)


def order(f):
    """The backup table is whole and new before the first block of the primary one is written."""
    for cmd in ('split', 'restore'):
        out = f.run(cmd, real=True)[1]
        w = list(map(int, re.search(r'in this order: (.*)', out)[1].split(', ')))
        need(w == sorted(w, key=lambda n: n < 6) and w[0] > N - 6, cmd + ': the order of writes: ' + str(w))


def others(d):
    """Tables that are not the one of a 128 GB Pixel 10."""
    def move(rows):
        rows[3][2] -= 1
        return rows
    for i, (why, k) in enumerate((
            ('a phone of 256 GB', dict(blocks=62296064)),
            ('Google\'s partitions on a larger unit', dict(blocks=N + 8, table=table(blocks=N + 8, user_end=N - 6))),
            ('userdata that ends earlier', dict(table=table(user_end=N - 1000))),
            ('a partition one block shorter', dict(table=table(change=move))),
            ('a partition with another name', dict(table=table(change=lambda r: [['persisto', *r[0][1:]]] + r[1:]))),
            ('no AI partition', dict(table=table(change=lambda r: r[:-2] + [['userdata', r[-2][1], r[-1][2]]]))))):
        f = Fake('%s/other%d' % (d, i), **k)
        f.refuses(why, 'REFUSED', 'save')
        need(not os.path.exists(f.p('save')), why + ': a refused save left something')


def full(d):
    """No room on the computer: no half save, nothing written to the phone. The limit of a file's size stands for the full disk."""
    f = Fake(d + '/full')
    r = subprocess.run(['sh', '-c', 'ulimit -f 100; trap "" XFSZ; exec "$@"', 'sh', sys.executable, '-B', os.path.join(HERE, 'split.py'), 'save',
                        f.p('save'), '--adb', f.p('adb')], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, FAKE=f.at))
    need(r.returncode and 'REFUSED' in r.stdout and not os.path.exists(f.p('save')), 'a full disk: ' + r.stdout)


tmp = tempfile.mkdtemp()
try:
    pixel, only = good(tmp), sys.argv[2:]
    count = cuts(pixel) if not only or 'cuts' in only else 0
    for part, on in ((broken, pixel), (wrong, pixel), (script, pixel), (order, pixel), (others, tmp), (full, tmp)):
        if not only or part.__name__ in only:
            part(on)
    ai_whole(pixel, 'after every cut and refusal')
finally:
    shutil.rmtree(tmp)
print('lga-split-phone-test: the save, the rehearsal, the split and the way back; %d ways on after a cut; every refusal' % count)
