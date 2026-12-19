#!/usr/bin/env python3
"""macho-lse-test.py - host test of macho-lse.py on Mach-O files it writes itself (made-up code, no vendor bytes).

Checks: every LSE site of a thin and of a fat file becomes B thunk with the thunk / body words lse-rewrite.py makes (x30
named: a per-site stub); thunks and bodies land only in the zero padding of __TEXT (tail, and head after the load commands
+ 256 bytes); the file size, the load commands and every non-site word of the sections are unchanged; data words stay
(LC_DATA_IN_CODE, rule C), a small leaf function between alignment zeros is rewritten (rule E); verify passes, a second run
finds nothing to do and verify still passes, restore puts every section word back; a file with too little room is rewritten
in part, --hot sites first; census agrees. Runs anywhere with python3 + numpy:  tools/ios27/lse/macho-lse-test.py"""
import importlib.util, os, shutil, struct, subprocess, sys, tempfile
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, 'macho-lse.py')
spec = importlib.util.spec_from_file_location('macho_lse', TOOL)
M = importlib.util.module_from_spec(spec)
spec.loader.exec_module(M)
L = M.L

BASE = 0x100000000
STP, MOVFP, LDP, RET, NOP = 0xA9BF7BFD, 0x910003FD, 0xA8C17BFD, 0xD65F03C0, 0xD503201F


def ldop(op, sz, a, r, rs, rn, rt):      # LD<op>{A,L}  op 0 add .. 7 umin
    return sz << 30 | 0x38200000 | a << 23 | r << 22 | rs << 16 | op << 12 | rn << 5 | rt


def swp(sz, a, r, rs, rn, rt):
    return sz << 30 | 0x38208000 | a << 23 | r << 22 | rs << 16 | rn << 5 | rt


def cas(sz, a, r, rs, rn, rt):
    return sz << 30 | 0x08A07C00 | a << 22 | rs << 16 | r << 15 | rn << 5 | rt


def casp(x, a, r, rs, rn, rt):
    return x << 30 | 0x08207C00 | a << 22 | rs << 16 | r << 15 | rn << 5 | rt


def uleb(v):
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        out.append(b | (0x80 if v else 0))
        if not v:
            return bytes(out)


def program():
    """(words of __text, function start indexes, data-in-code (index, nwords), expected: {index: 'T'|'S'|'D'|'-'})"""
    w, starts, exp = [], [], {}

    def fn(body):
        starts.append(len(w))
        w.extend([STP, MOVFP])
        for x in body:
            if isinstance(x, tuple):
                exp[len(w)] = x[0]
                x = x[1]
            w.append(x)
        w.extend([LDP, RET])
    fn([('T', ldop(0, 3, 1, 1, 1, 2, 0)), NOP, ('T', ldop(0, 3, 1, 1, 1, 2, 0)),      # LDADDAL x1, x0, [x2] twice (one body)
        ('T', cas(3, 1, 1, 0, 2, 1)), ('T', swp(2, 1, 0, 3, 4, 5)), ('T', casp(1, 0, 0, 0, 4, 2)),
        ('T', ldop(4, 0, 0, 1, 6, 7, 8)), ('T', ldop(7, 1, 1, 0, 9, 10, 11)),         # LDSMAXLB, LDUMINAH
        ('T', ldop(1, 2, 0, 0, 3, 31, 4)),                                            # Rn = SP
        ('S', ldop(0, 3, 0, 0, 1, 2, 30))])                                           # Rt = x30: per-site stub
    w.extend([0, 0])                                                                  # alignment zeros
    starts.append(len(w))                                                             # small leaf between zeros: rule E
    w.extend([0x91002108, 0x52800029])
    exp[len(w)] = 'T'
    w.extend([ldop(0, 3, 0, 0, 9, 8, 8), RET, 0, 0])
    tab = len(w)                                                                      # a table inside __text: rule C
    w.extend([0x00000001, 0x0000FFFF])
    exp[len(w)] = 'D'
    w.extend([ldop(0, 3, 0, 0, 9, 8, 8), 0x00000002, 0x00000003])
    fn([NOP])
    dic = (len(w), 3)                                                                 # LC_DATA_IN_CODE range
    exp[len(w) + 1] = 'D'
    w.extend([0xD503201F, ldop(2, 2, 0, 0, 1, 2, 3), 0xD503201F])
    fn([('T', ldop(3, 2, 1, 0, 5, 6, 7))])
    return w, starts, dic, exp, tab


def macho(words, starts, dic, textsize=0x8000, textoff=0x1000, cpusub=2, crypt=False):
    """a thin MH_EXECUTE: __TEXT (header, padding, __text at textoff), __LINKEDIT (function starts, data in code)"""
    code = struct.pack(f'<{len(words)}I', *words)
    fs = bytearray()
    prev = BASE
    for s in starts:
        a = BASE + textoff + 4 * s
        fs += uleb(a - prev)
        prev = a
    fs += b'\0'
    fs += b'\0' * (-len(fs) % 8)
    dicb = struct.pack('<IHH', textoff + 4 * dic[0], 4 * dic[1], 1)
    le = bytes(fs) + dicb
    leoff = textsize
    cmds = bytearray()
    sect = struct.pack('<16s16sQQIIIIIIII', b'__text', b'__TEXT', BASE + textoff, len(code), textoff, 2, 0, 0,
                       0x80000400, 0, 0, 0)
    cmds += struct.pack('<II16sQQQQiiII', 0x19, 72 + 80, b'__TEXT', BASE, textsize, 0, textsize, 5, 5, 1, 0) + sect
    cmds += struct.pack('<II16sQQQQiiII', 0x19, 72, b'__LINKEDIT', BASE + textsize, 0x4000, leoff, len(le), 1, 1, 0, 0)
    cmds += struct.pack('<IIII', 0x26, 16, leoff, len(fs))
    cmds += struct.pack('<IIII', 0x29, 16, leoff + len(fs), len(dicb))
    if crypt:                                            # LC_ENCRYPTION_INFO_64, cryptid 1 (an App Store binary)
        cmds += struct.pack('<IIIIII', 0x2C, 24, textoff, len(code), 1, 0)
    hdr = struct.pack('<IiiIIIII', 0xFEEDFACF, 0x0100000C, cpusub, 2, 5 if crypt else 4, len(cmds), 0x200085, 0)
    f = bytearray(max(textsize + len(le), 0x1000))      # (the tools skip files under 4 KiB)
    f[:len(hdr)] = hdr
    f[32:32 + len(cmds)] = cmds
    f[textoff:textoff + len(code)] = code
    f[leoff:leoff + len(le)] = le
    return bytes(f)


def fat(thin):
    """fat file: an x86_64 slice (junk words that look like LSE: must stay) and the arm64e slice"""
    junk = bytearray(0x4000)
    junk[0:4] = struct.pack('<I', 0xFEEDFACF)
    junk[0x100:0x104] = struct.pack('<I', ldop(0, 3, 0, 0, 1, 2, 3))
    hdr = struct.pack('>II', 0xCAFEBABE, 2) + struct.pack('>iiIII', 0x01000007, 3, 0x4000, len(junk), 14) + \
        struct.pack('>iiIII', 0x0100000C, 2, 0x8000, len(thin), 14)
    f = bytearray(0x8000 + len(thin))
    f[:len(hdr)] = hdr
    f[0x4000:0x8000] = junk
    f[0x8000:] = thin
    return bytes(f)


def run(*args):
    r = subprocess.run([sys.executable, '-I', TOOL] + list(args), capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


fails = 0


def ok(cond, what):
    global fails
    print(('ok    ' if cond else 'FAIL  ') + what)
    fails += not cond


def sect_words(buf, base, textoff, n):
    return np.frombuffer(buf[base + textoff:base + textoff + 4 * n], '<u4')


def main():
    words, starts, dic, exp, tab = program()
    n = len(words)
    tmp = tempfile.mkdtemp(prefix='macho-lse-test.')
    try:
        root = os.path.join(tmp, 'root')
        os.makedirs(os.path.join(root, 'usr/libexec'))
        os.makedirs(os.path.join(root, 'private/var/x'))
        os.makedirs(os.path.join(root, 'System/Library/Caches/com.apple.dyld'))
        thin = macho(words, starts, dic)
        paths = {'thin': 'usr/libexec/thind', 'fat': 'usr/libexec/fatd', 'var': 'private/var/x/vard',
                 'cache': 'System/Library/Caches/com.apple.dyld/notme', 'small': 'usr/libexec/smalld',
                 'excl': 'usr/libexec/excluded', 'enc': 'usr/libexec/encd'}
        soff = 0x240                                         # no head room (load commands + 256 reach the section)
        small = macho(words, starts, dic, textsize=((soff + 4 * n + 63) & ~63) + 0x180, textoff=soff)
        blobs = {'thin': thin, 'fat': fat(thin), 'var': thin, 'cache': thin, 'small': small, 'excl': thin,
                 'enc': macho(words, starts, dic, crypt=True)}
        for k, p in paths.items():
            open(os.path.join(root, p), 'wb').write(blobs[k])
        os.chmod(os.path.join(root, paths['thin']), 0o4555)           # read-only, set-uid: edited, mode kept
        excl = os.path.join(tmp, 'exclude.txt')
        open(excl, 'w').write('0' * 64 + '  ./usr/libexec/excluded\n')
        last_t = max(i for i, k in exp.items() if k == 'T')
        hot = os.path.join(tmp, 'hot.txt')
        open(hot, 'w').write(f'usr/libexec/smalld {BASE + soff + 4 * last_t:#x}\n')

        rc, out = run('census', root, '--exclude', excl)
        ok(rc == 0 and '3 slices with LSE sites' in out, 'census: thin, fat and small files found (private/var, caches, excluded left out)')
        nsites = sum(1 for k in exp.values() if k in 'TS')
        ok(f'{nsites} need' not in out and f'      {nsites} need' in out or f' {nsites} need' in out, f'census: {nsites} sites per file')

        rc, dout = run('root', root, '--dry-run', '--hot', hot, '--exclude', excl)
        ok(rc == 0 and all(open(os.path.join(root, p), 'rb').read() == blobs[k] for k, p in paths.items()), 'dry run changes nothing')
        log = os.path.join(tmp, 'lse.log')
        rc, out = run('root', root, '--log', log, '--hot', hot, '--exclude', excl)
        ok(rc == 0, 'root run exits 0: ' + out.strip().splitlines()[-1])
        ok(dout.strip().splitlines()[-1] == out.strip().splitlines()[-1], 'the dry run counts what the run does (--hot sites once)')
        after = {k: open(os.path.join(root, p), 'rb').read() for k, p in paths.items()}
        ok(all(len(after[k]) == len(blobs[k]) for k in paths), 'file sizes unchanged')
        ok(os.stat(os.path.join(root, paths['thin'])).st_mode & 0o7777 == 0o4555, 'a read-only set-uid file keeps its mode')
        for k in ('var', 'cache', 'excl', 'enc'):
            ok(after[k] == blobs[k], f'{paths[k]} untouched')
        for k, base in (('thin', 0), ('fat', 0x8000)):
            a = after[k]
            ok(a[base:base + 0x1000 - 0] [:32 + len(M.Slice(np.frombuffer(blobs[k], np.uint8), base).lc)] ==
               blobs[k][base:base + 32 + len(M.Slice(np.frombuffer(blobs[k], np.uint8), base).lc)], f'{k}: header and load commands unchanged')
            sw = sect_words(a, base, 0x1000, n)
            sl = M.Slice(np.frombuffer(a, np.uint8), base)
            regs = M.Slice(np.frombuffer(blobs[k], np.uint8), base).regions()
            good = True
            for i in range(n):
                site = BASE + 0x1000 + 4 * i
                kind = exp.get(i, '-')
                if kind in ('-', 'D'):
                    good &= int(sw[i]) == words[i]
                    continue
                off = ((int(sw[i]) & 0x3FFFFFF) ^ 0x2000000) - 0x2000000
                tgt = site + 4 * off
                good &= (int(sw[i]) >> 26) == 5 and any(s <= tgt < e for s, e in regs)
                rd = lambda ad, m: list(struct.unpack(f'<{m}I', a[sl.foff(ad):sl.foff(ad) + 4 * m]))
                if kind == 'T':
                    t = rd(tgt, 4)
                    bl = ((t[1] & 0x3FFFFFF) ^ 0x2000000) - 0x2000000
                    body = tgt + 4 + 4 * bl
                    bw = L.stub_words(words[i], redzone=0, sp_extra=L.THUNK_SP, ret=True, dual=L.DUAL)
                    good &= t == L.thunk_words(tgt, body, site) and rd(body, len(bw)) == bw and any(s <= body < e for s, e in regs)
                else:
                    st = L.stub_words(words[i])
                    good &= rd(tgt, len(st)) == st and rd(tgt + 4 * len(st), 1)[0] == L.b(site + 4 - (tgt + 4 * len(st)))
            ok(good, f'{k}: every site B -> thunk/stub in the padding with the expected words; data and other words unchanged')
            ok(a[base + 0x1000 + 4 * n:base + 0x8000] != blobs[k][base + 0x1000 + 4 * n:base + 0x8000], f'{k}: tail padding used')
        ok(after['fat'][0x4000:0x8000] == blobs['fat'][0x4000:0x8000], 'fat: the x86_64 slice untouched')
        ok(int(sect_words(after['thin'], 0, 0x1000, n)[tab + 2]) == words[tab + 2], 'rule C: the table word stays')
        lf = [i for i, k in exp.items() if k == 'T' and i > tab - 6 and i < tab]
        ok(all(int(sect_words(after['thin'], 0, 0x1000, n)[i]) != words[i] for i in lf), 'rule E: the leaf between zeros is rewritten')

        sw = sect_words(after['small'], 0, soff, n)
        done = [i for i in exp if exp[i] in 'TS' and int(sw[i]) != words[i]]
        ok(0 < len(done) < nsites and last_t in done, f'small: {len(done)} of {nsites} sites fit, the --hot one among them')
        small_hot = [l for l in open(log) if f'{BASE + soff + 4 * last_t:#x} ' in l and ' S ' in l]
        ok(len(small_hot) == 1, 'small: --hot site receives direct S stub instead of thunk')

        rc, out = run('verify', root, '--log', log)
        ok(rc == 0 and ' 0 bad' in out, 'verify: ' + out.strip())
        rc, out = run('root', root, '--log', log, '--exclude', excl)
        ok(rc == 0 and out.startswith('0 files rewritten'), 'second run: ' + out.strip().splitlines()[-1])
        ok(all(open(os.path.join(root, p), 'rb').read() == after[k] for k, p in paths.items() if k != 'small'), 'second run changes nothing (room-full file aside)')
        rc, out = run('verify', root, '--log', log)
        ok(rc == 0 and ' 0 bad' in out, 'verify after the second run: ' + out.strip())
        rc, out = run('restore', root, '--log', log)
        ok(rc == 0 and ' 0 bad' in out, 'restore: ' + out.strip())
        ok(os.stat(os.path.join(root, paths['thin'])).st_mode & 0o7777 == 0o4555, 'restore keeps the mode too')
        for k, base, to in (('thin', 0, 0x1000), ('fat', 0x8000, 0x1000), ('small', 0, soff)):
            r = open(os.path.join(root, paths[k]), 'rb').read()
            ok(list(sect_words(r, base, to, n)) == words, f'{k}: every section word back after restore')
        bad = os.path.join(tmp, 'bad.log')
        shutil.copy(log, bad)
        rc, out = run('verify', root, '--log', bad)
        ok(rc == 1, 'verify after restore reports the sites as not rewritten')
    finally:
        shutil.rmtree(tmp)
    print('macho-lse-test:', 'all ok' if not fails else f'{fails} FAILED')
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
