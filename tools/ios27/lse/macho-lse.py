#!/usr/bin/env python3
"""macho-lse.py - the LSE rewrite of lse-rewrite.py for the Mach-O files of an iOS root that are outside the dyld caches
(daemons, plug-ins, XPC services, apps, the dylibs of the cryptex), so that the Exynos M3 cores run them without trapping.

The shared cache is rewritten by cache-pipeline.sh (steps 2 and 6). The files outside it kept every LSE atomic, and on a
phone in use they are now where nearly all of the M3's LSE emulation goes (docs/ios27/EIGHT-CORES.md, "Outside the cache").
This tool applies the same rewrite to them, with the same words:

  site      B thunk
  thunk     STR x30, [sp, #-144]! ; BL body ; LDR x30, [sp], #144 ; B site+4         (16 bytes, one per site)
  body      lse-rewrite.stub_words(..., dual=False): exclusive-load / store-exclusive loop with the same
            ordering and result on all cores; shared by cold sites of one encoding, direct per-site stub on --hot sites.
  x30 named by the instruction: a self-contained per-site stub (no BL), as in the cache.

Where the thunks and bodies go: zero bytes inside the file's own __TEXT segment, which is mapped read-execute already:
  tail   from the end of the last __TEXT section to the end of the segment's file range;
  head   from the end of the load commands + 256 bytes (left free for a later load command) to the first __TEXT section.
No segment, load command, symbol or signature blob is added or moved; the file keeps its size. A file whose padding is too
small keeps the sites that do not fit (they trap as before); --hot puts listed sites first.

Code signing: the rewritten pages no longer match the page hashes in the file's signature, exactly as for the PAC rewrite of
steps.d/10-macho-a64e.sh, which edits the same files in place; the root boots with the command line that already allows
that (cs_enforcement_disable=1, cs_integrity_skip=1). Nothing here adds to it.

Encrypted slices (LC_ENCRYPTION_INFO with cryptid != 0) are left alone entirely. Data inside __text is left alone: the words of LC_DATA_IN_CODE ranges, and the words for which rule C of textdata-guard.py
holds without an oracle (an undecodable word - reserved top-level encoding group, or high half zero - within 8 words before
AND after), unless rule E proves them code: the word lies in the straight run that starts at a function start
(LC_FUNCTION_STARTS) and ends, within 16 words and with every word decodable, at an unconditional branch / return whose next
word is zero, a function start or the end of the section (a small leaf function between alignment zeros, which rule C alone
takes for a table entry). Such words are logged "SITE WORD D" and counted as data_left.

  macho-lse.py census ROOT [--exclude LIST]                  per file: sites by kind, bytes needed, bytes free
  macho-lse.py root ROOT --log LOG [--dry-run] [--hot LIST] [--exclude LIST]   rewrite every Mach-O outside the caches
  macho-lse.py file PATH --log LOG [--dry-run] [--hot LIST]  one file (PATH is logged as given)
  macho-lse.py verify ROOT --log LOG                         every logged site, thunk and body holds the expected words
  macho-lse.py restore ROOT --log LOG [--dry-run]            put the original words back (thunks stay as unused bytes)

LOG lines: "F RELPATH SLICE_OFFSET" opens a file, then "SITE WORD T THUNK BODY" | "SITE WORD S STUB N" | "SITE WORD D"
(VM addresses of the file's own link-time layout). The log is appended to, so a second run (which finds nothing left to
do) keeps the first run's lines. --hot LIST: lines "RELPATH VMADDR", sites rewritten before the others of that file.
(a fat file's slice at offset N > 0: "RELPATH@N VMADDR", as hot-sites.py writes it).
--exclude LIST: relative paths to leave alone (e.g. the overlay's MANIFEST.sha256, whose files check-root.sh compares).
Files are modified in place: run it on a copy or a clone of the root (cp -c).
"""
import argparse, importlib.util, os, struct, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('lse_rewrite', os.path.join(HERE, 'lse-rewrite.py'))
L = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(L)

HEAD_RESERVE = 256          # bytes after the load commands that stay free
CPU_ARM64 = 0x0100000C
SKIP_DIRS = ('com.apple.dyld',)


def slices(data):
    """offsets of the arm64 / arm64e slices of a thin or fat Mach-O"""
    raw = bytes(data[:4096])
    if len(raw) < 32:
        return []
    magic = struct.unpack_from('>I', raw)[0]
    out = []
    if magic in (0xCAFEBABE, 0xCAFEBABF):
        n = struct.unpack_from('>I', raw, 4)[0]
        for i in range(min(n, 32)):
            if magic == 0xCAFEBABE:
                ct, _, off, _, _ = struct.unpack_from('>iiIII', raw, 8 + 20 * i)
            else:
                ct, _, off, _, _, _ = struct.unpack_from('>iiQQII', raw, 8 + 32 * i)
            if ct == CPU_ARM64:
                out.append(off)
    elif struct.unpack_from('<I', raw)[0] == 0xFEEDFACF and struct.unpack_from('<i', raw, 4)[0] == CPU_ARM64:
        out.append(0)
    return out


def uleb_starts(buf, first):
    out, a, i = [], first, 0
    while i < len(buf):
        d = sh = 0
        while True:
            b = buf[i]
            i += 1
            d |= (b & 0x7F) << sh
            sh += 7
            if not b & 0x80 or i >= len(buf):
                break
        if d == 0:
            break
        a += d
        out.append(a)
    return out


class Slice:
    """one arm64 slice: segments, pure-instruction sections, function starts, data-in-code, free __TEXT room"""

    def __init__(self, data, base):
        self.data, self.base = data, base
        hdr = bytes(data[base:base + 32])
        if struct.unpack_from('<I', hdr)[0] != 0xFEEDFACF:
            raise ValueError('not a 64-bit Mach-O slice')
        self.ncmds, self.sizeofcmds = struct.unpack_from('<II', hdr, 16)
        lc = bytes(data[base + 32:base + 32 + self.sizeofcmds])
        self.lc = lc
        self.segs, self.text, fst, dic = [], None, None, None
        self.encrypted = False
        textsects = []
        off = 0
        for _ in range(self.ncmds):
            cmd, csz = struct.unpack_from('<II', lc, off)
            if cmd == 0x19:
                name = lc[off + 8:off + 24].split(b'\0')[0]
                va, vs, fo, fs = struct.unpack_from('<QQQQ', lc, off + 24)
                self.segs.append((name, va, vs, fo, fs))
                if name == b'__TEXT':
                    self.text = (va, vs, fo, fs)
                    for s in range(struct.unpack_from('<I', lc, off + 64)[0]):
                        so = off + 72 + 80 * s
                        a, sz = struct.unpack_from('<QQ', lc, so + 32)
                        if sz:
                            textsects.append((a, sz))
            elif cmd == 0x26:
                fst = struct.unpack_from('<II', lc, off + 8)
            elif cmd == 0x29:
                dic = struct.unpack_from('<II', lc, off + 8)
            elif cmd in (0x21, 0x2C) and struct.unpack_from('<I', lc, off + 16)[0]:
                self.encrypted = True                               # LC_ENCRYPTION_INFO{,_64} cryptid != 0: __TEXT is ciphertext
            off += csz
        self.textsects = sorted(textsects)
        self.code = [] if self.encrypted else list(L.text_sections(lc, self.ncmds))   # (addr, size, fileoff) of pure-instruction sections
        self.fstarts = np.zeros(0, np.int64)
        if fst and fst[1] and self.text:
            self.fstarts = np.array(uleb_starts(bytes(data[base + fst[0]:base + fst[0] + fst[1]]), self.text[0]), np.int64)
        self.dic = []                                               # [(start vmaddr, end vmaddr)]
        if dic and dic[1] and self.text:
            for o, ln, _k in struct.iter_unpack('<IHH', bytes(data[base + dic[0]:base + dic[0] + dic[1] // 8 * 8])):
                if ln:
                    a = self.addr_of_foff(o)
                    if a is not None:
                        self.dic.append((a, a + ln))

    def addr_of_foff(self, o):
        for _, va, vs, fo, fs in self.segs:
            if fo <= o < fo + fs and fs:
                return va + o - fo
        return None

    def foff(self, addr):
        """file offset (from the start of the file, not the slice) of a VM address inside a segment's file range"""
        for _, va, vs, fo, fs in self.segs:
            if va <= addr < va + min(vs, fs):
                return self.base + fo + addr - va
        raise ValueError(f'{addr:#x} is not in a file-backed segment range')

    def regions(self):
        """free zero-filled ranges [start, end) of __TEXT (VM addresses), 64-byte aligned starts"""
        if not self.text or not self.textsects or self.encrypted:
            return []
        va, vs, fo, fs = self.text
        segend = va + min(vs, fs)
        out = []
        tail = max(a + s for a, s in self.textsects)
        head0 = va + 32 + self.sizeofcmds + HEAD_RESERVE if fo == 0 else None
        cands = [((tail + 63) & ~63, segend)]
        if head0 is not None:
            cands.append(((head0 + 63) & ~63, self.textsects[0][0] & ~15))
        for s, e in cands:
            if e - s < 64:
                continue
            v = np.asarray(self.data[self.foff(s):self.foff(s) + (e - s)])
            nz = np.flatnonzero(v)
            if len(nz):                       # an earlier run (or anything else) lives there: start after it
                s = (s + int(nz[-1]) + 64) & ~63
            if e - s >= 64:
                out.append([s, e])
        return sorted(out)

    def words(self, addr, size, writable):
        o = self.foff(addr)
        v = self.data[o:o + (size & ~3)]
        return v.view(np.uint32) if writable else np.array(v).view(np.uint32)


def undecodable(w):
    """oracle-free: the reserved top-level encoding groups (op0 = 0000..0011, SME/SVE/unallocated) or a zero high half"""
    return (((w >> 25) & 0xF) <= 3) | (w < 0x10000)


def block_end(w):
    """unconditional B, BR, RET, BRK, ERET and their pointer-auth forms"""
    return (((w & 0xFC000000) == 0x14000000) | ((w & 0xFFFFFC1F) == 0xD61F0000) | ((w & 0xFFFFFC1F) == 0xD65F0000) |
            ((w & 0xFEFFF800) == 0xD61F0800) | ((w & 0xFFFFFBFF) == 0xD65F0BFF) | ((w & 0xFFE0001F) == 0xD4200000) |
            ((w & 0xFFFFFBFF) == 0xD69F0BFF) | (w == 0xD69F03E0))


def rule_c(w, d):
    inv = undecodable(w)
    n = len(w)
    cs = np.concatenate(([0], np.cumsum(inv)))
    return ((cs[d] - cs[np.maximum(d - 8, 0)]) >= 1) & ((cs[np.minimum(d + 9, n)] - cs[np.minimum(d + 1, n)]) >= 1)


def rule_e(w, d, fidx, maxlen=16):
    """bool per index in d: proven code (straight run from a function start to an unconditional block end, see the top)"""
    inv = undecodable(w)
    brk = inv | block_end(w)
    fset = set(int(x) for x in fidx)
    out = np.zeros(len(d), bool)
    n = len(w)
    for k, i in enumerate(d):
        j = np.searchsorted(fidx, i, side='right') - 1
        if j < 0:
            continue
        f = int(fidx[j])
        if f < 0 or i - f >= maxlen or brk[f:i].any() or inv[i]:
            continue
        t = i
        while t < n and t - f < maxlen and not brk[t]:
            t += 1
        if t >= n or t - f >= maxlen or inv[t]:
            continue
        nxt = t + 1
        out[k] = nxt >= n or w[nxt] == 0 or nxt in fset
    return out


def lse_mask(w):
    return (((w & L.M_CAS[0]) == L.M_CAS[1]) | (((w & L.M_CASP[0]) == L.M_CASP[1]) & (((w >> 10) & 31) == 31)) |
            (((w & L.M_ATOM[0]) == L.M_ATOM[1]) & ((((w >> 15) & 1) == 0) | (((w >> 12) & 7) == 0))))


def keep_idx(sl, addr, w):
    """indexes of the section words at addr that are data (see the top)"""
    n = len(w)
    keep = np.zeros(n, bool)
    for lo, hi in sl.dic:
        a, b = max(lo - addr, 0) // 4, min(-(-(hi - addr) // 4), n)
        if a < b:
            keep[a:b] = True
    d = np.flatnonzero(lse_mask(w))
    if len(d):
        c = rule_c(w, d)
        dc = d[c]
        if len(dc):
            e = rule_e(w, dc, (sl.fstarts - addr) // 4)
            keep[dc[~e]] = True
    return np.flatnonzero(keep).astype(np.int64)


def census_slice(sl):
    cnt, enc, left = {}, set(), 0
    for addr, size, _ in sl.code:
        w = sl.words(addr, size, False)
        k = set(keep_idx(sl, addr, w).tolist())
        for i in np.flatnonzero(lse_mask(w)):
            if int(i) in k:
                left += 1
                continue
            kind = L.lse_kind(int(w[i]))
            cnt[kind] = cnt.get(kind, 0) + 1
            enc.add(int(w[i]))
    nsite = sum(cnt.values())
    body = 0
    for e in enc:
        bw = L.stub_words(e, redzone=0, sp_extra=L.THUNK_SP, ret=True, dual=L.DUAL)
        body += (4 * len(bw) + 15) & ~15 if bw else 4 * (len(L.stub_words(e) or []) + 1)
    free = sum(e - s for s, e in sl.regions())
    return nsite, cnt, 16 * nsite + body, free, left


def rewrite_slice(sl, dry, log, hot=()):
    regions = sl.regions()
    stats = {}
    if not regions:
        n = census_slice(sl)[0]
        if n:
            stats['no_room'] = n
        return stats
    pool = L.Pool(regions)
    bodies = L.Bodies(pool, dual=L.DUAL)

    def write_at(addr, b):
        o = sl.foff(addr)
        sl.data[o:o + len(b)] = np.frombuffer(b, dtype=np.uint8)
    secs = []
    for addr, size, _ in sl.code:
        lo = addr
        hi = addr + (size & ~3)
        # never a site inside a pool region (they are outside the sections by construction; be sure)
        if any(s < hi and lo < e for s, e in regions):
            raise ValueError(f'pool overlaps section at {addr:#x}')
        w = sl.words(addr, size, not dry)
        secs.append((addr, w, keep_idx(sl, addr, w)))
    for h in sorted(hot):                     # listed sites first: direct per-site stubs (no thunk indirection)
        for addr, w, keep in secs:
            if addr <= h < addr + 4 * len(w):
                i = (h - addr) // 4
                if i in set(keep.tolist()):
                    continue
                before = sum(stats.get(k, 0) for k in ('cas', 'casp', 'ldop', 'swp'))
                L.rewrite_section(w[i:i + 1], h, pool, write_at, stats, log, dry, None,
                                  read_word=L.make_sec_reader(w, addr), dual=L.DUAL)
                if dry and sum(stats.get(k, 0) for k in ('cas', 'casp', 'ldop', 'swp')) > before:
                    w[i] = L.b(0)             # dry run: w is a copy; keep the main pass from counting the site again
    for addr, w, keep in secs:
        L.rewrite_section(w, addr, pool, write_at, stats, log, dry, bodies, keep=keep, dual=L.DUAL)
    stats['pool_left'] = pool.left()
    return stats


def walk(root, exclude=()):
    seen = set()
    for d, dirs, files in os.walk(root):
        dirs[:] = sorted(x for x in dirs if x not in SKIP_DIRS)
        rel_d = os.path.relpath(d, root)
        if rel_d == 'private/var' or rel_d.startswith('private/var/'):
            dirs[:] = []
            continue
        for f in sorted(files):
            p = os.path.join(d, f)
            rel = os.path.relpath(p, root)
            if rel in exclude:
                continue
            try:
                st = os.lstat(p)
            except OSError:
                continue
            if not os.path.isfile(p) or os.path.islink(p) or st.st_size < 4096 or (st.st_dev, st.st_ino) in seen:
                continue
            with open(p, 'rb') as fh:
                h = fh.read(4)
            if h not in (b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\xca\xfe\xba\xbf'):
                continue
            seen.add((st.st_dev, st.st_ino))
            yield p, rel


def read_list(path):
    out = {}
    if path:
        for ln in open(path):
            p = ln.split('#')[0].split()
            if len(p) >= 2:
                out.setdefault(p[0], set()).add(int(p[1], 16))
    return out


def read_exclude(path):
    ex = set()
    if path:
        for ln in open(path):
            ln = ln.rstrip('\n')
            if not ln or ln.startswith('#'):
                continue
            f = ln.split('  ', 1)[1] if '  ' in ln else ln      # MANIFEST.sha256 lines "HASH  ./path" or plain paths
            ex.add(os.path.normpath(f[2:] if f.startswith('./') else f.lstrip('/')))
    return ex


def do_file(p, rel, dry, log, hot, tot):
    mode = os.lstat(p).st_mode
    if not dry and not os.access(p, os.W_OK):
        os.chmod(p, mode | 0o200)             # read-only files (setuid tools): writable for the edit, the mode put back after
    try:
        return _do_file(p, rel, dry, log, hot, tot)
    finally:
        if not dry and (os.lstat(p).st_mode & 0o7777) != (mode & 0o7777):
            os.chmod(p, mode & 0o7777)        # also the set-id bits a write may have cleared


def _do_file(p, rel, dry, log, hot, tot):
    data = np.memmap(p, dtype=np.uint8, mode='r' if dry else 'r+')
    n = 0
    for base in slices(data):
        sl = Slice(data, base)
        if log:
            log.write(f'F {rel} {base}\n')
        st = rewrite_slice(sl, dry, log, hot.get(rel if base == 0 else f'{rel}@{base}', ()))
        for k, v in st.items():
            tot[k] = tot.get(k, 0) + v
        n += sum(st.get(k, 0) for k in ('cas', 'casp', 'ldop', 'swp'))
        if st.get('no_room'):
            tot['files_no_room'] = tot.get('files_no_room', 0) + 1
    if not dry:
        data.flush()
    return n


def check_log(root, logp, restore=False, dry=False):
    ok = bad = 0
    fixmode = []
    data = sl = None
    def rd1(a):
        for ca, csz, _ in sl.code:
            if ca <= a < ca + (csz & ~3):
                return struct.unpack('<I', bytes(data[sl.foff(a):sl.foff(a) + 4]))[0]
        return None
    rd = lambda a, n: struct.unpack(f'<{n}I', bytes(data[sl.foff(a):sl.foff(a) + 4 * n]))
    for line in open(logp):
        f = line.split()
        if not f or f[0].startswith('#'):
            continue
        if f[0] == 'F':
            if data is not None and restore and not dry:
                data.flush()
            p = os.path.join(root, line[2:].rsplit(' ', 1)[0])
            if restore and not dry and not os.access(p, os.W_OK):
                pmode = os.lstat(p).st_mode & 0o7777
                os.chmod(p, pmode | 0o200)
                fixmode.append((p, pmode))
            data = np.memmap(p, dtype=np.uint8, mode='r+' if restore and not dry else 'r')
            sl = Slice(data, int(f[-1]))
            continue
        if len(f) == 3 and f[2] == 'D':
            continue
        site, word, typ, at = int(f[0], 16), int(f[1], 16), f[2], int(f[3], 16)
        cur = rd(site, 1)[0]
        if restore:
            if cur == L.b(at - site):
                if not dry:
                    o = sl.foff(site)
                    data[o:o + 4] = np.frombuffer(struct.pack('<I', word), dtype=np.uint8)
                ok += 1
            elif cur == word:
                ok += 1                     # already restored
            else:
                bad += 1
            continue
        good = cur == L.b(at - site)
        if typ == 'T':
            body = int(f[4], 16)
            good = good and list(rd(at, 4)) == L.thunk_words(at, body, site)
            bw = L.stub_words(word, redzone=0, sp_extra=L.THUNK_SP, ret=True, dual=L.DUAL)
            good = good and bw is not None and list(rd(body, len(bw))) == bw
        else:
            nz, dead = L.site_liveness(rd1, site)
            sw = L.stub_words(word, dual=L.DUAL, nzcv_dead=nz, dead_regs=dead)
            good = good and sw is not None and list(rd(at, len(sw))) == sw and \
                rd(at + 4 * len(sw), 1)[0] == L.b(site + 4 - (at + 4 * len(sw)))
        ok += good
        bad += not good
        if not good and bad <= 10:
            print('MISMATCH', line.strip())
    if data is not None and restore and not dry:
        data.flush()
    for p, m in fixmode:
        os.chmod(p, m)
    return ok, bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('mode', choices=['census', 'root', 'file', 'verify', 'restore'])
    ap.add_argument('path')
    ap.add_argument('--log')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--hot')
    ap.add_argument('--exclude')
    ap.add_argument('--top', type=int, default=40)
    a = ap.parse_args()
    if a.mode in ('verify', 'restore'):
        ok, bad = check_log(a.path, a.log, a.mode == 'restore', a.dry_run)
        print(f'{a.mode}: {ok} ok, {bad} bad')
        sys.exit(1 if bad else 0)
    ex = read_exclude(a.exclude)
    if a.mode == 'census':
        rows, tot = [], {}
        for p, rel in walk(a.path, ex):
            try:
                data = np.memmap(p, dtype=np.uint8, mode='r')
                for base in slices(data):
                    n, cnt, need, free, left = census_slice(Slice(data, base))
                    if n or left:
                        rows.append((n, need, free, left, rel, cnt))
            except Exception as e:
                print('ERR', rel, e, file=sys.stderr)
        rows.sort(key=lambda r: -r[0])
        fit = sum(r[0] for r in rows if r[1] <= r[2])
        print(f'{len(rows)} slices with LSE sites: {sum(r[0] for r in rows)} sites, {fit} in files with room for all of theirs, '
              f'{sum(r[3] for r in rows)} data words left')
        for n, need, free, left, rel, cnt in rows[:a.top]:
            print(f'{n:7} need {need:7} free {free:7} {"fits" if need <= free else "PART"} data {left:3} {rel} {cnt}')
        return
    log = open(a.log, 'a') if a.log else None
    if log:
        log.write(f'# macho-lse {a.mode} {a.path}{" dry-run" if a.dry_run else ""}\n')
    hot = read_list(a.hot)
    tot, nf, errs = {}, 0, 0
    items = [(a.path, a.path)] if a.mode == 'file' else walk(a.path, ex)
    for p, rel in items:
        try:
            if do_file(p, rel, a.dry_run, log, hot, tot):
                nf += 1
        except Exception as e:
            errs += 1
            print('ERR', rel, e, file=sys.stderr)
    if log:
        log.close()
    tot.pop('pool_left', None)
    print(nf, 'files rewritten', dict(sorted(tot.items())), 'errors', errs)
    sys.exit(1 if errs else 0)


if __name__ == '__main__':
    main()
