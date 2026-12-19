#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""AOT rewriter for all remaining non-ARMv8.0 instructions using __TEXT padding and subcache VA gaps."""
import argparse
import importlib.util as _ilu
import json
import os
import struct
import sys
import numpy as np


def _load(name, path):
    sp = _ilu.spec_from_file_location(name, path)
    m = _ilu.module_from_spec(sp)
    sp.loader.exec_module(m)
    return m


_HERE = os.path.dirname(os.path.abspath(__file__))
_LSE_DIR = os.path.normpath(os.path.join(os.path.dirname(os.path.realpath(__file__)), '..', '..', '..', '..', 'lse'))
for _p in (_HERE, _LSE_DIR):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import lse_stubs as _ls
from lse_stubs import (
    M_CAS, M_CASP, M_ATOM, lse_kind, stub_words, site_liveness, word_with_rn, b,
    text_sections, text_seg, Cache, Pool, cache_pool, THUNK_SP, HOT, thunk_words,
    Bodies as _LseBodies, textdata_idx, rewrite_section as _lse_rewrite_section,
)

fp16mod = _load('fp16_stub', os.path.join(_HERE, 'fp16_stub.py'))
miscmod = _load('misc_stub', os.path.join(_HERE, 'misc_stub.py'))
dsc_header = _load('dsc_header', os.path.join(_HERE, 'dsc_header.py'))

LSE_KEYS = {'lse_cas', 'lse_casp', 'lse_swp', 'lse_ldadd', 'lse_ldclr', 'lse_ldeor', 'lse_ldset',
            'lse_ldsmax', 'lse_ldsmin', 'lse_ldumax', 'lse_ldumin'}
PAGE = 0x4000
DUAL = False


def census_words(w, c):
    def cnt(name, m):
        c[name] = c.get(name, 0) + int(m.sum())
    cas = (w & M_CAS[0]) == M_CAS[1]
    casp = ((w & M_CASP[0]) == M_CASP[1]) & (((w >> 10) & 31) == 31)
    atom = (w & M_ATOM[0]) == M_ATOM[1]
    o3, opc = (w >> 15) & 1, (w >> 12) & 7
    ldop = atom & (o3 == 0)
    cnt('lse_cas', cas)
    cnt('lse_casp', casp)
    for i, n in enumerate(('add', 'clr', 'eor', 'set', 'smax', 'smin', 'umax', 'umin')):
        cnt('lse_ld' + n, ldop & (opc == i))
    cnt('lse_ldop_rt_zr(st<op>)', ldop & ((w & 31) == 31))
    cnt('lse_swp', atom & (o3 == 1) & (opc == 0))
    ord_ = (w >> 22) & 3
    cnt('lse_ldop/swp_AL', (ldop | (atom & (o3 == 1) & (opc == 0))) & (ord_ == 3))
    cnt('lse_cas_AL', cas & (((w >> 22) & 1) == 1) & (((w >> 15) & 1) == 1))
    cnt('lse_rn_sp', (cas | casp | ldop | (atom & (o3 == 1) & (opc == 0))) & (((w >> 5) & 31) == 31))
    cnt('lrcpc_ldapr', atom & (o3 == 1) & (opc == 4) & (((w >> 16) & 31) == 31) & (((w >> 22) & 3) == 2))
    cnt('lrcpc2_ldapur/stlur', (w & 0x3F200C00) == 0x19000000)
    cnt('lor_ldlar/stllr', ((w & 0x3FFFFC00) == 0x08DF7C00) | ((w & 0x3FFFFC00) == 0x089F7C00))
    cnt('rdm_sqrdmlah/sh', ((w & 0xBF20F400) == 0x2E008400) | ((w & 0xFF20F400) == 0x7E008400) |
        ((w & 0xBF00D400) == 0x2F00D000) | ((w & 0xFF00D400) == 0x7F00D000))
    cnt('dotprod_sdot/udot', ((w & 0x9FE0FC00) == 0x0E809400) | ((w & 0x9FC0F400) == 0x0F80E000))
    cnt('fp16_scalar_arith', ((w & 0xFF200C00) == 0x1EE00800) | ((w & 0xFFC00000) == 0x1FC00000) |
        ((w & 0xFF20FC07) == 0x1EE02000) | ((w & 0xFF20FC07) == 0x1EE02008) |
        (((w & 0xFF207C00) == 0x1EE04000) & ((((w >> 15) & 0x3f) <= 3) | ((((w >> 15) & 0x3f) >> 3) == 1))))
    cnt('fp16_int_conv/fmov_h', (w & 0x7FE0FC00) == 0x1EE00000)
    cnt('fp16_simd', ((w & 0x9F60C400) == 0x0E400400) | ((w & 0x9F7E0C00) == 0x0E780800))
    cnt('dpb_dc_cvap', (w & 0xFFFFFFE0) == 0xD50B7C20)
    cnt('v83_fjcvtzs', (w & 0xFFFFFC00) == 0x1E7E0000)
    cnt('v83_fcadd', (w & 0xBF20EC00) == 0x2E00E400)
    cnt('v83_fcmla', ((w & 0xBF20E400) == 0x2E00C400) | ((w & 0xBF009400) == 0x2F001000))
    cnt('v84_flagm(cfinv/rmif/setf)', ((w & 0xFFFFFFFF) == 0xD500401F) | ((w & 0xFFE07C10) == 0xBA000400) |
        ((w & 0xFFFFBC1F) == 0x3A00080D))
    cnt('v85_frint32/64', (w & 0xFF7E7C00) == 0x1E284000)
    cnt('v84_fhm_fmlal', (w & 0x9FA0EC00) == 0x0E20EC00)
    cnt('sha3/sha512', ((w & 0xFFE08000) == 0xCE000000) | ((w & 0xFFE0F000) == 0xCE608000) |
        ((w & 0xFFFFF000) == 0xCEC08000) | ((w & 0xFFE00000) == 0xCE800000))


def parse_header_maps(hdr):
    mo, mc = struct.unpack_from('<II', hdr, 0x10)
    maps = [struct.unpack_from('<QQQII', hdr, mo + 32 * i) for i in range(mc)]
    wo = wc = 0
    mws = []
    if mo >= 0x140:
        wo, wc = struct.unpack_from('<II', hdr, 0x138)
        mws = [struct.unpack_from('<QQQQQQII', hdr, wo + 56 * i) for i in range(wc)]
    return mo, mc, wo, wc, maps, mws


class GapPool:
    MINGAP = 0x8000

    def __init__(self, c):
        import collections
        nmaps = collections.Counter(p for _, _, p, _, _ in c.maps)
        rows = sorted((a, a + s, p, init, o) for a, s, p, o, init in c.maps)
        self.gaps = []
        for (a0, e0, p0, i0, fo0), (a1, e1, p1, i1, fo1) in zip(rows, rows[1:]):
            g0, g1 = e0, a1
            if g1 - g0 < self.MINGAP or not ((i0 & 4) or (i1 & 4)):
                continue
            assert g0 % PAGE == 0 and g1 % PAGE == 0, (hex(g0), hex(g1))
            if (i0 & 4) and p0 != c.main and not p0.startswith('GAP:') and nmaps[p0] == 1 and fo0 == 0:
                self.gaps.append({'start': g0, 'end': g1, 'owner': p0, 'name': f'GAP:{g0:x}'})
        with open(c.main, 'rb') as f:
            shared_start, shared_size = dsc_header.shared_region(f.read(0x100))
        for g in self.gaps:
            assert shared_start <= g['start'] and g['end'] <= shared_start + shared_size
            c.add_virtual(g['start'], g['end'] - g['start'], g['name'])

    def regions(self):
        return [[g['start'], g['end']] for g in self.gaps]

    def finalize(self, c, pool, log=None):
        for mm in list(c.files.values()):
            if isinstance(mm, np.memmap):
                mm.flush()
        used = []
        for g in self.gaps:
            j = [r[0] for r in pool.regions].index(g['start'])
            n = pool.cur[j] - g['start']
            if n > 0:
                used.append((g, (n + PAGE - 1) & ~(PAGE - 1)))
        bufs = {g['name']: bytes(c.files[g['name']][:size]) for g, size in used}
        for k in [k for k, v in c.files.items() if isinstance(v, np.memmap)]:
            del c.files[k]
        table, seen = [], set()
        for g, size in used:
            owner = g['owner']
            assert owner not in seen, owner
            seen.add(owner)
            data = bytearray(open(owner, 'rb').read())
            mo, mc, wo, wc, maps, _ = parse_header_maps(data[:PAGE])
            assert mc == 1 and wc in (0, 1), (owner, mc, wc)
            a, s, o, mx, ip = maps[0]
            assert o == 0 and a + s == g['start'] and mx == 5 and ip == 5, (owner, maps)
            cso, css = struct.unpack_from('<QQ', data, 0x28)
            assert cso == s and cso + css == len(data), (owner, hex(cso), hex(css), len(data))
            for off in range(0, dsc_header.fixed_header_end(data), 4):
                if off in (0x28, 0x2C):
                    continue
                v = struct.unpack_from('<I', data, off)[0]
                assert not (s < v <= len(data)), (owner, hex(off), hex(v))
            stub = bufs[g['name']]
            assert len(stub) == size
            new = bytearray(data[:s]) + stub + data[s:]
            struct.pack_into('<Q', new, mo + 8, s + size)
            if wc:
                assert struct.unpack_from('<Q', new, wo + 8)[0] == s
                struct.pack_into('<Q', new, wo + 8, s + size)
            struct.pack_into('<Q', new, 0x28, cso + size)
            open(owner + '.new', 'wb').write(new)
            os.replace(owner + '.new', owner)
            table.append((os.path.basename(owner), g['start'], size, s))
        for t in table:
            line = f'# GROWMAP {t[0]} va={t[1]:#x} size={t[2]:#x} text_end_foff={t[3]:#x}'
            print(line)
            if log:
                log.write(line + '\n')
        return table


def gen_body(w):
    if lse_kind(w) not in (None, 'ldapr'):
        return stub_words(w, redzone=0, sp_extra=THUNK_SP, ret=True, dual=DUAL)
    if fp16mod.is_fp16(w):
        try:
            return fp16mod.stub_words_fp16(w, own_frame=True)
        except Exception:
            return None
    try:
        return miscmod.stub_words_misc(w)
    except Exception:
        return None


_INPL = None
_HANDLED = None


def _build_handled():
    import glob as _g
    words = set()
    for f in _g.glob(os.path.join(_HERE, 'oracle', '*', 'all.txt')):
        for line in open(f):
            p = line.rstrip('\n').split('\t')
            if len(p) < 2:
                continue
            try:
                words.add(int(p[0], 16))
            except Exception:
                continue
    global _INPL
    _INPL = {}
    for w in words:
        if lse_kind(w) is None:
            r = miscmod.rewrite_inplace(w)
            if r is not None:
                _INPL[w] = r
    handled = [w for w in words if w not in _INPL and gen_body(w) is not None]
    return np.array(sorted(handled), dtype='<u4')


def inscope_thunk_mask(w):
    global _HANDLED
    if _HANDLED is None:
        _HANDLED = _build_handled()
    return np.isin(w, _HANDLED)


class Bodies(_LseBodies):
    def __init__(self, pool):
        super().__init__(pool, gen=gen_body)


def rewrite_section(words, addr, pool, write_at, stats, log, dry, bodies=None, far=False, keep=None):
    inscope_thunk_mask(np.zeros(0, '<u4'))
    _lse_rewrite_section(
        words, addr, pool, write_at, stats, log, dry, bodies=bodies, far=far, keep=keep,
        dual=DUAL, mask_fn=inscope_thunk_mask, inpl=_INPL,
        kind_fn=lambda w: lse_kind(w) or ('fp16' if fp16mod.is_fp16(w) else 'misc'),
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('mode', choices=['census', 'cache', 'macho', 'verify', 'restore'])
    ap.add_argument('path')
    ap.add_argument('--only', nargs='*', default=[])
    ap.add_argument('--skip', nargs='*', default=['libcorecrypto'])
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--log')
    ap.add_argument('--pool-sym')
    ap.add_argument('--json', help='census: write per-image LSE counts here')
    ap.add_argument('--no-gaps', action='store_true', help='cache mode: do NOT use unmapped VA gaps')
    ap.add_argument('--far', action='store_true', help='cache mode: far thunk placement for HOT images')
    ap.add_argument('--per-image', action='store_true')
    ap.add_argument('--no-thunks', action='store_true', help='self-contained per-site stubs only')
    ap.add_argument('--dual', action='store_true', help='A55 native / M3 LL/SC TPIDR_EL0 dispatch')
    ap.add_argument('--no-dual', action='store_true', help='LL/SC on every core (default)')
    a = ap.parse_args()
    log = open(a.log, 'w') if a.log and a.mode in ('cache', 'macho') else None
    global DUAL
    DUAL = bool(a.dual and not a.no_dual)

    if a.mode == 'census':
        c = Cache(a.path, True)
        tot, nimg, ninsn, per = {}, 0, 0, []
        for path, _, lc, ncmds in c.images(a.only, ()):
            ci = {}
            for addr, size, _ in text_sections(lc, ncmds):
                v = c.view(addr, size & ~3)
                if v is None:
                    continue
                w = np.asarray(v).view(np.uint32)
                ninsn += len(w)
                census_words(w, ci)
            for k, v in ci.items():
                tot[k] = tot.get(k, 0) + v
            per.append((sum(v for k, v in ci.items() if k in LSE_KEYS), path))
            nimg += 1
        print(f'{nimg} images, {ninsn} instructions')
        for k in sorted(tot):
            print(f'  {k:32s} {tot[k]:10d}  ({1000.0 * tot[k] / max(ninsn, 1):.3f}/1000)')
        if a.per_image:
            for n, p in sorted(per, reverse=True):
                if n:
                    print(f'  {n:8d} {p}')
        if a.json:
            json.dump({p: n for n, p in per}, open(a.json, 'w'), indent=0)
        return

    if a.mode in ('verify', 'restore'):
        c = Cache(a.path, a.mode == 'verify' or a.dry_run)
        bad = ok = 0
        rd = lambda ad, n: struct.unpack(f'<{n}I', bytes(c.view(ad, 4 * n)))
        def rd1(ad):
            v = c.view(ad, 4)
            return None if v is None else struct.unpack('<I', bytes(v))[0]
        for line in open(a.log):
            if line.startswith('#'):
                continue
            f = line.split()
            if len(f) == 3 and f[2] == 'D':
                continue
            site, word, typ, at = int(f[0], 16), int(f[1], 16), f[2], int(f[3], 16)
            cur = rd(site, 1)[0]
            if a.mode == 'restore':
                if cur == b(at - site):
                    if not a.dry_run:
                        c.view(site, 4)[:] = np.frombuffer(struct.pack('<I', word), dtype=np.uint8)
                    ok += 1
                else:
                    bad += 1
                continue
            good = cur == b(at - site)
            if typ == 'T':
                body = int(f[4], 16)
                good = good and list(rd(at, 4)) == thunk_words(at, body, site)
                bw = gen_body(word)
                good = good and bw is not None and list(rd(body, len(bw))) == bw
            else:
                nz, dead = site_liveness(rd1, site)
                sw = stub_words(word, dual=DUAL, nzcv_dead=nz, dead_regs=dead)
                good = good and sw is not None and list(rd(at, len(sw))) == sw and \
                    rd(at + 4 * len(sw), 1)[0] == b(site + 4 - (at + 4 * len(sw)))
            ok += good
            bad += not good
            if not good and bad < 10:
                print('MISMATCH', line.strip())
        if a.mode == 'restore' and not a.dry_run:
            for mm in c.files.values():
                mm.flush()
        print(f'{a.mode}: {ok} ok, {bad} bad')
        sys.exit(1 if bad else 0)

    if a.mode == 'cache':
        c = Cache(a.path, a.dry_run)
        gp = None if a.no_gaps else GapPool(c)
        pool = cache_pool(c, a.skip, gp.regions() if gp else ())
        print(f'pool: {len(pool.regions)} regions, {pool.left()} bytes'
              + (f' (of which {len(gp.gaps)} gaps, {sum(g["end"] - g["start"] for g in gp.gaps)} bytes)' if gp else ''))

        def write_at(addr, data):
            v = c.view(addr, len(data))
            v[:] = np.frombuffer(data, dtype=np.uint8)
        bodies = None if a.no_thunks else Bodies(pool)
        stats, nimg = {}, 0
        imgs = list(c.images(a.only, a.skip))

        def lse_count(lc, ncmds):
            n = 0
            for addr, size, _ in text_sections(lc, ncmds):
                v = c.view(addr, size & ~3)
                if v is None:
                    continue
                w = np.asarray(v).view(np.uint32)
                n += int((((w & M_CAS[0]) == M_CAS[1]) | ((w & M_ATOM[0]) == M_ATOM[1])).sum())
            return n

        def prio(path):
            for k, h in enumerate(HOT):
                if h in path:
                    return k
            return len(HOT)
        order = sorted(imgs, key=lambda x: (prio(x[0]), lse_count(x[2], x[3]) if prio(x[0]) == len(HOT) else 0))
        for path, _, lc, ncmds in order:
            before = dict(stats)
            for addr, size, _ in text_sections(lc, ncmds):
                v = c.view(addr, size & ~3)
                if v is None:
                    continue
                w = v.view(np.uint32) if not a.dry_run else np.array(v).view(np.uint32)
                rewrite_section(w, addr, pool, write_at, stats, log, a.dry_run, bodies,
                                keep=textdata_idx(addr, len(w)), far=a.far and prio(path) < len(HOT))
            nimg += 1
            if log:
                miss = stats.get('no_room', 0) - before.get('no_room', 0)
                log.write(f'# {path} no_room {miss}\n')
        print(f'{nimg} images', stats, f'pool left {pool.left()}')
        if os.environ.get('TEXTDATA_SKIP'):
            print(f'textdata: {stats.get("data_left", 0)} words left alone')
        if gp:
            if a.dry_run:
                for g in gp.gaps:
                    j = [r[0] for r in pool.regions].index(g['start'])
                    if pool.cur[j] > g['start']:
                        print(f'# gap {g["start"]:#x} owner {os.path.basename(g["owner"])} used {pool.cur[j] - g["start"]:#x}')
            else:
                gp.finalize(c, pool, log)
        elif not a.dry_run:
            for mm in c.files.values():
                mm.flush()
        return

    data = np.memmap(a.path, dtype=np.uint8, mode='r' if a.dry_run else 'r+')
    raw = bytes(data[:65536])
    assert struct.unpack_from('<I', raw)[0] == 0xFEEDFACF
    ncmds, sz = struct.unpack_from('<II', raw, 16)
    lc = raw[32:32 + sz]
    segs, off, symoff, nsyms, stroff = [], 0, 0, 0, 0
    for _ in range(ncmds):
        cmd, csz = struct.unpack_from('<II', lc, off)
        if cmd == 0x19:
            vmaddr, vmsize, fileoff = struct.unpack_from('<QQQ', lc, off + 24)
            segs.append((vmaddr, vmsize, fileoff))
        if cmd == 0x2:
            symoff, nsyms, stroff = struct.unpack_from('<III', lc, off + 8)
        off += csz

    def foff(addr):
        for va, vs, fo in segs:
            if va <= addr < va + vs:
                return fo + addr - va
        raise ValueError(hex(addr))
    pool_addr = pool_size = None
    if a.pool_sym:
        syms = []
        for i in range(nsyms):
            strx, _, _, _, nval = struct.unpack_from('<IBBHQ', bytes(data[symoff + 16 * i:symoff + 16 * i + 16]))
            name = bytes(data[stroff + strx:stroff + strx + 128]).split(b'\0')[0].decode()
            syms.append((nval, name))
        syms.sort()
        for k, (val, name) in enumerate(syms):
            if name == a.pool_sym:
                pool_addr = val
                pool_size = syms[k + 1][0] - val if k + 1 < len(syms) else 0x1000
        assert pool_addr, 'pool symbol not found'
    else:
        t = text_seg(lc, ncmds)
        assert t, 'no __TEXT'
        _, end, segend = t
        s0 = (end + 63) & ~63
        fo = foff(s0)
        v = np.asarray(data[fo:fo + max(0, segend - s0)])
        nz = np.flatnonzero(v)
        if len(nz):
            s0 = (s0 + int(nz[-1]) + 64) & ~63
        pool_addr, pool_size = s0, max(0, segend - s0)
        print(f'pool {pool_addr:#x} +{pool_size:#x}')
        if pool_size < 256:
            print(a.path, 'no room in __TEXT')
            return
    pool = Pool([[pool_addr, pool_addr + pool_size]])
    bodies = None if a.no_thunks else Bodies(pool)

    def write_at(addr, d):
        o = foff(addr)
        data[o:o + len(d)] = np.frombuffer(d, dtype=np.uint8)
    stats = {}
    for addr, size, fo in text_sections(lc, ncmds):
        lo, hi = addr, addr + size
        w = data[fo:fo + (size & ~3)].view(np.uint32) if not a.dry_run else np.array(data[fo:fo + (size & ~3)]).view(np.uint32)
        if lo <= pool_addr < hi:
            k0 = (pool_addr - addr) // 4
            k1 = min(len(w), (pool_addr + pool_size - addr) // 4)
            rewrite_section(w[:k0], addr, pool, write_at, stats, log, a.dry_run, bodies)
            rewrite_section(w[k1:], addr + 4 * k1, pool, write_at, stats, log, a.dry_run, bodies)
        else:
            rewrite_section(w, addr, pool, write_at, stats, log, a.dry_run, bodies)
    if not a.dry_run:
        data.flush()
    print(a.path, stats)


if __name__ == '__main__':
    main()
