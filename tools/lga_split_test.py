# SPDX-License-Identifier: MIT-0
"""tools/lga-split on made-up disks: every change, cut after every write, gone on with and taken back.

usage: lga_split_test.py DIRECTORY-OF-THE-TOOL

The disk is small and its partitions invented; only the end of the table is as on a Pixel 10. The f2fs volume is only the blocks
the tool reads, made here from the kernel's description of them (include/linux/f2fs_fs.h). That the real kernel, and Android's own
fsck.f2fs, take what the tool writes is tested in a virtual machine (tools/lga-split/lab), not here.
"""
import contextlib
import os
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib

HERE = sys.argv[1]
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import f2fs      # noqa: E402
import gpt       # noqa: E402
import layout    # noqa: E402

BS = 4096
FIRST = 6


def need(what, why):
    if not what:
        raise SystemExit('lga-split-test: ' + why)


def refused(call, *a, **k):
    try:
        call(*a, **k)
    except gpt.Refused:
        return True
    return False


class Mem:
    """A disk in memory that can be cut: after `left` writes it takes no more."""

    def __init__(self, blocks, left=None):
        self.b, self.blocks, self.left, self.log = {}, blocks, left, []

    def read(self, lba, n=1):
        need(0 <= lba and lba + n <= self.blocks, 'a read outside the disk')
        return b''.join(self.b.get(i, bytes(BS)) for i in range(lba, lba + n))

    def write(self, lba, block):
        if self.left is not None:
            if self.left == 0:
                raise InterruptedError
            self.left -= 1
        need(len(block) == BS, 'a write that is not one block')
        self.log.append(lba)
        self.b[lba] = bytes(block)

    def copy(self, left=None):
        m = Mem(self.blocks, left)
        m.b = dict(self.b)
        return m


def entry(name, start, end, attr=0):
    t = uuid.UUID('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7').bytes_le
    return (t + uuid.uuid5(uuid.NAMESPACE_URL, name).bytes_le + struct.pack('<QQQ', start, end, attr) +
            name.encode('utf-16le').ljust(72, b'\0'))


def header(my, alt, last, at, array, rest=b'', number=b'made-up disk 01.'):
    h = struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, my, alt, FIRST, last, number, at, 128, 128,
                    zlib.crc32(array))
    h = h[:16] + struct.pack('<I', zlib.crc32(h)) + h[20:]
    return (h + rest).ljust(BS, b'\0')


def disk(ai=layout.GIB // 64, user=3 * layout.GIB + 37, tail=True, names=33, change=lambda e: e, number=b'made-up disk 01.'):
    e, at = [], FIRST
    for i in range(names):
        e.append(entry('made_up_%d' % i, at, at + 9, i & 1))
        at += 10
    e.append(entry('userdata_exp.ai', at, at + ai - 1))
    at += ai
    e.append(entry('userdata', at, at + user - 1, 0))
    last = at + user - 1
    e = change(e)
    a = b''.join(e).ljust(4 * BS, b'\0')
    m = Mem(last + 6)
    m.b[0] = bytes(450) + b'\xee' + bytes(59) + b'\x55\xaa' + bytes(BS - 512)
    for i in range(4):
        m.b[2 + i] = m.b[last + 1 + i] = a[i * BS:(i + 1) * BS]
    m.b[1] = header(1, last + 5, last, 2, a, number=number)
    m.b[last + 5] = header(last + 5, 1, last, last + 1, a, a[92:BS] if tail else b'', number)
    return m


def linux(m):
    """What Linux finds: the primary table when it is whole (block/partitions/efi.c). None: no partitions at all."""
    h = m.read(1)
    size, n, at = struct.unpack_from('<I', h, 12)[0], struct.unpack_from('<I', h, 80)[0], struct.unpack_from('<Q', h, 72)[0]
    if h[:8] != b'EFI PART' or size != 92 or zlib.crc32(h[:16] + bytes(4) + h[20:92]) != struct.unpack_from('<I', h, 16)[0]:
        return None
    a = m.read(at, (n * 128 + BS - 1) // BS)[:n * 128]
    if struct.unpack_from('<Q', h, 24)[0] != 1 or zlib.crc32(a) != struct.unpack_from('<I', h, 88)[0]:
        return None
    if at < 2 or at + (n * 128 + BS - 1) // BS > struct.unpack_from('<Q', h, 40)[0]:
        return None
    return [a[i:i + 128] for i in range(0, len(a), 128) if any(a[i:i + 128])]


def every_cut(m, new, what):
    """The change, cut after each write: old or new table every time; the same call goes on; the old table comes back."""
    old = gpt.read(m)
    was, will = [p.raw for p in old.parts], [p.raw for p in new.parts]
    done = m.copy()
    gpt.change(done, new)
    need(linux(done) == will, what + ': the change was not made')
    need(set(done.log) <= {1, 2, 3, 4, 5} | set(range(m.blocks - 5, m.blocks)), what + ': a write outside the two tables')
    gpt.read(done)
    seen = []
    for n in range(len(done.log) + 1):
        c = m.copy(n)
        with contextlib.suppress(InterruptedError):
            gpt.change(c, new)
        t = linux(c)
        need(t in (was, will), '%s: cut after write %d of %d: neither table' % (what, n, len(done.log)))
        seen.append(t == will)
        c.left = None
        on, back = c.copy(), c.copy()
        gpt.change(on, new)
        need(on.b == done.b, '%s: cut after write %d: going on ends elsewhere' % (what, n))
        gpt.change(back, old)
        need({k: v for k, v in back.b.items() if any(v)} == {k: v for k, v in m.b.items() if any(v)},
             '%s: cut after write %d: not every byte came back' % (what, n))
    need(seen == sorted(seen), what + ': the new table came and went')
    return done


def tables():
    for tail in (True, False):
        m = disk(tail=tail)
        c = every_cut(m, layout.claim(gpt.read(m)), 'claim')
        t = gpt.read(c)
        need(t.find('ios_system').guid == gpt.read(m).find('userdata_exp.ai').guid and not t.find('userdata_exp.ai'), 'claim')
        need(refused(layout.split, gpt.read(m), 1, 1), 'space was taken with the AI partition still Android\'s')
        k = dict(least_user=layout.GIB, least_ios=layout.GIB)
        need(refused(layout.split, t, 2.5, **k) and refused(layout.split, t, 0.5, **k), 'a split too large or too small')
        t1, size = layout.split(t, 1, **k)
        u, d = t1.find('userdata'), t1.find('ios_data')
        need(size % 512 == 0 and u.start == t.find('userdata').start and u.end + 1 == d.start and u.blocks == size and
             d.end == t.header.last and d.blocks >= layout.GIB, 'the sizes of a split')
        s = every_cut(c, t1, 'split')
        t2, _ = layout.split(gpt.read(s), 1.5, **k)
        need(t2.find('ios_data').guid == d.guid, 'iOS\'s partition became another one')
        s2 = every_cut(s, t2, 'more for iOS')
        s3 = every_cut(s2, layout.split(gpt.read(s2), 1, **k)[0], 'less for iOS')
        need(linux(s3) == linux(s), 'there and back')
        s4 = every_cut(s3, layout.split(gpt.read(s3), 0, **k)[0], 'iOS gone')
        need(linux(s4) == linux(c), 'userdata back to its end')
        need(len(layout.changed(t, t1)) == 2, 'what changed')
        other = gpt.read(m)
        other = other.but([other.parts[0].but(end=other.parts[0].end - 1)] + other.parts[1:])
        need(refused(layout.changed, gpt.read(m), other), 'a change to another partition was let through')


def odd_disks():
    def bad(why, f):
        m = disk()
        f(m)
        need(refused(gpt.read, m), 'taken: ' + why)

    def poke(lba, at, b):
        def f(m):
            r = bytearray(m.read(lba))
            r[at:at + len(b)] = b
            m.b[lba] = bytes(r)
        return f
    n = disk().blocks
    bad('a primary header with a wrong CRC', poke(1, 60, b'x'))
    bad('primary entries with a wrong CRC', poke(2, 60, b'x'))
    bad('a backup header with a wrong CRC', poke(n - 1, 60, b'x'))
    bad('backup entries with a wrong CRC', poke(n - 5, 60, b'x'))
    bad('no protective MBR', poke(0, 450, b'\0'))

    def both(m):
        poke(2, 60, b'x')(m)
        poke(n - 5, 60, b'x')(m)

    def heads(m):
        poke(1, 60, b'x')(m)
        poke(n - 1, 60, b'x')(m)
    bad('headers that are alike, with a wrong CRC', heads)
    bad('entries that are alike in both copies, with a wrong CRC', both)

    def other(m):
        m.b.update({k: v for k, v in disk(change=lambda e: [entry('another', 6, 15)] + e[1:]).b.items() if k >= n - 5})
    bad('two whole tables that differ', other)
    e = {
        'two partitions that overlap': lambda e: [e[0], entry('x', 10, 30)] + e[2:],
        'two partitions that share a block': lambda e: [e[0], entry('x', 15, 25)] + e[2:],
        'two of one name': lambda e: [e[0], entry('made_up_0', 16, 25)[:16] + b'another number..' + entry('made_up_0', 16, 25)[32:]] + e[2:],
        'a hole in the entries': lambda e: [e[0], bytes(128)] + e[2:],
        'a partition outside': lambda e: [entry('made_up_0', 3, 15)] + e[1:]}
    for why, f in e.items():
        need(refused(gpt.read, disk(change=f)), 'taken: ' + why)
    last = gpt.read(disk()).find('userdata')
    e = {
        'something after userdata': lambda e: e[:-1] + [entry('userdata', last.start, last.end - 10), entry('x', last.end - 9, last.end)],
        'space left after userdata': lambda e: e[:-1] + [entry('userdata', last.start, last.end - 10)],
        'no AI partition': lambda e: e[:-2] + [entry('else', gpt.read(disk()).parts[-2].start, gpt.read(disk()).parts[-2].end)] + e[-1:],
        'an iOS partition of another tool': lambda e: [entry('ios_other', 6, 15)] + e[1:]}
    for why, f in e.items():
        need(refused(layout.known, gpt.read(disk(change=f))), 'taken: ' + why)
    m = disk()
    m.b[1] = bytes(BS)
    for lba, b, _ in gpt.restore_primary(m):
        m.write(lba, b)
    need(linux(m) == linux(disk()), 'the primary table from the backup')


# ---- f2fs

def volume(segments=1200, made=2400, over=40, used=(), journal=(), flags=0x45, devices=0, blocks=None, crc=False, free=None):
    """An f2fs volume of `segments` main segments whose own tables were made for `made`. used: main segments marked used, beyond its end."""
    sit = 2 * -(-made // (512 * 55))
    ssa = -(-made // 512)
    nat, ck = 4, 2
    n = segments + sit + ssa + nat + ck
    s = bytearray(3072)
    struct.pack_into('<IHHIIIIIII', s, 0, f2fs.MAGIC, 1, 16, 9, 3, 12, 9, 1, 1, 0)
    struct.pack_into('<Q', s, 36, blocks or (n + 1) * 512 + 277)
    struct.pack_into('<IIIIIII', s, 44, segments, n, ck, sit, nat, ssa, segments)
    sit_at = 512 + ck * 512
    struct.pack_into('<IIIIII', s, 72, 512, 512, sit_at, sit_at + sit * 512, sit_at + (sit + nat) * 512, sit_at + (sit + nat + ssa) * 512)
    for i in range(devices):
        s[2201 + 68 * i] = 65
    if crc:
        struct.pack_into('<I', s, 2180, 0x800)
        struct.pack_into('<I', s, 3068, f2fs.fcrc(bytes(s[:3068])))
    m = Mem((made + sit + ssa + nat + ck + 1) * 512 + 300)
    m.b[0] = m.b[1] = bytes(1024) + bytes(s)
    for at, version in ((512, 7), (1024, 6)):
        c = bytearray(BS)
        struct.pack_into('<QQQ', c, 0, version, (segments - over) * 512, 100)
        struct.pack_into('<III', c, 24, 30, over, segments - 9 if free is None else free)
        struct.pack_into('<8I', c, 36, 0, 1, *[0xffffffff] * 6)
        struct.pack_into('<8I', c, 84, 2, *[0xffffffff] * 7)
        struct.pack_into('<III', c, 132, flags, 5, 1)
        struct.pack_into('<I', c, 164, BS - 4)
        c[192:192 + 64] = bytes([0x55] * 64) if version == 7 else bytes(64)
        struct.pack_into('<I', c, BS - 4, f2fs.fcrc(bytes(c[:BS - 4])))
        m.b[at] = m.b[at + 4] = bytes(c)
        j = struct.pack('<H', len(journal)) + b''.join(struct.pack('<IH', x, 5).ljust(78, b'\0') for x in journal)
        m.b[at + 1] = bytes(507) + j.ljust(BS - 507, b'\0')
        m.b[at + 2], m.b[at + 3] = b'two%d' % version + bytes(BS - 4), b'three' + bytes(BS - 5)
    for x in (*range(3, 9), *used):        # 0 to 2 are being written and still empty
        b = x // 55
        now = sit_at + b + (sit // 2 * 512 if b % 2 else 0)      # 0x55: every second block's copy is the current one
        r = bytearray(m.read(now))
        struct.pack_into('<H', r, 74 * (x % 55), 3)
        m.b[now] = bytes(r)
    return m


def mounts(m, blocks):
    """The checks the kernel makes on these numbers at a mount (fs/f2fs/super.c and segment.c)."""
    s = m.read(0)[1024:]
    total, main = struct.unpack_from('<Q', s, 36)[0], struct.unpack_from('<I', s, 68)[0]
    segs, parts = struct.unpack_from('<I', s, 48)[0], struct.unpack_from('<4I', s, 52)
    if total > blocks or segs != sum(parts) + main or (segs + 1) * 512 > total or struct.unpack_from('<I', s, 44)[0] != main:
        return None
    if struct.unpack_from('<I', s, 2180)[0] & 0x800 and f2fs.fcrc(s[:3068]) != struct.unpack_from('<I', s, 3068)[0]:
        return None
    best = None
    for at in (512, 1024):
        a = m.read(at)
        b = m.read(at + struct.unpack_from('<I', a, 136)[0] - 1)
        if all(f2fs.fcrc(x[:BS - 4]) == struct.unpack_from('<I', x, BS - 4)[0] for x in (a, b)) and a[:8] == b[:8]:
            if best is None or a[:8] > best[0][:8]:
                best = (a, at)
    if best is None:
        return None
    a, at = best
    user, over = struct.unpack_from('<Q', a, 8)[0], struct.unpack_from('<I', a, 28)[0]
    j = m.read(at + 1)[507:]
    if any(struct.unpack_from('<I', j, 2 + 78 * i)[0] >= main for i in range(struct.unpack_from('<H', j)[0])):
        return None
    if not user or user >= main * 512 or m.read(at + 2)[:4] not in (b'two6', b'two7') or a[192:256] != bytes([0x55] * 64):
        return None
    return main, user, over, struct.unpack_from('<I', a, 32)[0]


def grow():
    for crc in (False, True):
        m = volume(crc=crc)
        n = m.blocks
        need(mounts(m, n) == (1200, 1160 * 512, 40, 1191), 'the made-up volume is not one')
        done = m.copy()
        f2fs.grow(done, n)
        g = n // 512 - 1 - (m.read(0)[1024 + 48] | m.read(0)[1024 + 49] << 8)
        need(mounts(done, n) == (1200 + g, (1160 + g) * 512, 40, 1191 + g) and g == 1200, 'growing gave other numbers')
        need(done.read(0) == done.read(1), 'the two superblocks differ')
        for k in range(len(done.log) + 1):
            c = m.copy(k)
            with contextlib.suppress(InterruptedError):
                f2fs.grow(c, n)
            need(mounts(c, n), 'growing, cut after write %d of %d: the kernel would not mount it' % (k, len(done.log)))
            c.left = None
            f2fs.grow(c, n)
            need(mounts(c, n) == mounts(done, n) and c.read(1) == c.read(0), 'growing, cut after write %d: going on ends elsewhere' % k)
        again = len(done.log)
        f2fs.grow(done, n)
        need(len(done.log) == again, 'growing twice writes twice')
        c = m.copy(2)                           # cut after the superblocks; then Android starts: it counts the new segments as free
        with contextlib.suppress(InterruptedError):
            f2fs.grow(c, n)
        c.left = None
        for at in (512, 516):
            b = bytearray(c.read(at))
            struct.pack_into('<I', b, 32, 1191 + g)
            struct.pack_into('<I', b, BS - 4, f2fs.fcrc(bytes(b[:BS - 4])))
            c.b[at] = bytes(b)
        f2fs.grow(c, n)
        need(mounts(c, n) == mounts(done, n), 'grown on after Android had started: the free segments counted twice')
    v = volume(journal=(100,), free=1190)       # used by the checkpoint's list only
    f2fs.grow(v, n)
    need(mounts(v, n)[3] == 1190 + g, 'the checkpoint\'s list of changed segments')
    need(refused(f2fs.grow, volume(free=1190), n), 'a wrong count of free segments')
    need(refused(f2fs.grow, m, m.blocks - 1400 * 512), 'a smaller size')
    big = volume(made=1100, segments=1000)
    big.blocks += 3000 * 512
    need(refused(f2fs.grow, big, big.blocks), 'a size its own tables have no room for')
    f2fs.grow(big, f2fs.most(big))
    need(mounts(big, big.blocks), 'the largest size')
    for why, k in {'a segment past the end that is used': dict(used=(1300,)), 'another such': dict(used=(1210,)),
                   'the last such': dict(used=(2399,)), 'not unmounted': dict(flags=0x44), 'wants a check': dict(flags=0x55),
                   'checkpoints off': dict(flags=0x1045), 'two devices': dict(devices=2), 'a stale record': dict(journal=(1300,))}.items():
        v = volume(**k)
        need(refused(f2fs.grow, v, v.blocks) and not v.log, 'grown although: ' + why)
    need(f2fs.stale(volume(journal=(3, 1199))) == [] and f2fs.stale(volume(journal=(3, 1200))) == [1200], 'stale')
    need(refused(f2fs.read_super, Mem(10)), 'a superblock out of nothing')


# ---- the command itself

def command():
    tool = os.path.join(HERE, 'split.py')

    def run(*a):
        r = subprocess.run([sys.executable, '-B', tool, *map(str, a)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return r.returncode, r.stdout
    with tempfile.TemporaryDirectory() as d:
        m = disk(user=60 * layout.GIB)
        img, head, tail, save = (os.path.join(d, x) for x in ('img', 'head', 'tail', 'save'))

        def put(at, b):
            f = open(at, 'wb')
            f.write(b)
            f.close()
        def write(at, m):
            f = open(at, 'wb')
            f.truncate(m.blocks * BS)
            for lba, b in m.b.items():
                f.seek(lba * BS)
                f.write(b)
            f.close()
        write(img, m)
        put(head, m.read(0, 6))
        put(tail, m.read(m.blocks - 5, 5))

        def on():
            f = open(img, 'rb')
            c = Mem(m.blocks)
            for i in list(range(6)) + list(range(m.blocks - 5, m.blocks)):
                f.seek(i * BS)
                c.b[i] = f.read(BS)
            f.close()
            return c
        r, out = run('plan', head, tail, '--claim')
        need(r == 0 and 'WIPES' in out and 'ios_system' in out and out.count('THE CHANGE') == 1, 'plan --claim: ' + out)
        need(run('plan', head, tail, '--ios', 24)[0] != 0, 'a plan to shrink a volume of two devices')
        need('not a plain file' in run('apply', '/dev/null', '--claim', '--save', save)[1] and not os.path.exists(save), 'a device was opened')
        r, out = run('apply', img, '--claim', '--save', save)
        need(r == 0 and gpt.read(on()).find('ios_system'), 'apply --claim: ' + out)
        c = on()
        put(head, c.read(0, 6))
        put(tail, c.read(c.blocks - 5, 5))
        r, out = run('plan', head, tail, '--ios', '--used', 15)
        need(r != 0 and 'left to Android' in out, 'the usual size is not 32 GiB: ' + out)
        need('less than 24 GiB for iOS' in run('plan', head, tail, '--ios', 16)[1], 'too little room for iOS\'s root')
        need('REFUSED' in run('plan', head, tail, '--ios', 24, '--used', 34)[1], 'Android\'s data would not fit')
        r, out = run('plan', head, tail, '--ios', 24, '--used', 20)
        need(r == 0 and 'WIPES' not in out and 'shrunk' in out, 'plan --ios: ' + out)
        save2 = save + '2'
        need(run('apply', img, '--ios', 24, '--save', save2)[0] == 0, 'apply --ios')
        g = gpt.read(on()).find('ios_data').guid
        r, out = run('apply', img, '--ios', 24, '--save', save2)            # as after a cut
        need(r == 0 and gpt.read(on()).find('ios_data').guid == g, 'going on made another partition: ' + out)
        need(run('back', img, '--save', save2)[0] == 0 and run('back', img, '--save', save)[0] == 0, 'back')
        need(run('apply', img, '--ios', 24, '--save', save + '3')[0] != 0, 'space from a volume of two devices')
        for i, c in enumerate((('--claim',), ('--ios', 24), ('--undo',))):
            r, out = run('apply', img, *c, '--save', save + 'u%d' % i)
            need(r == 0, 'apply %s: %s' % (c[0], out))
        need(linux(on()) == linux(m), '--undo is not the table Google ships')
        with open(img, 'r+b') as f:             # a primary table that is not whole, and the save of this very disk
            f.seek(BS)
            f.write(bytes(BS))
        need(run('back', img, '--save', save)[0] == 0, 'back, from a broken primary table')
        others = {'number': disk(user=60 * layout.GIB, number=b'made-up disk 02.'),
                  'one more': disk(user=60 * layout.GIB, change=lambda e: e[:-1] + [
                      e[-1][:40] + struct.pack('<Q', m.blocks - 1000) + e[-1][48:], entry('x', m.blocks - 999, m.blocks - 6)]),
                  'partition': disk(user=60 * layout.GIB, change=lambda e: [entry('another', 6, 15)] + e[1:])}
        for what, o in others.items():          # as large as the first, and not the one the save is from
            img2 = img + what
            write(img2, o)
            for c in (('back',), ('apply', '--claim')):
                r, out = run(c[0], img2, *c[1:], '--save', save)
                with open(img2, 'rb') as f:
                    f.seek(BS)
                    same = f.read(5 * BS) == o.read(1, 5)
                need(r != 0 and same, 'another disk\'s table written: %s, %s: %s' % (what, c[0], out))
        need(linux(on()) == linux(m) and all(on().read(i) == m.read(i) for i in range(6)), 'back is not the old table')


for t in (tables, odd_disks, grow, command):
    t()
print('lga-split-test: every change of the table and of the volume, cut after every write, goes on and goes back')
